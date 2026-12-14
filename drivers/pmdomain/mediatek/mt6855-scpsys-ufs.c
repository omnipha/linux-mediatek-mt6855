// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MT6855 flat-DT SCPSYS power domain driver.
 *
 * Stock vendor_boot DTBs describe power-controller@1C001000 as a flat node
 * with #power-domain-cells = <1> and no power-domain@N child nodes.
 *
 * Boot-critical domains left ON by LK (CONN, UFS0_SHUTDOWN, AUDIO, DISP,
 * MM_INFRA) are registered as GENPD_FLAG_ALWAYS_ON without hardware writes so
 * storage, Wi-Fi/CONNSYS, audio, and display are never disturbed.
 *
 * Camera domains (CAM_MAIN=9, CAM_SUBA=10, CAM_SUBB=11, CSI_RX=15) execute
 * real SPM direct-control MTCMOS + INFRA_AO bus-protection sequences verified
 * 1:1 against stock mtk-scpsys-mt6855.ko and mtk-scpsys.ko.
 */

#include <dt-bindings/power/mediatek,mt6855-power.h>
#include <linux/bitops.h>
#include <linux/clk.h>
#include <linux/delay.h>
#include <linux/fwnode.h>
#include <linux/init.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/pm_domain.h>
#include <linux/slab.h>

#define MT6855_SPM_PWR_STATUS			0x0f34
#define MT6855_SPM_PWR_STATUS_2ND		0x0f38

#define PWR_RST_B_BIT				BIT(0)
#define PWR_ISO_BIT				BIT(1)
#define PWR_ON_BIT				BIT(2)
#define PWR_ON_2ND_BIT				BIT(3)
#define PWR_CLK_DIS_BIT				BIT(4)
#define PWR_SRAM_PDN_BIT			BIT(8)
#define PWR_SRAM_PDN_ACK_BIT			BIT(12)
#define PWR_ACK_BIT				BIT(30)
#define PWR_ACK_2ND_BIT				BIT(31)

/* INFRA_AO (0x10001000) MMSYS0/MMSYS1 bus protection registers */
#define MT6855_INFRA_MMSYS0_SET			0x0c14
#define MT6855_INFRA_MMSYS0_CLR			0x0c18
#define MT6855_INFRA_MMSYS0_STA			0x0c1c
#define MT6855_INFRA_MMSYS1_SET			0x0c24
#define MT6855_INFRA_MMSYS1_CLR			0x0c28
#define MT6855_INFRA_MMSYS1_STA			0x0c2c

#define MT6855_BUS_PROT_MMSYS0_CAM_MAIN		(BIT(16) | BIT(26))
#define MT6855_BUS_PROT_MMSYS1_CAM_MAIN		(BIT(9) | BIT(10))

/* CAMSYS CG_CLR (offset 0x08) masks matching stock scpsys subsys/lp clocks */
#define MT6855_CAMSYS_MAIN_BASE			0x1a000000UL
#define MT6855_CAMSYS_RAWA_BASE			0x1a04f000UL
#define MT6855_CAMSYS_RAWB_BASE			0x1a06f000UL
#define MT6855_CAMSYS_CG_CLR_OFS		0x0008
#define MT6855_CAM_MAIN_SUBSYS_CG_MASK		(BIT(0) | BIT(2) | BIT(18) | BIT(19))
#define MT6855_CAM_SUB_SUBSYS_CG_MASK		BIT(0)

#define MT6855_POLL_DELAY_US			10
#define MT6855_POLL_TIMEOUT_US			100000

struct mt6855_bp_entry {
	u32 set_ofs;
	u32 clr_ofs;
	u32 sta_ofs;
	u32 mask;
};

struct mt6855_hw_pd {
	struct generic_pm_domain genpd;
	u32 id;
	u32 ctl_offs;
	u32 sta_mask;
	bool is_pwr_con_on;
	bool has_sram_pdn;
	const char *basic_clk_name;
	struct clk *basic_clk;
	phys_addr_t subsys_cg_phys;
	u32 subsys_cg_clr_mask;
	void __iomem *subsys_cg_base;
	const struct mt6855_bp_entry *bp;
	unsigned int num_bp;
};

