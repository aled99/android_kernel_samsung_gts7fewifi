// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2023-2025 Sultan Alsawaf <sultan@kerneltoast.com>.
 */

/**
 * DOC: Capacity Aware Superset Scheduler (CASS) description
 *
 * The Capacity Aware Superset Scheduler (CASS) optimizes runqueue selection of
 * CFS tasks. By using CPU capacity as a basis for comparing the relative
 * utilization between different CPUs, CASS fairly balances load across CPUs of
 * varying capacities. This results in improved multi-core performance,
 * especially when CPUs are overutilized because CASS doesn't clip a CPU's
 * utilization when it eclipses the CPU's capacity.
 *
 * As a superset of capacity aware scheduling, CASS implements a hierarchy of
 * criteria to determine the better CPU to wake a task upon between CPUs that
 * have the same relative utilization. This way, single-core performance,
 * latency, and cache affinity are all optimized where possible.
 *
 * CASS doesn't feature explicit energy awareness but its basic load balancing
 * principle results in decreased overall energy, often better than what is
 * possible with explicit energy awareness. By fairly balancing load based on
 * relative utilization, all CPUs are kept at their lowest P-state necessary to
 * satisfy the overall load at any given moment.
 *
 * WALT port notes (5.4 QGKI):
 * - Utilization comes from WALT (the same signal schedutil uses here) rather
 *   than PELT: a CPU's util is its cumulative runnable demand, which already
 *   contains RT/DL tasks, and a waking task is never part of it.
 * - CPUs isolated by core_ctl are never selected.
 * - Thermal limits come from WALT's thermal_cap().
 * - CASS is selected at runtime with the kernel.sched_cass sysctl, and tasks
 *   that WALT boosts are always left to WALT's own placement (see fair.c).
 */

struct cass_cpu_cand {
	int cpu;
	unsigned int exit_lat;
	unsigned long cap;
	unsigned long cap_max;
	unsigned long cap_no_therm;
	unsigned long cap_orig;
	unsigned long eff_util;
	unsigned long hard_util;
	unsigned long util;
};

/* Capacity of each CPU at its lowest hardware frequency, computed lazily */
static unsigned long cass_min_cap[NR_CPUS] __read_mostly;

static __always_inline unsigned long cass_min_freq_capacity(int cpu)
{
	struct cpufreq_policy *policy;
	unsigned long cap = READ_ONCE(cass_min_cap[cpu]);

	if (likely(cap))
		return cap;

	policy = cpufreq_cpu_get_raw(cpu);
	if (!policy || !policy->cpuinfo.max_freq)
		return 0;

	cap = arch_scale_cpu_capacity(cpu) * policy->cpuinfo.min_freq /
	      policy->cpuinfo.max_freq;
	WRITE_ONCE(cass_min_cap[cpu], cap ?: 1);
	return cap;
}

static __always_inline
void cass_cpu_util(struct cass_cpu_cand *c, int this_cpu, bool sync)
{
	struct rq *rq = cpu_rq(c->cpu);

	/*
	 * Get this CPU's utilization from WALT. It covers every runnable task
	 * (RT and DL included) and isn't clipped to the CPU's capacity.
	 */
	c->util = READ_ONCE(rq->wrq.walt_stats.cumulative_runnable_avg_scaled);

	/* Deduct @current's util from this CPU if this is a sync wake */
	if (sync && c->cpu == this_cpu)
		c->util -= min(c->util, task_util(current));

	/*
	 * RT and DL are already part of WALT's util, so only IRQ time is
	 * capacity that is lost outright.
	 */
	c->hard_util = cpu_util_irq(rq);

	/* Account for lost capacity due to time spent in IRQs */
	c->cap = c->cap_max - min(c->hard_util, c->cap_max - 1);

	/* Get the current capacity with thermal pressure excluded */
	c->cap_no_therm = c->cap_orig - min(c->hard_util, c->cap_orig - 1);
}

/*
 * Returns true if @c is the prime CPU: the last CPU, when it is the only one
 * with the maximum capacity and is substantially faster than the CPUs next to
 * it. A prime CPU that is barely faster than its siblings (such as SM7325's,
 * which runs at the same frequency as the other gold CPUs) costs no extra
 * energy and is treated like any other CPU.
 */
