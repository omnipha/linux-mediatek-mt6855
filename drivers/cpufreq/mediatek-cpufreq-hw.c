// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2020 MediaTek Inc.
 */

#include <linux/bitfield.h>
#include <linux/cpufreq.h>
#include <linux/energy_model.h>
#include <linux/init.h>
#include <linux/iopoll.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>

#define LUT_MAX_ENTRIES			32U
#define LUT_FREQ			GENMASK(11, 0)
#define LUT_ROW_SIZE			0x4
#define CPUFREQ_HW_STATUS		BIT(0)
#define SVS_HW_STATUS			BIT(1)
#define POLL_USEC			1000
#define TIMEOUT_USEC			300000

#define FDVFS_FDIV_HZ (26 * 1000)

enum {
	REG_FREQ_LUT_TABLE,
	REG_FREQ_ENABLE,
	REG_FREQ_PERF_STATE,
	REG_FREQ_HW_STATE,
	REG_EM_POWER_TBL,
	REG_FREQ_LATENCY,

	REG_ARRAY_SIZE,
};

struct mtk_cpufreq_priv {
	struct device *dev;
	const struct mtk_cpufreq_variant *variant;
	void __iomem *fdvfs;
};

struct mtk_cpufreq_domain {
	struct mtk_cpufreq_priv *parent;
	struct cpufreq_frequency_table *table;
	void __iomem *reg_bases[REG_ARRAY_SIZE];
	struct resource *res;
	void __iomem *base;
	int nr_opp;
};

struct mtk_cpufreq_variant {
	int (*init)(struct mtk_cpufreq_priv *priv);
	const u16 reg_offsets[REG_ARRAY_SIZE];
	const u32 *max_freq_khz;
	const u8 nr_domains;
	const bool is_hybrid_dvfs;
	const bool needs_cpu_regulator;
	const bool validate_lut;
};

static const struct mtk_cpufreq_variant cpufreq_mtk_base_variant = {
	.reg_offsets = {
		[REG_FREQ_LUT_TABLE]	= 0x0,
		[REG_FREQ_ENABLE]	= 0x84,
		[REG_FREQ_PERF_STATE]	= 0x88,
		[REG_FREQ_HW_STATE]	= 0x8c,
		[REG_EM_POWER_TBL]	= 0x90,
		[REG_FREQ_LATENCY]	= 0x110,
	},
	.needs_cpu_regulator = true,
};

static int mtk_cpufreq_hw_mt8196_init(struct mtk_cpufreq_priv *priv)
{
	priv->fdvfs = devm_of_iomap(priv->dev, priv->dev->of_node, 0, NULL);
	if (IS_ERR(priv->fdvfs))
		return dev_err_probe(priv->dev, PTR_ERR(priv->fdvfs),
				     "failed to get fdvfs iomem\n");

	return 0;
}

static const struct mtk_cpufreq_variant cpufreq_mtk_mt8196_variant = {
	.init = mtk_cpufreq_hw_mt8196_init,
	.reg_offsets = {
		[REG_FREQ_LUT_TABLE]	= 0x0,
		[REG_FREQ_ENABLE]	= 0x84,
		[REG_FREQ_PERF_STATE]	= 0x88,
		[REG_FREQ_HW_STATE]	= 0x8c,
		[REG_EM_POWER_TBL]	= 0x90,
		[REG_FREQ_LATENCY]	= 0x114,
	},
	.is_hybrid_dvfs = true,
	.needs_cpu_regulator = true,
};

/*
 * MT6855 (Dimensity 7025): Preloader/LK/MCUPM pre-populates the CSRAM LUT
 * (0x11bc10 little A55 up to 2000 MHz, 0x11bd30 big A78 up to 2500 MHz)
 * with SVS-calibrated voltage entries and hardware DVFS/PMIC rail control.
 * REG_FREQ_LATENCY sits at +0x114 (rather than +0x110 on MT8183/MT8195).
 */
static const u32 mt6855_max_freq_khz[] = {
	2000000,	/* performance-domain0: 6x Cortex-A55 */
	2500000,	/* performance-domain1: 2x Cortex-A78 */
};