#define to_mt6855_hw_pd(gpd) container_of(gpd, struct mt6855_hw_pd, genpd)

static void __iomem *mt6855_spm_base;
static void __iomem *mt6855_infra_base;
static struct device_node *mt6855_scpsys_np;

static int mt6855_always_on_noop(struct generic_pm_domain *genpd)
{
	return 0;
}

static bool mt6855_hw_pd_is_on(struct mt6855_hw_pd *pd)
{
	u32 val, val2;

	if (pd->is_pwr_con_on) {
		val = readl(mt6855_spm_base + pd->ctl_offs);
		return (val & (PWR_ACK_BIT | PWR_ACK_2ND_BIT)) ==
		       (PWR_ACK_BIT | PWR_ACK_2ND_BIT);
	}

	val = readl(mt6855_spm_base + MT6855_SPM_PWR_STATUS);
	val2 = readl(mt6855_spm_base + MT6855_SPM_PWR_STATUS_2ND);
	return (val & pd->sta_mask) && (val2 & pd->sta_mask);
}

static int mt6855_hw_pd_power_on(struct generic_pm_domain *genpd)
{
	struct mt6855_hw_pd *pd = to_mt6855_hw_pd(genpd);
	void __iomem *ctl = mt6855_spm_base + pd->ctl_offs;
	u32 val;
	unsigned int i;
	int ret;

	if (!mt6855_spm_base)
		return -ENODEV;

	/* Lazily acquire & prepare basic TOPCKGEN clock (e.g. "cam") once topckgen probes. */
	if (pd->basic_clk_name && !pd->basic_clk && mt6855_scpsys_np) {
		struct clk *c = of_clk_get_by_name(mt6855_scpsys_np,
						   pd->basic_clk_name);
		if (!IS_ERR(c)) {
			if (!clk_prepare(c))
				pd->basic_clk = c;
			else
				clk_put(c);
		}
	}

	if (pd->basic_clk) {
		ret = clk_enable(pd->basic_clk);
		if (ret) {
			pr_err("mt6855-scpsys: %s basic clk enable failed: %d\n",
			       genpd->name, ret);
			return ret;
		}
	}

	/* MTCMOS power-on sequence matching stock mtk-scpsys.ko */
	val = readl(ctl);
	val |= PWR_ON_BIT;
	writel(val, ctl);
	val |= PWR_ON_2ND_BIT;
	writel(val, ctl);

	ret = readx_poll_timeout(mt6855_hw_pd_is_on, pd, val, val,
				 MT6855_POLL_DELAY_US, MT6855_POLL_TIMEOUT_US);
	if (ret) {
		pr_err("mt6855-scpsys: %s (id=%u) PWR_ACK timeout (ctl=0x%08x sta=0x%08x/0x%08x)\n",
		       genpd->name, pd->id, readl(ctl),
		       readl(mt6855_spm_base + MT6855_SPM_PWR_STATUS),
		       readl(mt6855_spm_base + MT6855_SPM_PWR_STATUS_2ND));
		goto err_clk;
	}

	udelay(30);

	val = readl(ctl);
	val &= ~PWR_CLK_DIS_BIT;
	writel(val, ctl);
	val &= ~PWR_ISO_BIT;
	writel(val, ctl);
	val |= PWR_RST_B_BIT;
	writel(val, ctl);

	/* Ungate subsystem LARB/GALS clocks before SRAM wake & bus-prot release */
	if (pd->subsys_cg_base && pd->subsys_cg_clr_mask)
		writel(pd->subsys_cg_clr_mask,
		       pd->subsys_cg_base + MT6855_CAMSYS_CG_CLR_OFS);

	if (pd->has_sram_pdn) {
		val = readl(ctl);
		val &= ~PWR_SRAM_PDN_BIT;
		writel(val, ctl);

		ret = readl_poll_timeout(ctl, val, !(val & PWR_SRAM_PDN_ACK_BIT),
					 MT6855_POLL_DELAY_US,
					 MT6855_POLL_TIMEOUT_US);
		if (ret) {
			pr_err("mt6855-scpsys: %s (id=%u) SRAM wake timeout (ctl=0x%08x)\n",
			       genpd->name, pd->id, val);
			goto err_clk;
		}
	}

	if (pd->num_bp && mt6855_infra_base) {
		for (i = 0; i < pd->num_bp; i++)
			writel(pd->bp[i].mask,
			       mt6855_infra_base + pd->bp[i].clr_ofs);
	}

	pr_info("mt6855-scpsys: powered ON %s (id=%u, ctl=0x%08x)\n",
		genpd->name, pd->id, readl(ctl));
	return 0;

err_clk:
	if (pd->basic_clk)
		clk_disable(pd->basic_clk);
	return ret;
}

