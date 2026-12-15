// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek SPMI PMIC MFD parent driver (MT6363, MT6369, MT6685).
 *
 * Initializes the shared 16-bit-address / 8-bit-value SPMI extended regmap
 * on the SPMI slave device and populates DT child platform devices
 * (regulators, AUXADC, PMIC keys, RTC) via devm_of_platform_populate().
 */

#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/spmi.h>

struct mtk_spmi_pmic_info {
	const char *name;
	u16 cid_reg_lo;
	u16 cid_reg_hi;
	u16 max_register;
};

static const struct mtk_spmi_pmic_info mt6363_info = {
	.name = "mt6363",
	.cid_reg_lo = 0x0008,
	.cid_reg_hi = 0x0009,
	.max_register = 0x2000,
};

static const struct mtk_spmi_pmic_info mt6369_info = {
	.name = "mt6369",
	.cid_reg_lo = 0x0008,
	.cid_reg_hi = 0x0009,
	.max_register = 0x2800,
};

static const struct mtk_spmi_pmic_info mt6685_info = {
	.name = "mt6685",
	.cid_reg_lo = 0x0000,
	.cid_reg_hi = 0x0001,
	.max_register = 0x2000,
};

static const struct of_device_id mtk_spmi_pmic_skip_children[] = {
#if !IS_ENABLED(CONFIG_MFD_MT6369_CONSYS_STAGE_B)
	/*
	 * Defer CONNSYS PMIC/clock child binding until Stage B CONNSYS PMIC
	 * handoff (CONFIG_MFD_MT6369_CONSYS_STAGE_B) is enabled. Populating
	 * mt6363-consys without kernel-owned MT6369 VCN33_1/VCN33_2 and
	 * MT6685 CONCK bring-up causes wmt_drv to enter its regulator-backed
	 * VRFIO18 path and skip its MT6855 SPMI fallback, leaving MT6631 RF
	 * rails off and triggering an RF-cal firmware assert followed by a
	 * dump_peri_bus_log SError panic (93fd2c380).
	 */
	{ .compatible = "mediatek,mt6363-consys" },
	{ .compatible = "mediatek,mt6369-consys" },
	{ .compatible = "mediatek,mt6685-consys" },
#endif
	/*
	 * Skip standalone platform device creation for mt6369-auxadc
	 * ("mediatek,mt6368-auxadc", no mainline driver yet). Creating an
	 * unbound platform device causes fw_devlink to defer mt6369codec
	 * indefinitely at boot even after fwnode_dev_initialized().
	 */
	{ .compatible = "mediatek,mt6368-auxadc" },
	{ /* sentinel */ }
};

static void mtk_spmi_pmic_unregister_pdev(void *data)
{
	platform_device_unregister(data);
}

static void mtk_spmi_pmic_destroy_of_pdev(void *data)
{
	of_platform_device_destroy(data, NULL);
}

static int mtk_spmi_pmic_populate_children(struct device *dev)
{
	for_each_available_child_of_node_scoped(dev->of_node, child) {
		struct platform_device *pdev;
		int ret;

		if (!of_property_present(child, "compatible"))
			continue;

		if (of_match_node(mtk_spmi_pmic_skip_children, child)) {
			dev_info(dev, "skipping %pOF (deferred/unmanaged child)\n",
				 child);
			continue;
		}

		pdev = of_platform_device_create(child, NULL, dev);
		if (!pdev)
			continue;

		ret = devm_add_action_or_reset(dev, mtk_spmi_pmic_destroy_of_pdev,
					       &pdev->dev);
		if (ret)
			return ret;
	}

	return 0;
}