static const struct mtk_cpufreq_variant cpufreq_mtk_mt6855_variant = {
	.reg_offsets = {
		[REG_FREQ_LUT_TABLE]	= 0x0,
		[REG_FREQ_ENABLE]	= 0x84,
		[REG_FREQ_PERF_STATE]	= 0x88,
		[REG_FREQ_HW_STATE]	= 0x8c,
		[REG_EM_POWER_TBL]	= 0x90,
		[REG_FREQ_LATENCY]	= 0x114,
	},
	.max_freq_khz = mt6855_max_freq_khz,
	.nr_domains = ARRAY_SIZE(mt6855_max_freq_khz),
	.needs_cpu_regulator = false,
	.validate_lut = true,
};

static int __maybe_unused
mtk_cpufreq_get_cpu_power(struct device *cpu_dev, unsigned long *uW,
			  unsigned long *KHz)
{
	struct mtk_cpufreq_domain *data;
	struct cpufreq_policy *policy;
	int i;

	policy = cpufreq_cpu_get_raw(cpu_dev->id);
	if (!policy)
		return -EINVAL;

	data = policy->driver_data;

	for (i = 0; i < data->nr_opp; i++) {
		if (data->table[i].frequency < *KHz)
			break;
	}
	i--;

	*KHz = data->table[i].frequency;
	/* Provide micro-Watts value to the Energy Model */
	*uW = readl_relaxed(data->reg_bases[REG_EM_POWER_TBL] +
			    i * LUT_ROW_SIZE);

	return 0;
}

static void mtk_cpufreq_hw_fdvfs_switch(unsigned int target_freq,
					struct cpufreq_policy *policy)
{
	struct mtk_cpufreq_domain *data = policy->driver_data;
	struct mtk_cpufreq_priv *priv = data->parent;
	unsigned int cpu;

	target_freq = DIV_ROUND_UP(target_freq, FDVFS_FDIV_HZ);
	for_each_cpu(cpu, policy->real_cpus) {
		writel_relaxed(target_freq, priv->fdvfs + cpu * 4);
	}
}

static int mtk_cpufreq_hw_target_index(struct cpufreq_policy *policy,
				       unsigned int index)
{
	struct mtk_cpufreq_domain *data = policy->driver_data;
	unsigned int target_freq;

	if (data->parent->variant->validate_lut && index >= data->nr_opp)
		return -EINVAL;

	if (data->parent->fdvfs) {
		target_freq = policy->freq_table[index].frequency;
		mtk_cpufreq_hw_fdvfs_switch(target_freq, policy);
	} else {
		writel_relaxed(index, data->reg_bases[REG_FREQ_PERF_STATE]);
	}

	return 0;
}

static unsigned int mtk_cpufreq_hw_get(unsigned int cpu)
{
	struct mtk_cpufreq_domain *data;
	struct cpufreq_policy *policy;
	unsigned int index;

	policy = cpufreq_cpu_get_raw(cpu);
	if (!policy)
		return 0;

	data = policy->driver_data;

	index = readl_relaxed(data->reg_bases[REG_FREQ_PERF_STATE]);
	if (data->parent->variant->validate_lut) {
		if (index >= data->nr_opp) {
			dev_warn_once(data->parent->dev,
				      "invalid perf state %u (nr_opp=%d), clamping\n",
				      index, data->nr_opp);
			index = data->nr_opp - 1;
		}
	} else {
		index = min(index, LUT_MAX_ENTRIES - 1);
	}

	return data->table[index].frequency;
}

static unsigned int mtk_cpufreq_hw_fast_switch(struct cpufreq_policy *policy,
					       unsigned int target_freq)
{
	struct mtk_cpufreq_domain *data = policy->driver_data;
	int index;

	index = cpufreq_table_find_index_dl(policy, target_freq, false);
	if (index < 0 || (data->parent->variant->validate_lut && index >= data->nr_opp))
		index = 0;

	if (data->parent->fdvfs)
		mtk_cpufreq_hw_fdvfs_switch(target_freq, policy);
	else
		writel_relaxed(index, data->reg_bases[REG_FREQ_PERF_STATE]);

	return policy->freq_table[index].frequency;
}