static int mt6855_hw_pd_power_off(struct generic_pm_domain *genpd)
{
	struct mt6855_hw_pd *pd = to_mt6855_hw_pd(genpd);
	void __iomem *ctl = mt6855_spm_base + pd->ctl_offs;
	u32 val;
	int i, ret;

	if (!mt6855_spm_base)
		return -ENODEV;

	if (pd->num_bp && mt6855_infra_base) {
		for (i = (int)pd->num_bp - 1; i >= 0; i--) {
			writel(pd->bp[i].mask,
			       mt6855_infra_base + pd->bp[i].set_ofs);
			ret = readl_poll_timeout(mt6855_infra_base + pd->bp[i].sta_ofs,
						 val,
						 (val & pd->bp[i].mask) == pd->bp[i].mask,
						 MT6855_POLL_DELAY_US,
						 MT6855_POLL_TIMEOUT_US);
			if (ret) {
				pr_err("mt6855-scpsys: %s (id=%u) bus-prot set timeout (idx=%d sta=0x%08x)\n",
				       genpd->name, pd->id, i, val);
				return ret;
			}
		}
	}

	if (pd->has_sram_pdn) {
		val = readl(ctl);
		val |= PWR_SRAM_PDN_BIT;
		writel(val, ctl);

		ret = readl_poll_timeout(ctl, val,
					 (val & PWR_SRAM_PDN_ACK_BIT) == PWR_SRAM_PDN_ACK_BIT,
					 MT6855_POLL_DELAY_US,
					 MT6855_POLL_TIMEOUT_US);
		if (ret) {
			pr_err("mt6855-scpsys: %s (id=%u) SRAM pdn timeout (ctl=0x%08x)\n",
			       genpd->name, pd->id, val);
			return ret;
		}
	}

	val = readl(ctl);
	val |= PWR_ISO_BIT;
	writel(val, ctl);
	val |= PWR_CLK_DIS_BIT;
	writel(val, ctl);
	val &= ~PWR_RST_B_BIT;
	writel(val, ctl);
	val &= ~(PWR_ON_BIT | PWR_ON_2ND_BIT);
	writel(val, ctl);

	ret = readx_poll_timeout(mt6855_hw_pd_is_on, pd, val, !val,
				 MT6855_POLL_DELAY_US, MT6855_POLL_TIMEOUT_US);
	if (ret)
		pr_warn("mt6855-scpsys: %s (id=%u) PWR_OFF ack timeout (ctl=0x%08x)\n",
			genpd->name, pd->id, readl(ctl));

	if (pd->basic_clk)
		clk_disable(pd->basic_clk);

	pr_info("mt6855-scpsys: powered OFF %s (id=%u, ctl=0x%08x)\n",
		genpd->name, pd->id, readl(ctl));
	return 0;
}

static struct generic_pm_domain mt6855_conn_pd = {
	.name = "mt6855-conn",
	.flags = GENPD_FLAG_ALWAYS_ON,
	.power_on = mt6855_always_on_noop,
	.power_off = mt6855_always_on_noop,
};

static struct generic_pm_domain mt6855_ufs0_pd = {
	.name = "mt6855-ufs0",
	.flags = GENPD_FLAG_ALWAYS_ON,
	.power_on = mt6855_always_on_noop,
	.power_off = mt6855_always_on_noop,
};

static struct generic_pm_domain mt6855_audio_pd = {
	.name = "mt6855-audio",
	.flags = GENPD_FLAG_ALWAYS_ON,
	.power_on = mt6855_always_on_noop,
	.power_off = mt6855_always_on_noop,
};

static struct generic_pm_domain mt6855_disp_pd = {
	.name = "mt6855-disp",
	.flags = GENPD_FLAG_ALWAYS_ON,
	.power_on = mt6855_always_on_noop,
	.power_off = mt6855_always_on_noop,
};

