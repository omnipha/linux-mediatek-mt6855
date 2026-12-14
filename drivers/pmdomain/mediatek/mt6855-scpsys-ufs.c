// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MT6855 flat-DT SCPSYS always-on bridge for UFS0_SHUTDOWN (domain ID 2).
 *
 * Stock vendor_boot DTBs describe power-controller@1C001000 as a flat node
 * with #power-domain-cells = <1>, no power-domain@N child nodes, and 27
 * camera/ISP/VDEC clock references.  LK leaves UFS0 powered on and MT6855
 * UFS0 MTCMOS must never be gated during early bring-up.  Register domain 2
 * as GENPD_FLAG_ALWAYS_ON (no hardware register writes) only when the flat
 * vendor layout is present, leaving mainline child-node DTs untouched.
 */

#include <linux/fwnode.h>
#include <linux/init.h>
#include <linux/of.h>
#include <linux/pm_domain.h>
#include <linux/slab.h>

#define MT6855_POWER_DOMAIN_CONN		1
#define MT6855_POWER_DOMAIN_UFS0_SHUTDOWN	2
#define MT6855_POWER_DOMAIN_AUDIO		3
#define MT6855_POWER_DOMAIN_DISP		12
#define MT6855_SCPSYS_MIN_DOMAINS		13

static int mt6855_ufs0_noop(struct generic_pm_domain *genpd)
{
	return 0;
}

static struct generic_pm_domain mt6855_conn_pd = {
	.name = "mt6855-conn",
	.flags = GENPD_FLAG_ALWAYS_ON,
	.power_on = mt6855_ufs0_noop,
	.power_off = mt6855_ufs0_noop,
};

static struct generic_pm_domain mt6855_ufs0_pd = {
	.name = "mt6855-ufs0",
	.flags = GENPD_FLAG_ALWAYS_ON,
	.power_on = mt6855_ufs0_noop,
	.power_off = mt6855_ufs0_noop,
};

static struct generic_pm_domain mt6855_audio_pd = {
	.name = "mt6855-audio",
	.flags = GENPD_FLAG_ALWAYS_ON,
	.power_on = mt6855_ufs0_noop,
	.power_off = mt6855_ufs0_noop,
};

static struct generic_pm_domain mt6855_disp_pd = {
	.name = "mt6855-disp",
	.flags = GENPD_FLAG_ALWAYS_ON,
	.power_on = mt6855_ufs0_noop,
	.power_off = mt6855_ufs0_noop,
};

static struct generic_pm_domain *mt6855_scpsys_domains[MT6855_SCPSYS_MIN_DOMAINS] = {
	[MT6855_POWER_DOMAIN_CONN] = &mt6855_conn_pd,
	[MT6855_POWER_DOMAIN_UFS0_SHUTDOWN] = &mt6855_ufs0_pd,
	[MT6855_POWER_DOMAIN_AUDIO] = &mt6855_audio_pd,
	[MT6855_POWER_DOMAIN_DISP] = &mt6855_disp_pd,
};

static struct genpd_onecell_data mt6855_scpsys_pd_data = {
	.domains = mt6855_scpsys_domains,
	.num_domains = ARRAY_SIZE(mt6855_scpsys_domains),
};

static int __init mt6855_scpsys_ufs_init(void)
{
	struct device_node *np;
	int ret;

	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6855-scpsys");
	if (!np)
		return 0;

	/* Yield to mtk-pm-domains when mainline child power-domain nodes exist. */
	if (of_get_available_child_count(np) > 0) {
		of_node_put(np);
		return 0;
	}

	ret = pm_genpd_init(&mt6855_conn_pd, NULL, false);
	if (ret) {
		of_node_put(np);
		return ret;
	}

	ret = pm_genpd_init(&mt6855_ufs0_pd, NULL, false);
	if (ret) {
		of_node_put(np);
		return ret;
	}

	ret = pm_genpd_init(&mt6855_audio_pd, NULL, false);
	if (ret) {
		of_node_put(np);
		return ret;
	}

	ret = pm_genpd_init(&mt6855_disp_pd, NULL, false);
	if (ret) {
		of_node_put(np);
		return ret;
	}

	ret = of_genpd_add_provider_onecell(np, &mt6855_scpsys_pd_data);
	if (ret)
		pr_err("mt6855-scpsys-ufs: failed to add genpd provider: %d\n", ret);
	else
		pr_info("mt6855-scpsys-ufs: registered always-on CONN (id=%d), UFS0 (id=%d), AUDIO (id=%d) and DISP (id=%d) domains\n",
			MT6855_POWER_DOMAIN_CONN,
			MT6855_POWER_DOMAIN_UFS0_SHUTDOWN,
			MT6855_POWER_DOMAIN_AUDIO,
			MT6855_POWER_DOMAIN_DISP);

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
		struct device_node *infra_np =
			of_find_compatible_node(NULL, NULL, "mediatek,mt6855-infracfg_ao");
		if (infra_np) {
			fwnode_dev_initialized(of_fwnode_handle(infra_np), true);
			of_node_put(infra_np);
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
}
arch_initcall(mt6855_scpsys_ufs_init);
