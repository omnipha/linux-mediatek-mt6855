// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * Passive Stage B/C preparation driver for MediaTek MT6369 ("mediatek,mt6369-consys")
 * and MT6685 ("mediatek,mt6685-consys") CONNSYS PMIC/clock control children (#45).
 *
 * This driver provides an in-tree mainline binding and regmap-backed helper API
 * for MT6369 VCN33_1/VCN33_2 PMRC RC6..9 configuration and MT6685 CONCK setup,
 * intended to replace the raw SPMI fallback in out-of-tree wmt_drv once Stage B/C
 * CONNSYS handoff is integrated.
 *
 * IMPORTANT: probe() and remove() are strictly passive — they do NOT enable,
 * disable, or modify any CONNSYS/RF regulator rail or clock register. On stock
 * FDT boots, mtk-spmi-pmic continues to skip populating *-consys child nodes
 * (preserving the 93fd2c380 deferral) until full Stage B/C handoff is ready.
 */

#include <linux/mfd/mt6369-consys.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>

enum mt6369_consys_kind {
	CONSYS_KIND_MT6369 = 0,
	CONSYS_KIND_MT6685,
};

struct mt6369_consys_drvdata {
	enum mt6369_consys_kind kind;
	struct regmap *regmap;
};

static DEFINE_MUTEX(consys_pmic_lock);
static struct regmap *g_mt6369_consys_regmap;
static struct regmap *g_mt6685_consys_regmap;

struct regmap *mt6369_consys_get_regmap(void)
{
	struct regmap *r;

	mutex_lock(&consys_pmic_lock);
	r = g_mt6369_consys_regmap;
	mutex_unlock(&consys_pmic_lock);
	return r;
}
EXPORT_SYMBOL_GPL(mt6369_consys_get_regmap);

struct regmap *mt6685_consys_get_regmap(void)
{
	struct regmap *r;

	mutex_lock(&consys_pmic_lock);
	r = g_mt6685_consys_regmap;
	mutex_unlock(&consys_pmic_lock);
	return r;
}
EXPORT_SYMBOL_GPL(mt6685_consys_get_regmap);

int mt6369_consys_configure_rc(void)
{
	struct regmap *r;
	int ret;

	mutex_lock(&consys_pmic_lock);
	r = g_mt6369_consys_regmap;
	if (!r) {
		mutex_unlock(&consys_pmic_lock);
		return -ENODEV;
	}

	/* MT6369 VCN33_1: RC6/7/8/9 OP_EN=1, OP_CFG=0, OP_MODE=0 */
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_1_RC_OP_EN_LO,
				 MT6369_PMRC_RC6_RC7_MASK,
				 MT6369_PMRC_RC6_RC7_MASK);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_1_RC_OP_EN_HI,
				 MT6369_PMRC_RC8_RC9_MASK,
				 MT6369_PMRC_RC8_RC9_MASK);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_1_RC_OP_CFG_LO,
				 MT6369_PMRC_RC6_RC7_MASK, 0);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_1_RC_OP_CFG_HI,
				 MT6369_PMRC_RC8_RC9_MASK, 0);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_1_RC_OP_MODE_LO,
				 MT6369_PMRC_RC6_RC7_MASK, 0);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_1_RC_OP_MODE_HI,
				 MT6369_PMRC_RC8_RC9_MASK, 0);
	if (ret)
		goto out;

	/* MT6369 VCN33_2: RC6/9 OP_EN=1, OP_CFG=0, OP_MODE=0 */
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_2_RC_OP_EN_LO,
				 MT6369_PMRC_RC6_MASK, MT6369_PMRC_RC6_MASK);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_2_RC_OP_EN_HI,
				 MT6369_PMRC_RC9_MASK, MT6369_PMRC_RC9_MASK);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_2_RC_OP_CFG_LO,
				 MT6369_PMRC_RC6_MASK, 0);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_2_RC_OP_CFG_HI,
				 MT6369_PMRC_RC9_MASK, 0);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_2_RC_OP_MODE_LO,
				 MT6369_PMRC_RC6_MASK, 0);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6369_LDO_VCN33_2_RC_OP_MODE_HI,
				 MT6369_PMRC_RC9_MASK, 0);

out:
	mutex_unlock(&consys_pmic_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mt6369_consys_configure_rc);