static struct generic_pm_domain mt6855_mm_infra_pd = {
	.name = "mt6855-mm_infra",
	.flags = GENPD_FLAG_ALWAYS_ON,
	.power_on = mt6855_always_on_noop,
	.power_off = mt6855_always_on_noop,
};

static const struct mt6855_bp_entry mt6855_cam_main_bp[] = {
	{
		.set_ofs = MT6855_INFRA_MMSYS0_SET,
		.clr_ofs = MT6855_INFRA_MMSYS0_CLR,
		.sta_ofs = MT6855_INFRA_MMSYS0_STA,
		.mask = MT6855_BUS_PROT_MMSYS0_CAM_MAIN,
	},
	{
		.set_ofs = MT6855_INFRA_MMSYS1_SET,
		.clr_ofs = MT6855_INFRA_MMSYS1_CLR,
		.sta_ofs = MT6855_INFRA_MMSYS1_STA,
		.mask = MT6855_BUS_PROT_MMSYS1_CAM_MAIN,
	},
};

static struct mt6855_hw_pd mt6855_cam_main_pd = {
	.genpd = {
		.name = "mt6855-cam_main",
		.power_on = mt6855_hw_pd_power_on,
		.power_off = mt6855_hw_pd_power_off,
	},
	.id = MT6855_POWER_DOMAIN_CAM_MAIN,
	.ctl_offs = 0x0e44,
	.sta_mask = BIT(17),
	.has_sram_pdn = true,
	.basic_clk_name = "cam",
	.subsys_cg_phys = MT6855_CAMSYS_MAIN_BASE,
	.subsys_cg_clr_mask = MT6855_CAM_MAIN_SUBSYS_CG_MASK,
	.bp = mt6855_cam_main_bp,
	.num_bp = ARRAY_SIZE(mt6855_cam_main_bp),
};

static struct mt6855_hw_pd mt6855_cam_suba_pd = {
	.genpd = {
		.name = "mt6855-cam_suba",
		.power_on = mt6855_hw_pd_power_on,
		.power_off = mt6855_hw_pd_power_off,
	},
	.id = MT6855_POWER_DOMAIN_CAM_SUBA,
	.ctl_offs = 0x0e4c,
	.sta_mask = BIT(19),
	.has_sram_pdn = true,
	.subsys_cg_phys = MT6855_CAMSYS_RAWA_BASE,
	.subsys_cg_clr_mask = MT6855_CAM_SUB_SUBSYS_CG_MASK,
};

static struct mt6855_hw_pd mt6855_cam_subb_pd = {
	.genpd = {
		.name = "mt6855-cam_subb",
		.power_on = mt6855_hw_pd_power_on,
		.power_off = mt6855_hw_pd_power_off,
	},
	.id = MT6855_POWER_DOMAIN_CAM_SUBB,
	.ctl_offs = 0x0e50,
	.sta_mask = BIT(20),
	.has_sram_pdn = true,
	.subsys_cg_phys = MT6855_CAMSYS_RAWB_BASE,
	.subsys_cg_clr_mask = MT6855_CAM_SUB_SUBSYS_CG_MASK,
};

static struct mt6855_hw_pd mt6855_csi_rx_pd = {
	.genpd = {
		.name = "mt6855-csi_rx",
		.power_on = mt6855_hw_pd_power_on,
		.power_off = mt6855_hw_pd_power_off,
	},
	.id = MT6855_POWER_DOMAIN_CSI_RX,
	.ctl_offs = 0x0f48,
	.sta_mask = PWR_ACK_BIT | PWR_ACK_2ND_BIT,
	.is_pwr_con_on = true,
	.has_sram_pdn = false,
};