static int mtk_spmi_pmic_probe(struct spmi_device *sdev)
{
	struct device *dev = &sdev->dev;
	const struct mtk_spmi_pmic_info *info;
	struct regmap_config cfg = {
		.reg_bits = 16,
		.val_bits = 8,
		.fast_io = true,
	};
	struct regmap *regmap;
	unsigned int lo = 0, hi = 0;
	int ret;

	info = of_device_get_match_data(dev);
	if (!info)
		return -EINVAL;

	cfg.max_register = info->max_register;

	regmap = devm_regmap_init_spmi_ext(sdev, &cfg);
	if (IS_ERR(regmap))
		return dev_err_probe(dev, PTR_ERR(regmap),
				     "failed to init SPMI regmap\n");

	/*
	 * First SPMI read wakes the slave if the bootloader left it in sleep
	 * mode; read chip ID bytes twice and log for boot-time verification.
	 */
	regmap_read(regmap, info->cid_reg_lo, &lo);
	ret = regmap_read(regmap, info->cid_reg_lo, &lo);
	if (!ret)
		ret = regmap_read(regmap, info->cid_reg_hi, &hi);

	if (ret)
		dev_warn(dev, "%s (USID 0x%x): chip ID read failed: %d\n",
			 info->name, sdev->usid, ret);
	else
		dev_info(dev, "%s (USID 0x%x): SPMI bound, CID=0x%02x%02x\n",
			 info->name, sdev->usid, hi, lo);

	/*
	 * Stock MT6369 audio nodes (mt6369codec, accdet) reference
	 * mt6369-auxadc (skipped above; no mainline driver yet) and VANT18
	 * (left boot-on by LK; deferred in Stage A regulator bring-up #45).
	 * Mark both supplier fwnodes initialized BEFORE populating child
	 * platform devices so fw_devlink never defers mt6369codec or accdet.
	 */
	if (!strcmp(info->name, "mt6369")) {
		struct device_node *aux_np __free(device_node) =
			of_get_child_by_name(dev->of_node, "mt6369-auxadc");
		struct device_node *reg_np __free(device_node) =
			of_get_child_by_name(dev->of_node, "regulators");

		if (aux_np)
			fwnode_dev_initialized(of_fwnode_handle(aux_np), true);

		if (reg_np) {
			struct device_node *vant_np __free(device_node) =
				of_get_child_by_name(reg_np, "VANT18");
			if (vant_np)
				fwnode_dev_initialized(of_fwnode_handle(vant_np), true);
		}
	}

	ret = mtk_spmi_pmic_populate_children(dev);
	if (ret)
		return ret;

	/*
	 * Stock vendor_boot DTs place MT6363 and MT6369 regulators in a child
	 * "regulators" node without a compatible string, so
	 * mtk_spmi_pmic_populate_children() skips it. Spawn the matching
	 * regulator platform device explicitly in that case (while keeping
	 * *-consys children skipped per mtk_spmi_pmic_skip_children).
	 */
	if (!strcmp(info->name, "mt6363") || !strcmp(info->name, "mt6369")) {
		const char *reg_drv = !strcmp(info->name, "mt6363") ?
				      "mt6363-regulator" : "mt6369-regulator";
		struct device_node *reg_np __free(device_node) =
			of_get_child_by_name(dev->of_node, "regulators");

		if (reg_np && !of_property_present(reg_np, "compatible")) {
			struct platform_device *reg_pdev;

			reg_pdev = platform_device_register_data(dev, reg_drv,
								 PLATFORM_DEVID_NONE,
								 NULL, 0);
			if (IS_ERR(reg_pdev)) {
				dev_warn(dev, "failed to register %s: %ld\n",
					 reg_drv, PTR_ERR(reg_pdev));
			} else {
				ret = devm_add_action_or_reset(dev,
							       mtk_spmi_pmic_unregister_pdev,
							       reg_pdev);
				if (ret)
					return ret;
			}
		}
	}

	return 0;
}

static const struct of_device_id mtk_spmi_pmic_of_match[] = {
	{ .compatible = "mediatek,mt6363", .data = &mt6363_info },
	{ .compatible = "mediatek,mt6369", .data = &mt6369_info },
	{ .compatible = "mediatek,mt6685", .data = &mt6685_info },
	/*
	 * Skip standalone platform device creation for mt6369-auxadc
	 * ("mediatek,mt6368-auxadc", no mainline driver yet). Creating an
	 * unbound platform device causes fw_devlink to defer mt6369codec
	 * indefinitely at boot even after fwnode_dev_initialized().
	 */
	{ .compatible = "mediatek,mt6368-auxadc" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mtk_spmi_pmic_of_match);

static struct spmi_driver mtk_spmi_pmic_driver = {
	.driver = {
		.name = "mtk-spmi-pmic",
		.of_match_table = mtk_spmi_pmic_of_match,
	},
	.probe = mtk_spmi_pmic_probe,
};
module_spmi_driver(mtk_spmi_pmic_driver);

MODULE_DESCRIPTION("MediaTek SPMI PMIC MFD parent driver");
MODULE_LICENSE("GPL");