static int mtk_cpu_create_freq_table(struct platform_device *pdev,
				     struct mtk_cpufreq_domain *data)
{
	struct device *dev = &pdev->dev;
	u32 temp, i, freq, prev_freq = 0;
	void __iomem *base_table;

	data->table = devm_kcalloc(dev, LUT_MAX_ENTRIES + 1,
				   sizeof(*data->table), GFP_KERNEL);
	if (!data->table)
		return -ENOMEM;

	base_table = data->reg_bases[REG_FREQ_LUT_TABLE];

	for (i = 0; i < LUT_MAX_ENTRIES; i++) {
		temp = readl_relaxed(base_table + (i * LUT_ROW_SIZE));
		freq = FIELD_GET(LUT_FREQ, temp) * 1000;

		if (freq == prev_freq)
			break;

		data->table[i].frequency = freq;

		dev_dbg(dev, "index=%d freq=%d\n", i, data->table[i].frequency);

		prev_freq = freq;
	}

	data->table[i].frequency = CPUFREQ_TABLE_END;
	data->nr_opp = i;

	return 0;
}

static void mtk_cpufreq_hw_release_domain(struct mtk_cpufreq_domain *data)
{
	iounmap(data->base);
	release_mem_region(data->res->start, resource_size(data->res));
}

static int mtk_cpu_validate_lut(struct mtk_cpufreq_domain *data, int index)
{
	const struct mtk_cpufreq_variant *variant = data->parent->variant;
	struct device *dev = data->parent->dev;
	u32 max_khz = 0;
	int i;

	if (!variant->validate_lut)
		return 0;

	if (data->nr_opp < 2) {
		dev_err(dev, "Domain-%d: LUT has only %d valid entries, refusing\n",
			index, data->nr_opp);
		return -EINVAL;
	}

	if (variant->max_freq_khz) {
		if (index >= variant->nr_domains) {
			dev_err(dev, "Domain-%d: no board maximum known, refusing\n",
				index);
			return -EINVAL;
		}
		max_khz = variant->max_freq_khz[index];
	}

	for (i = 0; i < data->nr_opp; i++) {
		u32 freq = data->table[i].frequency;

		if (freq < 300000 || freq > 3000000) {
			dev_err(dev, "Domain-%d: LUT[%d] = %u kHz out of range, refusing\n",
				index, i, freq);
			return -EINVAL;
		}

		if (i && freq >= data->table[i - 1].frequency) {
			dev_err(dev, "Domain-%d: LUT not strictly descending at %d, refusing\n",
				index, i);
			return -EINVAL;
		}
	}

	if (max_khz && data->table[0].frequency > max_khz + 5000) {
		dev_err(dev, "Domain-%d: LUT top %u kHz exceeds SoC max %u kHz, refusing\n",
			index, data->table[0].frequency, max_khz);
		return -EINVAL;
	}

	dev_info(dev, "Domain-%d: %d OPPs from CSRAM LUT, %u..%u kHz (validated)\n",
		 index, data->nr_opp, data->table[data->nr_opp - 1].frequency,
		 data->table[0].frequency);

	return 0;
}

static int mtk_cpu_resources_init(struct platform_device *pdev,
				  struct cpufreq_policy *policy,
				  struct mtk_cpufreq_priv *priv)
{
	struct mtk_cpufreq_domain *data;
	struct device *dev = &pdev->dev;
	struct resource *res;
	struct of_phandle_args args;
	void __iomem *base;
	int ret, i;
	int index;