static struct generic_pm_domain *mt6855_scpsys_domains[MT6855_POWER_DOMAIN_NR] = {
	[MT6855_POWER_DOMAIN_CONN] = &mt6855_conn_pd,
	[MT6855_POWER_DOMAIN_UFS0_SHUTDOWN] = &mt6855_ufs0_pd,
	[MT6855_POWER_DOMAIN_AUDIO] = &mt6855_audio_pd,
	[MT6855_POWER_DOMAIN_CAM_MAIN] = &mt6855_cam_main_pd.genpd,
	[MT6855_POWER_DOMAIN_CAM_SUBA] = &mt6855_cam_suba_pd.genpd,
	[MT6855_POWER_DOMAIN_CAM_SUBB] = &mt6855_cam_subb_pd.genpd,
	[MT6855_POWER_DOMAIN_DISP] = &mt6855_disp_pd,
	[MT6855_POWER_DOMAIN_MM_INFRA] = &mt6855_mm_infra_pd,
	[MT6855_POWER_DOMAIN_CSI_RX] = &mt6855_csi_rx_pd.genpd,
};

static struct genpd_onecell_data mt6855_scpsys_pd_data = {
	.domains = mt6855_scpsys_domains,
	.num_domains = ARRAY_SIZE(mt6855_scpsys_domains),
};

static int __init mt6855_init_hw_pd(struct mt6855_hw_pd *pd)
{
	bool is_on;

	if (pd->subsys_cg_phys) {
		pd->subsys_cg_base = ioremap(pd->subsys_cg_phys, SZ_4K);
		if (!pd->subsys_cg_base)
			return -ENOMEM;
	}

	is_on = mt6855_hw_pd_is_on(pd);
	return pm_genpd_init(&pd->genpd, NULL, !is_on);
}

