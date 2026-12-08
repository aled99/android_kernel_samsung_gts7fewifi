#!/bin/bash
#
# Build an SM-T733 (gts7fewifi) kernel that matches the stock T733XXS9DYF1
# kernel closely enough for the stock vendor modules to load:
#   - config:    vendor/gts7fewifi_eur_stock_defconfig (device /proc/config.gz)
#                + vendor/gts7fewifi_custom.config (our changes; STOCK_ONLY=1 skips it)
#   - compiler:  AOSP clang-r383902b1 (clang 11.0.2), the one stock was built with
#   - linker:    ld.lld (required, otherwise Kconfig drops LTO_CLANG/CFI_CLANG)
#   - release:   5.4.<SUBLEVEL>-qgki-28692233-abT733XXS9DYF1; only the part after
#                the version must equal stock vermagic (MODVERSIONS skips it)
#
# Samsung's build_kernel.sh is kept untouched for reference; it uses GNU ld and
# clang 10, which produces a kernel whose symbol CRCs don't match stock.
#
# Expected toolchain layout (relative to this directory):
#   toolchain/clang-r383902b1/   AOSP prebuilts/clang/host/linux-x86,
#                                android11-qpr3-release @ 7e2d7f3e8dba20760df041bf90ca5a15913631c8
#   toolchain/gcc/linux-x86/aarch64/aarch64-linux-android-4.9/
#                                AOSP prebuilts/gcc/linux-x86/aarch64/aarch64-linux-android-4.9,
#                                android11-release @ 606f80986096476912e04e5c2913685a8f2c3b65
#                                (binutils only; used as CROSS_COMPILE)
#
# Environment overrides:
#   STOCK_LOCALVERSION  suffix after "-qgki" (default -28692233-abT733XXS9DYF1);
#                       set it to match `uname -r` on the target firmware
#   OUT                 output directory (default ./out)
#   STOCK_ONLY          set to 1 to build the plain stock config without
#                       vendor/gts7fewifi_custom.config
#   JOBS                parallel jobs (default nproc)
#   THINLTO_JOBS        ld.lld ThinLTO backend threads (default JOBS; lld's
#                       own default is the physical core count)
#   CCACHE              set to 0 to compile without ccache (used by default
#                       when it is installed)
#   CLANG               toolchain/ directory to compile with (default
#                       clang-r383902b1). Also tested: clang-r416183b (clang
#                       12.0.5, android12-release @ 3f17560d9bd0), the
#                       compiler of the android12-5.4 kernels. Symbol CRCs
#                       come from genksyms, so they don't depend on it.

set -euo pipefail

cd "$(dirname "$(readlink -f "$0")")"
SRC=$(pwd)

DEFCONFIG=vendor/gts7fewifi_eur_stock_defconfig
FRAGMENT=vendor/gts7fewifi_custom.config
STOCK_ONLY=${STOCK_ONLY:-0}
STOCK_LOCALVERSION=${STOCK_LOCALVERSION:--28692233-abT733XXS9DYF1}
OUT=${OUT:-$SRC/out}
JOBS=${JOBS:-$(nproc)}
THINLTO_JOBS=${THINLTO_JOBS:-$JOBS}

CLANG=${CLANG:-clang-r383902b1}
CLANG_DIR=$SRC/toolchain/$CLANG/bin
GCC_PREFIX=$SRC/toolchain/gcc/linux-x86/aarch64/aarch64-linux-android-4.9/bin/aarch64-linux-android-

for f in "$CLANG_DIR/clang" "$CLANG_DIR/ld.lld" "$CLANG_DIR/llvm-ar" "$CLANG_DIR/llvm-nm" \
	 "$CLANG_DIR/llvm-objcopy" "${GCC_PREFIX}objcopy"; do
	[ -x "$f" ] || { echo "error: missing toolchain binary: $f (see header of $0)" >&2; exit 1; }
done

export ARCH=arm64
export PROJECT_NAME=gts7fewifi          # selects techpack/audio/config/lahaina_gts7fe.*
export PATH=$CLANG_DIR:$PATH            # LTO calls llvm-ar/llvm-nm by bare name

