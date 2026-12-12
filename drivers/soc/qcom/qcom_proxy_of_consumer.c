// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2020, The Linux Foundation. All rights reserved.
 */

#include <linux/module.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/amba/bus.h>

#define QCOM_PROXY_CONSUMER_AMBA_ID(pid)			\
	{				\
		.id	= pid,		\
		.mask	= 0x000fffff,	\
	}

/* same id/mask as the QCOM CoreSight drivers (CTI, TPDA, TPDM, TGU) */
#define QCOM_PROXY_CONSUMER_QCOM_CS_ID(pid)		\
	{				\
		.id	= pid,		\
		.mask	= 0x0003ffff,	\
	}

/*
 * of_match table that contains a list of compatible strings for the
 * drivers that are disabled, but needed to make an appearance to
 * satisfy of_devlink.
 */
static const struct of_device_id qcom_proxy_of_consumer_match[] = {
#if !IS_ENABLED(CONFIG_SERIAL_MSM_GENI_CONSOLE)
	{ .compatible = "qcom,msm-geni-console"},
#endif
#if !IS_ENABLED(CONFIG_MSM_JTAGV8)
	{ .compatible = "qcom,jtagv8-mm"},
#endif
	/* CoreSight platform devices whose drivers are disabled */
#if !IS_ENABLED(CONFIG_CORESIGHT_LINKS_AND_SINKS)
	{ .compatible = "arm,coresight-static-funnel"},
	{ .compatible = "arm,coresight-replicator"},
	{ .compatible = "arm,coresight-static-replicator"},
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_CSR)
	{ .compatible = "qcom,coresight-csr"},
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_HWEVENT)
	{ .compatible = "qcom,coresight-hwevent"},
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_DUMMY)
	{ .compatible = "qcom,coresight-dummy"},
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_REMOTE_ETM)
	{ .compatible = "qcom,coresight-remote-etm"},
#endif
	{}
};

static const struct amba_id qcom_proxy_amba_of_consumer_match[] = {
#if !IS_ENABLED(CONFIG_CORESIGHT_SOURCE_ETM4X)
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb95d), /* Cortex-A53 */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb95e), /* Cortex-A57 */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb95a), /* Cortex-A72 */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb959), /* Cortex-A73 */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb9da), /* Cortex-A35 */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000f0205), /* QCOM Kryo */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000f0211), /* QCOM Kryo */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb802), /* QCOM Kryo 385 Cortex-A55 */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb803), /* QCOM Kryo 385 Cortex-A75 */
#endif
	/* CoreSight AMBA devices whose drivers are disabled */
#if !IS_ENABLED(CONFIG_CORESIGHT_LINKS_AND_SINKS)
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb908), /* funnel */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb9eb), /* funnel (SoC-600) */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb909), /* replicator */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb9ec), /* replicator (SoC-600) */
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_LINK_AND_SINK_TMC)
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb961), /* TMC */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb9e8), /* TMC-ETR/ETS (SoC-600) */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb9e9), /* TMC-ETB (SoC-600) */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb9ea), /* TMC-ETF (SoC-600) */
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_STM)
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb962), /* STM32 */
	QCOM_PROXY_CONSUMER_AMBA_ID(0x000bb963), /* STM500 */
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_CTI)
	QCOM_PROXY_CONSUMER_QCOM_CS_ID(0x0003b966), /* CTI */
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_TPDA)
	QCOM_PROXY_CONSUMER_QCOM_CS_ID(0x0003b969), /* TPDA */
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_TPDM)
	QCOM_PROXY_CONSUMER_QCOM_CS_ID(0x0003b968), /* TPDM */
#endif
#if !IS_ENABLED(CONFIG_CORESIGHT_TGU)
	QCOM_PROXY_CONSUMER_QCOM_CS_ID(0x0003b999), /* TGU */
#endif
	{}
};

static int qcom_proxy_of_consumer_probe(struct platform_device *pdev)
{
	dev_dbg(&pdev->dev, "Proxy probing\n");
	return 0;
}

static int qcom_proxy_amba_of_consumer_probe(struct amba_device *adev,
						const struct amba_id *id)
{
	dev_dbg(&adev->dev, "Proxy probing\n");

	/* Before calling this probe, the amba framework votes for the clk
	 * by default. It removes the vote only during the runtime suspend
	 * of the device. Hence, explicilty decrement the usage count of
	 * the device for the suspend to happen.
	 */
	pm_runtime_put(&adev->dev);

	return 0;
}

static struct platform_driver qcom_proxy_of_consumer_driver = {
	.probe = qcom_proxy_of_consumer_probe,
	.driver = {
		.name = "qcom_proxy_of_consumer",
		.of_match_table = qcom_proxy_of_consumer_match,
	},
};

static struct amba_driver qcom_proxy_amba_of_consumer_driver = {
	.probe = qcom_proxy_amba_of_consumer_probe,
	.id_table = qcom_proxy_amba_of_consumer_match,
	.drv = {
		.name = "qcom_proxy_amba_of_consumer",
	},
};

static int __init qcom_proxy_of_init(void)
{
	int ret;

	ret = platform_driver_register(&qcom_proxy_of_consumer_driver);
	if (ret < 0)
		return ret;

	ret = amba_driver_register(&qcom_proxy_amba_of_consumer_driver);
	if (ret < 0)
		goto amba_fail;

	return 0;

amba_fail:
	platform_driver_unregister(&qcom_proxy_of_consumer_driver);
	return ret;
}

static void __exit qcom_proxy_of_exit(void)
{
	amba_driver_unregister(&qcom_proxy_amba_of_consumer_driver);
	platform_driver_unregister(&qcom_proxy_of_consumer_driver);
}

module_init(qcom_proxy_of_init);
module_exit(qcom_proxy_of_exit);

MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("Qualcomm Technologies, of proxy consumer driver");