static __always_inline
bool cass_prime_cpu(const struct cass_cpu_cand *c)
{
	return c->cpu == nr_cpu_ids - 1 &&
	       arch_scale_cpu_capacity(nr_cpu_ids - 2) * 10 <
	       SCHED_CAPACITY_SCALE * 9;
}

/* Returns true if @a is a better CPU than @b */
static __always_inline
bool cass_cpu_better(const struct cass_cpu_cand *a,
		     const struct cass_cpu_cand *b, unsigned long p_util,
		     int this_cpu, int prev_cpu, bool sync)
{
#define cass_cmp(a, b) ({ res = (a) - (b); })
#define cass_eq(a, b) ({ res = (a) == (b); })
	long res;

	/* Prefer the CPU that's not overloaded */
	if (cass_cmp(b->eff_util / b->cap_max, a->eff_util / a->cap_max))
		goto done;

	/* Prefer the CPU that's less overloaded if they're both overloaded */
	if (b->eff_util > b->cap_max && a->eff_util > a->cap_max &&
	    cass_cmp(b->eff_util * SCHED_CAPACITY_SCALE / b->cap_max,
		     a->eff_util * SCHED_CAPACITY_SCALE / a->cap_max))
		goto done;

	/* Prefer the CPU that fits the task */
	if (cass_cmp(fits_capacity(p_util, a->cap_max),
		     fits_capacity(p_util, b->cap_max)))
		goto done;

	/* Prefer the CPU that isn't the single fastest one in the system */
	if (cass_cmp(cass_prime_cpu(b), cass_prime_cpu(a)))
		goto done;

	/* Prefer the CPU with lower relative utilization */
	if (cass_cmp(b->util, a->util))
		goto done;

	/* Prefer the CPU that is idle (only relevant for uclamped tasks) */
	if (cass_cmp(!!a->exit_lat, !!b->exit_lat))
		goto done;

	/* Prefer the current CPU for sync wakes */
	if (sync && (cass_eq(a->cpu, this_cpu) || !cass_cmp(b->cpu, this_cpu)))
		goto done;

	/* Prefer the CPU with higher capacity */
	if (cass_cmp(a->cap, b->cap))
		goto done;

	/* Prefer the CPU with lower idle exit latency */
	if (cass_cmp(b->exit_lat, a->exit_lat))
		goto done;

	/* Prefer the previous CPU */
	if (cass_eq(a->cpu, prev_cpu) || !cass_cmp(b->cpu, prev_cpu))
		goto done;

	/* Prefer the CPU that shares a cache with the previous CPU */
	if (cass_cmp(cpus_share_cache(a->cpu, prev_cpu),
		     cpus_share_cache(b->cpu, prev_cpu)))
		goto done;

	/* @a isn't a better CPU than @b. @res must be <=0 to indicate such. */
done:
	/* @a is a better CPU than @b if @res is positive */
	return res > 0;
#undef cass_cmp
#undef cass_eq
}