# An empty .scmversion stops scripts/setlocalversion from appending -g<hash>
# (CONFIG_LOCALVERSION_AUTO=y), which would break the vermagic match.
: > "$SRC/.scmversion"

# ccache goes inside REAL_CC, after Samsung's gcc-wrapper.py, so the wrapper
# still sees (replayed) warnings on cache hits.
REAL_CC="$CLANG_DIR/clang"
if [ "${CCACHE:-1}" != 0 ] && command -v ccache >/dev/null; then
	REAL_CC="ccache $REAL_CC"
fi

MAKE_ARGS=(
	-j"$JOBS" -C "$SRC" O="$OUT"
	ARCH=arm64
	CROSS_COMPILE="$GCC_PREFIX"
	CLANG_TRIPLE=aarch64-linux-gnu-
	REAL_CC="$REAL_CC"
	LD="$CLANG_DIR/ld.lld"
	DTC_EXT="$SRC/tools/dtc"
	CONFIG_BUILD_ARM64_DT_OVERLAY=y
	CONFIG_SECTION_MISMATCH_WARN_ONLY=y
	LOCALVERSION="$STOCK_LOCALVERSION"
	THINLTO_JOBS="$THINLTO_JOBS"
)
# GNU nm/objcopy 2.27 can't read RELR sections, so Kconfig's
# TOOLS_SUPPORT_RELR is false with them. Use the LLVM ones for our builds so
# CONFIG_RELR packs vmlinux's ~133k relative relocations (3 MB of .rela.dyn).
# The plain stock build keeps GNU binutils, like the stock kernel.
if [ "$STOCK_ONLY" != 1 ]; then
	MAKE_ARGS+=(NM="$CLANG_DIR/llvm-nm" OBJCOPY="$CLANG_DIR/llvm-objcopy")
fi

mkdir -p "$OUT"
make "${MAKE_ARGS[@]}" "$DEFCONFIG"
if [ "$STOCK_ONLY" != 1 ]; then
	cp "$OUT/.config" "$OUT/.config.stock"
	make "${MAKE_ARGS[@]}" "$FRAGMENT"
	# merge_config.sh only warns when a value doesn't stick; make it fatal
	while IFS= read -r line; do
		case "$line" in
		'# CONFIG_'*' is not set')
			opt=${line#\# }; opt=${opt%% *}
			! grep -q "^$opt=" "$OUT/.config" ;;
		''|'#'*) continue ;;
		*) grep -qxF "$line" "$OUT/.config" ;;
		esac || { echo "error: '$line' from $FRAGMENT did not apply" >&2; exit 1; }
	done < "arch/arm64/configs/$FRAGMENT"
	# Every option that differs from the stock config must be named in the
	# fragment; anything else is a Kconfig dependency side effect.
	unexpected=$({ diff <(grep '^CONFIG_' "$OUT/.config.stock" | sort) \
			    <(grep '^CONFIG_' "$OUT/.config" | sort) || true; } |
		sed -n 's/^[<>] \(CONFIG_[A-Za-z0-9_]*\)=.*/\1/p' | sort -u |
		while read -r opt; do
			grep -qE "^(# )?$opt[= ]" "arch/arm64/configs/$FRAGMENT" || echo "$opt"
		done)
	[ -z "$unexpected" ] || { echo "error: $FRAGMENT changed options it doesn't name:" $unexpected >&2; exit 1; }
fi
make "${MAKE_ARGS[@]}"

# Sanity checks: the features that silently disappear without ld.lld, and the
# release string the vendor modules' vermagic is checked against.
for opt in CONFIG_LTO_CLANG CONFIG_CFI_CLANG CONFIG_LD_IS_LLD; do
	grep -q "^$opt=y" "$OUT/.config" || { echo "error: $opt is not set in $OUT/.config" >&2; exit 1; }
done
release=$(cat "$OUT/include/config/kernel.release")
expected="$(make -s kernelversion)-qgki$STOCK_LOCALVERSION"
[ "$release" = "$expected" ] || { echo "error: kernel release '$release' != '$expected'" >&2; exit 1; }

echo "Built $OUT/arch/arm64/boot/Image ($release)"