static int __init mt6855_scpsys_ufs_init(void)
{
	struct device_node *np, *infra_np;
	int ret;

	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6855-scpsys");
	if (!np)
		return 0;

	/* Yield to mtk-pm-domains when mainline child power-domain nodes exist. */
	if (of_get_available_child_count(np) > 0) {
		of_node_put(np);
		return 0;
	}

	mt6855_spm_base = of_iomap(np, 0);
	if (!mt6855_spm_base) {
		pr_err("mt6855-scpsys: failed to map SPM registers\n");
		of_node_put(np);
		return -ENOMEM;
	}

	infra_np = of_parse_phandle(np, "infracfg", 0);
	if (!infra_np)
		infra_np = of_find_compatible_node(NULL, NULL,
						   "mediatek,mt6855-infracfg_ao");
	if (infra_np) {
		mt6855_infra_base = of_iomap(infra_np, 0);
		of_node_put(infra_np);
	}
	if (!mt6855_infra_base)
		pr_warn("mt6855-scpsys: infracfg_ao not mapped; bus-prot skipped\n");

	/* Keep a reference on scpsys np for lazy basic clock lookup */
	mt6855_scpsys_np = of_node_get(np);

	ret = pm_genpd_init(&mt6855_conn_pd, NULL, false);
	if (ret)
		goto out_put;
	ret = pm_genpd_init(&mt6855_ufs0_pd, NULL, false);
	if (ret)
		goto out_put;
	ret = pm_genpd_init(&mt6855_audio_pd, NULL, false);
	if (ret)
		goto out_put;
	ret = pm_genpd_init(&mt6855_disp_pd, NULL, false);
	if (ret)
		goto out_put;
	ret = pm_genpd_init(&mt6855_mm_infra_pd, NULL, false);
	if (ret)
		goto out_put;

	ret = mt6855_init_hw_pd(&mt6855_cam_main_pd);
	if (ret)
		goto out_put;
	ret = mt6855_init_hw_pd(&mt6855_cam_suba_pd);
	if (ret)
		goto out_put;
	ret = mt6855_init_hw_pd(&mt6855_cam_subb_pd);
	if (ret)
		goto out_put;
	ret = mt6855_init_hw_pd(&mt6855_csi_rx_pd);
	if (ret)
		goto out_put;

	/* Subdomain hierarchy matching stock scp_subdomain_mt6855 */
	ret = pm_genpd_add_subdomain(&mt6855_mm_infra_pd,
				     &mt6855_cam_main_pd.genpd);
	if (ret)
		pr_warn("mt6855-scpsys: MM_INFRA -> CAM_MAIN subdomain failed: %d\n",
			ret);
	ret = pm_genpd_add_subdomain(&mt6855_cam_main_pd.genpd,
				     &mt6855_cam_suba_pd.genpd);
	if (ret)
		pr_warn("mt6855-scpsys: CAM_MAIN -> CAM_SUBA subdomain failed: %d\n",
			ret);
	ret = pm_genpd_add_subdomain(&mt6855_cam_main_pd.genpd,
				     &mt6855_cam_subb_pd.genpd);
	if (ret)
		pr_warn("mt6855-scpsys: CAM_MAIN -> CAM_SUBB subdomain failed: %d\n",
			ret);

	ret = of_genpd_add_provider_onecell(np, &mt6855_scpsys_pd_data);
	if (ret)
		pr_err("mt6855-scpsys: failed to add genpd provider: %d\n", ret);
	else
		pr_info("mt6855-scpsys: registered always-on (CONN=1, UFS0=2, AUDIO=3, DISP=12, MM_INFRA=13) + HW MTCMOS camera domains (CAM_MAIN=9, CAM_SUBA=10, CAM_SUBB=11, CSI_RX=15)\n");

	of_node_put(np);

	/*
	 * Stock vendor_boot_a dispsys_config/disp_ovl0 nodes reference vendor
	 * DVFSRC vcore, DISP IOMMU, GCE mailbox, and interconnects that have no
	 * mainline drivers yet (mediatek-drm falls back to CPU writes and CMA).
	 * Mark those unbound supplier fwnodes initialized so fw_devlink does
	 * not defer dispsys_config or disp_ovl0 indefinitely.
	 */
	{
		static const char *const disp_nodes[] = {
			"mediatek,mt6855-mmsys",
			"mediatek,mt6855-disp-ovl",
		};
		static const struct {
			const char *prop;
			const char *cells;
		} disp_props[] = {
			{ "dvfsrc-vcore-supply", NULL },
			{ "mmdvfs-dvfsrc-vcore-supply", NULL },
			{ "iommus", "#iommu-cells" },
			{ "mboxes", "#mbox-cells" },
			{ "interconnects", "#interconnect-cells" },
		};
		int d, p;

		for (d = 0; d < ARRAY_SIZE(disp_nodes); d++) {
			struct device_node *dnp = NULL;

			for_each_compatible_node(dnp, NULL, disp_nodes[d]) {
				for (p = 0; p < ARRAY_SIZE(disp_props); p++) {
					struct of_phandle_iterator it;
					int err;

					of_for_each_phandle(&it, err, dnp,
							    disp_props[p].prop,
							    disp_props[p].cells,
							    0) {
						if (it.node)
							fwnode_dev_initialized(
								of_fwnode_handle(it.node),
								true);
					}
				}
			}
		}
	}

	/*
	 * Stock vendor_boot_a consys@18002000 references infracfg_ao's ccif
	 * clock (optional in wmt_drv; wmt_drv ungates CCIF4 directly).  Mark
	 * infracfg_ao initialized so fw_devlink does not defer consys@18002000.
	 */
	{
		struct device_node *inf_np =
			of_find_compatible_node(NULL, NULL, "mediatek,mt6855-infracfg_ao");
		if (inf_np) {
			fwnode_dev_initialized(of_fwnode_handle(inf_np), true);
			of_node_put(inf_np);
		}
	}

	/*
	 * Before MT6363 SPMI regulators are enabled, mark the LK-powered UFS
	 * regulator fwnodes (vcc/vccq/vccq2) as initialized so fw_devlink does
	 * not defer 112b0000.ufshci indefinitely waiting on SPMI/PMIC.
	 */
	if (!IS_ENABLED(CONFIG_REGULATOR_MT6363)) {
		static const char *const ufs_supplies[] = {
			"vcc-supply", "vccq-supply", "vccq2-supply",
		};
		struct device_node *ufs_np =
			of_find_compatible_node(NULL, NULL, "mediatek,mt8183-ufshci");
		int i;

		if (ufs_np) {
			for (i = 0; i < ARRAY_SIZE(ufs_supplies); i++) {
				struct device_node *reg_np =
					of_parse_phandle(ufs_np, ufs_supplies[i], 0);
				if (reg_np) {
					fwnode_dev_initialized(of_fwnode_handle(reg_np), true);
					of_node_put(reg_np);
				}
			}
			of_node_put(ufs_np);
		}
	}

	return ret;

out_put:
	of_node_put(np);
	return ret;
}
arch_initcall(mt6855_scpsys_ufs_init);