static int cass_best_cpu(struct task_struct *p, const struct cpumask *cpus,
			 int prev_cpu, bool sync)
{
	/* Initialize @best such that @best always has a valid CPU at the end */
	struct cass_cpu_cand cands[2], *best = cands;
	int this_cpu = raw_smp_processor_id();
	unsigned long p_util, uc_min;
	bool has_idle = false;
	int cidx = 0, cpu;

	/* Get the utilization and uclamp minimum threshold for this task */
	p_util = task_util(p);
	uc_min = uclamp_eff_value(p, UCLAMP_MIN);

	/*
	 * Find the best CPU to wake @p on. Although idle_get_state() requires
	 * an RCU read lock, an RCU read lock isn't needed because we're not
	 * preemptible and RCU-sched is unified with normal RCU. Therefore,
	 * non-preemptible contexts are implicitly RCU-safe.
	 *
	 * Note: @curr->cpu must be initialized before this loop ends. This is
	 * necessary to ensure @best->cpu contains a valid CPU upon returning;
	 * otherwise, if only one CPU is allowed and it is skipped before
	 * @curr->cpu is set, then @best->cpu will be garbage. @cpus is never
	 * empty, and the first CPU visited can't be skipped since @curr is
	 * @best for it.
	 */
	for_each_cpu(cpu, cpus) {
		/* Use the free candidate slot for @curr */
		struct cass_cpu_cand *curr = &cands[cidx];
		struct cpuidle_state *idle_state;
		struct rq *rq = cpu_rq(cpu);

		/* Get the original, maximum _possible_ capacity of this CPU */
		curr->cap_orig = arch_scale_cpu_capacity(cpu);

		/* Get the _current_, throttled maximum capacity of this CPU */
		curr->cap_max = min(curr->cap_orig, thermal_cap(cpu));

		/* Prefer the CPU that more closely meets the uclamp minimum */
		if (curr->cap_max < uc_min && curr->cap_max < best->cap_max)
			continue;

		/*
		 * Check if this CPU is idle or only has SCHED_IDLE tasks. For
		 * sync wakes, treat the current CPU as idle if @current is the
		 * only running task.
		 */
		curr->cpu = cpu;
		if ((sync && cpu == this_cpu && rq->nr_running == 1) ||
		    available_idle_cpu(cpu) || sched_idle_cpu(cpu)) {
			/*
			 * A non-idle candidate may be better for energy
			 * efficiency when @p is uclamp boosted above @curr's
			 * minimum capacity, or when the only idle candidate
			 * found so far is the prime CPU. Otherwise, prefer idle
			 * candidates.
			 */
			if (!has_idle &&
			    uc_min <= cass_min_freq_capacity(cpu) &&
			    !cass_prime_cpu(curr)) {
				/* Discard any previous non-idle candidate */
				best = curr;
				has_idle = true;
			}

			/* Nonzero exit latency indicates this CPU is idle */
			curr->exit_lat = 1;

			/* Add on the actual idle exit latency, if any */
			idle_state = idle_get_state(rq);
			if (idle_state)
				curr->exit_lat += idle_state->exit_latency;
		} else {
			/* Skip non-idle CPUs if there's an idle candidate */
			if (has_idle)
				continue;

			/* Zero exit latency indicates this CPU isn't idle */
			curr->exit_lat = 0;
		}

		/* Get this CPU's capacity and utilization */
		cass_cpu_util(curr, this_cpu, sync);

		/*
		 * Add @p's utilization to this CPU to find what this CPU's
		 * relative utilization would look like if @p were on it. Unlike
		 * PELT's blocked load, a task that is waking up or being forked
		 * isn't counted in any CPU's WALT util, so this applies to
		 * @p's previous CPU too.
		 */
		curr->util += p_util;

		/*
		 * Calculate the effective utilization for this CPU candidate;
		 * i.e., the utilization calculated by the CPU governor. This is
		 * needed to evaluate whether or not a throttled CPU is
		 * overloaded, since the relative utilization calculation
		 * disregards thermal pressure.
		 */
		curr->eff_util = max(curr->util + curr->hard_util, uc_min);

		/* Clamp the utilization to the minimum performance threshold */
		if (curr->util < uc_min)
			curr->util = uc_min;

		/*
		 * Calculate the relative utilization for this CPU candidate
		 * without thermal pressure included. Thermal pressure needs to
		 * be disregarded in order to fairly distribute load such that
		 * higher P-states aren't pushed on CPUs that are throttled to a
		 * lesser degree.
		 */
		curr->util =
			curr->util * SCHED_CAPACITY_SCALE / curr->cap_no_therm;

		/*
		 * Check if this CPU is better than the best CPU found so far.
		 * If @best == @curr then there's no need to compare them, but
		 * cidx still needs to be changed to the other candidate slot.
		 */
		if (best == curr ||
		    cass_cpu_better(curr, best, p_util, this_cpu, prev_cpu,
				    sync)) {
			best = curr;
			cidx ^= 1;
		}
	}

	return best->cpu;
}

/* Returns the selected CPU, or -1 to let the caller use WALT's placement */
static int cass_select_task_rq_fair(struct task_struct *p, int prev_cpu,
				    int sd_flag, int wake_flags)
{
	struct cpumask cpus;
	bool sync;

	/* Don't balance on exec since we don't know what @p will look like */
	if (sd_flag & SD_BALANCE_EXEC)
		return prev_cpu;

	/* Never wake tasks on CPUs that core_ctl has isolated */
	cpumask_and(&cpus, p->cpus_ptr, cpu_active_mask);
	cpumask_andnot(&cpus, &cpus, cpu_isolated_mask);
	if (unlikely(cpumask_empty(&cpus)))
		return -1;

	sync = (wake_flags & WF_SYNC) && !(current->flags & PF_EXITING);
	return cass_best_cpu(p, &cpus, prev_cpu, sync);
}