	data = devm_kzalloc(dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	ret = of_perf_domain_get_sharing_cpumask(policy->cpu, "performance-domains",
						 "#performance-domain-cells",
						 policy->cpus, &args);
	if (ret < 0)
		return ret;

	index = args.args[0];
	of_node_put(args.np);

	/*
	 * In a cpufreq with hybrid DVFS, such as the MT8196, the first declared
	 * register range is for FDVFS, followed by the frequency domain MMIOs.
	 */
	if (priv->variant->is_hybrid_dvfs)
		index++;

	data->parent = priv;

	res = platform_get_resource(pdev, IORESOURCE_MEM, index);
	if (!res) {
		dev_err(dev, "failed to get mem resource %d\n", index);
		return -ENODEV;
	}

	if (!request_mem_region(res->start, resource_size(res), res->name)) {
		dev_err(dev, "failed to request resource %pR\n", res);
		return -EBUSY;
	}

	base = ioremap(res->start, resource_size(res));
	if (!base) {
		dev_err(dev, "failed to map resource %pR\n", res);
		ret = -ENOMEM;
		goto release_region;
	}

	data->base = base;
	data->res = res;

	for (i = REG_FREQ_LUT_TABLE; i < REG_ARRAY_SIZE; i++)
		data->reg_bases[i] = base + priv->variant->reg_offsets[i];

	ret = mtk_cpu_create_freq_table(pdev, data);
	if (ret) {
		dev_info(dev, "Domain-%d failed to create freq table\n", index);
		mtk_cpufreq_hw_release_domain(data);
		return ret;
	}

	ret = mtk_cpu_validate_lut(data, index);
	if (ret) {
		mtk_cpufreq_hw_release_domain(data);
		return ret;
	}

	policy->freq_table = data->table;
	policy->driver_data = data;

	return 0;
release_region:
	release_mem_region(res->start, resource_size(res));
	return ret;
}

static int mtk_cpufreq_hw_cpu_init(struct cpufreq_policy *policy)
{
	struct platform_device *pdev = cpufreq_get_driver_data();
	int sig, pwr_hw = CPUFREQ_HW_STATUS | SVS_HW_STATUS;
	struct mtk_cpufreq_domain *data;
	unsigned int latency;
	int ret;

	/* Get the bases of cpufreq for domains */
	ret = mtk_cpu_resources_init(pdev, policy, platform_get_drvdata(pdev));
	if (ret) {
		dev_info(&pdev->dev, "CPUFreq resource init failed\n");
		return ret;
	}

	data = policy->driver_data;

	latency = readl_relaxed(data->reg_bases[REG_FREQ_LATENCY]) * 1000;
	if (!latency)
		latency = CPUFREQ_DEFAULT_TRANSITION_LATENCY_NS;

	policy->cpuinfo.transition_latency = latency;
	policy->fast_switch_possible = true;

	if (data->parent->variant->validate_lut) {
		unsigned int cur = readl_relaxed(data->reg_bases[REG_FREQ_PERF_STATE]);

		if (cur >= data->nr_opp) {
			dev_err(&pdev->dev,
				"CPU%d: perf state %u outside LUT (%d OPPs), refusing\n",
				policy->cpu, cur, data->nr_opp);
			mtk_cpufreq_hw_release_domain(data);
			return -EINVAL;
		}
	}

	/* HW should be in enabled state to proceed now */
	writel_relaxed(0x1, data->reg_bases[REG_FREQ_ENABLE]);
	if (readl_poll_timeout(data->reg_bases[REG_FREQ_HW_STATE], sig,
			       (sig & pwr_hw) == pwr_hw, POLL_USEC,
			       TIMEOUT_USEC)) {
		if (!(sig & CPUFREQ_HW_STATUS)) {
			pr_info("cpufreq hardware of CPU%d is not enabled\n",
				policy->cpu);
			writel_relaxed(0x0, data->reg_bases[REG_FREQ_ENABLE]);
			mtk_cpufreq_hw_release_domain(data);
			return -ENODEV;
		}

		pr_info("SVS of CPU%d is not enabled\n", policy->cpu);
	}

	return 0;
}

static void mtk_cpufreq_hw_cpu_exit(struct cpufreq_policy *policy)
{
	struct mtk_cpufreq_domain *data = policy->driver_data;

	/* HW should be in paused state now */
	writel_relaxed(0x0, data->reg_bases[REG_FREQ_ENABLE]);
	mtk_cpufreq_hw_release_domain(data);
}

static void mtk_cpufreq_register_em(struct cpufreq_policy *policy)
{
	struct em_data_callback em_cb = EM_DATA_CB(mtk_cpufreq_get_cpu_power);
	struct mtk_cpufreq_domain *data = policy->driver_data;

	em_dev_register_perf_domain(get_cpu_device(policy->cpu), data->nr_opp,
				    &em_cb, policy->cpus, true);
}

static struct cpufreq_driver cpufreq_mtk_hw_driver = {
	.flags		= CPUFREQ_NEED_INITIAL_FREQ_CHECK |
			  CPUFREQ_HAVE_GOVERNOR_PER_POLICY |
			  CPUFREQ_IS_COOLING_DEV,
	.verify		= cpufreq_generic_frequency_table_verify,
	.target_index	= mtk_cpufreq_hw_target_index,
	.get		= mtk_cpufreq_hw_get,
	.init		= mtk_cpufreq_hw_cpu_init,
	.exit		= mtk_cpufreq_hw_cpu_exit,
	.register_em	= mtk_cpufreq_register_em,
	.fast_switch	= mtk_cpufreq_hw_fast_switch,
	.name		= "mtk-cpufreq-hw",
};

static int mtk_cpufreq_hw_driver_probe(struct platform_device *pdev)
{
	struct mtk_cpufreq_priv *priv;
	const struct mtk_cpufreq_variant *variant;
	int ret, cpu;
	struct device *cpu_dev;
	struct regulator *cpu_reg;

	variant = of_device_get_match_data(&pdev->dev);
	if (!variant)
		return -EINVAL;

	/*
	 * Stock MT6855 vendor_boot DTBs advertise only generic
	 * "mediatek,cpufreq-hw" on performance-controller@0011bc00;
	 * promote to the MT6855 variant on MT6855 machines so +0x114
	 * latency and CSRAM LUT validation apply cleanly.
	 */
	if (variant == &cpufreq_mtk_base_variant &&
	    (of_machine_is_compatible("mediatek,MT6855") ||
	     of_machine_is_compatible("mediatek,mt6855")))
		variant = &cpufreq_mtk_mt6855_variant;

	/* Make sure that all CPU supplies are available before proceeding. */
	if (variant->needs_cpu_regulator) {
		for_each_present_cpu(cpu) {
			cpu_dev = get_cpu_device(cpu);
			if (!cpu_dev)
				return dev_err_probe(&pdev->dev, -EPROBE_DEFER,
						     "Failed to get cpu%d device\n", cpu);

			cpu_reg = devm_regulator_get(cpu_dev, "cpu");
			if (IS_ERR(cpu_reg))
				return dev_err_probe(&pdev->dev, PTR_ERR(cpu_reg),
						     "CPU%d regulator get failed\n", cpu);
		}
	}

	priv = devm_kzalloc(&pdev->dev, sizeof(*priv), GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->variant = variant;
	priv->dev = &pdev->dev;

	if (priv->variant->init) {
		ret = priv->variant->init(priv);
		if (ret)
			return ret;
	}

	platform_set_drvdata(pdev, priv);
	cpufreq_mtk_hw_driver.driver_data = pdev;

	ret = cpufreq_register_driver(&cpufreq_mtk_hw_driver);
	if (ret)
		dev_err(&pdev->dev, "CPUFreq HW driver failed to register\n");

	return ret;
}

static void mtk_cpufreq_hw_driver_remove(struct platform_device *pdev)
{
	cpufreq_unregister_driver(&cpufreq_mtk_hw_driver);
}

static const struct of_device_id mtk_cpufreq_hw_match[] = {
	{ .compatible = "mediatek,mt6855-cpufreq-hw", .data = &cpufreq_mtk_mt6855_variant },
	{ .compatible = "mediatek,cpufreq-hw", .data = &cpufreq_mtk_base_variant },
	{ .compatible = "mediatek,mt8196-cpufreq-hw", .data = &cpufreq_mtk_mt8196_variant },
	{}
};
MODULE_DEVICE_TABLE(of, mtk_cpufreq_hw_match);

static struct platform_driver mtk_cpufreq_hw_driver = {
	.probe = mtk_cpufreq_hw_driver_probe,
	.remove = mtk_cpufreq_hw_driver_remove,
	.driver = {
		.name = "mtk-cpufreq-hw",
		.of_match_table = mtk_cpufreq_hw_match,
	},
};
module_platform_driver(mtk_cpufreq_hw_driver);

MODULE_AUTHOR("Hector Yuan <hector.yuan@mediatek.com>");
MODULE_DESCRIPTION("Mediatek cpufreq-hw driver");
MODULE_LICENSE("GPL v2");