int mt6369_consys_set_vcn33_2_vosel(u8 vosel)
{
	struct regmap *r;
	int ret;

	mutex_lock(&consys_pmic_lock);
	r = g_mt6369_consys_regmap;
	if (!r) {
		mutex_unlock(&consys_pmic_lock);
		return -ENODEV;
	}

	ret = regmap_update_bits(r, MT6369_LDO_VCN33_2_ELR0,
				 MT6369_LDO_VCN33_2_VOSEL_MASK,
				 vosel & MT6369_LDO_VCN33_2_VOSEL_MASK);
	mutex_unlock(&consys_pmic_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mt6369_consys_set_vcn33_2_vosel);

int mt6685_consys_conck_enable(void)
{
	struct regmap *r;
	int ret;

	mutex_lock(&consys_pmic_lock);
	r = g_mt6685_consys_regmap;
	if (!r) {
		mutex_unlock(&consys_pmic_lock);
		return -ENODEV;
	}

	ret = regmap_write(r, MT6685_TOP_DIG_WPK_KEY_L,
			   MT6685_TOP_DIG_WPK_UNLOCK_L);
	if (ret)
		goto out;
	ret = regmap_write(r, MT6685_TOP_DIG_WPK_KEY_H,
			   MT6685_TOP_DIG_WPK_UNLOCK_H);
	if (ret)
		goto relock;

	ret = regmap_update_bits(r, MT6685_CONCK_CTRL_REG,
				 MT6685_CONCK_CTRL_MASK, 0);

relock:
	regmap_write(r, MT6685_TOP_DIG_WPK_KEY_L, 0x00);
	regmap_write(r, MT6685_TOP_DIG_WPK_KEY_H, 0x00);
out:
	mutex_unlock(&consys_pmic_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mt6685_consys_conck_enable);

static int mt6369_consys_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6369_consys_drvdata *data;
	struct regmap *regmap;
	enum mt6369_consys_kind kind;

	if (!dev->parent)
		return -ENODEV;

	regmap = dev_get_regmap(dev->parent, NULL);
	if (!regmap)
		return -EPROBE_DEFER;

	kind = (uintptr_t)of_device_get_match_data(dev);

	data = devm_kzalloc(dev, sizeof(*data), GFP_KERNEL);
	if (!data)
		return -ENOMEM;

	data->kind = kind;
	data->regmap = regmap;
	platform_set_drvdata(pdev, data);

	mutex_lock(&consys_pmic_lock);
	if (kind == CONSYS_KIND_MT6369)
		g_mt6369_consys_regmap = regmap;
	else
		g_mt6685_consys_regmap = regmap;
	mutex_unlock(&consys_pmic_lock);

	dev_info(dev, "%s CONNSYS PMIC helper bound (passive, no RF rails touched)\n",
		 kind == CONSYS_KIND_MT6369 ? "mt6369" : "mt6685");
	return 0;
}

static void mt6369_consys_remove(struct platform_device *pdev)
{
	struct mt6369_consys_drvdata *data = platform_get_drvdata(pdev);

	mutex_lock(&consys_pmic_lock);
	if (data->kind == CONSYS_KIND_MT6369 &&
	    g_mt6369_consys_regmap == data->regmap)
		g_mt6369_consys_regmap = NULL;
	else if (data->kind == CONSYS_KIND_MT6685 &&
		 g_mt6685_consys_regmap == data->regmap)
		g_mt6685_consys_regmap = NULL;
	mutex_unlock(&consys_pmic_lock);
}

static const struct of_device_id mt6369_consys_of_match[] = {
	{ .compatible = "mediatek,mt6369-consys", .data = (void *)CONSYS_KIND_MT6369 },
	{ .compatible = "mediatek,mt6685-consys", .data = (void *)CONSYS_KIND_MT6685 },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6369_consys_of_match);

static struct platform_driver mt6369_consys_driver = {
	.driver = {
		.name = "mt6369-consys",
		.of_match_table = mt6369_consys_of_match,
	},
	.probe = mt6369_consys_probe,
	.remove = mt6369_consys_remove,
};
module_platform_driver(mt6369_consys_driver);

MODULE_DESCRIPTION("MediaTek MT6369/MT6685 CONNSYS PMIC helper (Stage B/C prep)");
MODULE_AUTHOR("Omnipha");
MODULE_LICENSE("GPL");
