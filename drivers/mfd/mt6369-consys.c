// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6369 ("mediatek,mt6369-consys") and MT6685
 * ("mediatek,mt6685-consys") CONNSYS PMIC/clock control driver (#45).
 *
 * Provides regmap-backed helpers for MT6363/MT6369 PMRC RC6..9 configuration,
 * MT6369 VCN33_2 VOSEL setup, and MT6685 CONCK enable.
 *
 * When CONFIG_MFD_MT6369_CONSYS_STAGE_B is disabled (default), probe() and
 * remove() stay strictly passive with zero register writes or regulator calls
 * (preserving the 93fd2c380 deferral).
 *
 * When CONFIG_MFD_MT6369_CONSYS_STAGE_B is enabled (requires built-in =y),
 * probe() runs the stock-verified MT6855/MT6631 CONNSYS clock and regulator
 * bring-up sequence through the Linux regulator and regmap frameworks before
 * userspace loads out-of-tree wmt_drv:
 *   1. MT6685 CONCK enable (DIG_WPK 0x039e=0x7a/0x039f=0x99, 0x1c92[3:0]=0, relock)
 *   2. MT6369 VCN33_2 voltage = 2.8 V (VOSEL 0x1db5[3:0] = 0x9)
 *   3. MT6363 VRFIO18 = 1.8 V, NORMAL mode, enabled + 300 us settle
 *   4. MT6369 VCN33_1 = 3.3 V, NORMAL mode, enabled
 *   5. MT6369 VCN33_2 = 2.8 V, NORMAL mode, enabled
 *   6. PMRC RC6..9 HW-mode config on MT6363 VRFIO18 and MT6369 VCN33_1/VCN33_2
 */

#include <linux/delay.h>
#include <linux/mfd/mt6369-consys.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <linux/spmi.h>

enum mt6369_consys_kind {
	CONSYS_KIND_MT6369 = 0,
	CONSYS_KIND_MT6685,
};

struct mt6369_consys_drvdata {
	enum mt6369_consys_kind kind;
	struct regmap *regmap;
	struct regulator *vrfio18;
	struct regulator *vcn33_1;
	struct regulator *vcn33_2;
	bool stage_b_active;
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

int mt6363_consys_configure_rc(struct regmap *r)
{
	int ret;

	if (!r)
		return -ENODEV;

	mutex_lock(&consys_pmic_lock);

	/* MT6363 VRFIO18: RC6/7/8/9 OP_EN=1, OP_CFG=0, OP_MODE=0 */
	ret = regmap_update_bits(r, MT6363_LDO_VRFIO18_RC_OP_EN_LO,
				 MT6369_PMRC_RC6_RC7_MASK,
				 MT6369_PMRC_RC6_RC7_MASK);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6363_LDO_VRFIO18_RC_OP_EN_HI,
				 MT6369_PMRC_RC8_RC9_MASK,
				 MT6369_PMRC_RC8_RC9_MASK);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6363_LDO_VRFIO18_RC_OP_CFG_LO,
				 MT6369_PMRC_RC6_RC7_MASK, 0);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6363_LDO_VRFIO18_RC_OP_CFG_HI,
				 MT6369_PMRC_RC8_RC9_MASK, 0);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6363_LDO_VRFIO18_RC_OP_MODE_LO,
				 MT6369_PMRC_RC6_RC7_MASK, 0);
	if (ret)
		goto out;
	ret = regmap_update_bits(r, MT6363_LDO_VRFIO18_RC_OP_MODE_HI,
				 MT6369_PMRC_RC8_RC9_MASK, 0);

out:
	mutex_unlock(&consys_pmic_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(mt6363_consys_configure_rc);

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

static struct regmap *mt6369_consys_find_mt6363_regmap(void)
{
	struct device_node *np;
	struct spmi_device *sdev;
	struct regmap *r = NULL;

	np = of_find_compatible_node(NULL, NULL, "mediatek,mt6363");
	if (!np)
		return NULL;

	sdev = spmi_find_device_by_of_node(np);
	of_node_put(np);
	if (!sdev)
		return NULL;

	r = dev_get_regmap(&sdev->dev, NULL);
	put_device(&sdev->dev);
	return r;
}

static struct regulator *mt6369_consys_get_supply(struct device *dev,
						  const char *name)
{
	struct regulator *reg;

	/*
	 * Use optional lookup so regulator core never substitutes
	 * regulator-dummy when mt6363-regulator / mt6369-regulator are still
	 * running their asynchronous probe.
	 */
	reg = devm_regulator_get_optional(dev, name);
	if (IS_ERR(reg) && PTR_ERR(reg) == -ENODEV)
		return ERR_PTR(-EPROBE_DEFER);
	return reg;
}

static int mt6369_consys_stage_b_mt6685_init(struct device *dev,
					     struct regmap *r)
{
	unsigned int wpk_l = 0, wpk_h = 0, conck = 0;
	unsigned int bbck2 = 0, rfck1b = 0, conck1 = 0, conck2 = 0;
	int ret;

	ret = mt6685_consys_conck_enable();
	if (ret)
		return dev_err_probe(dev, ret, "MT6685 CONCK enable failed\n");

	regmap_read(r, MT6685_TOP_DIG_WPK_KEY_L, &wpk_l);
	regmap_read(r, MT6685_TOP_DIG_WPK_KEY_H, &wpk_h);
	regmap_read(r, MT6685_CONCK_CTRL_REG, &conck);
	regmap_read(r, MT6685_DCXO_EXTBUF2_CW0, &bbck2);
	regmap_read(r, MT6685_DCXO_EXTBUF7_CW0, &rfck1b);
	regmap_read(r, MT6685_DCXO_EXTBUF12_CW0, &conck1);
	regmap_read(r, MT6685_DCXO_EXTBUF13_CW0, &conck2);

	dev_info(dev,
		 "Stage B MT6685 CONCK active: WPK=0x%02x/0x%02x CONCK(0x1c92)=0x%02x BBCK2=0x%02x RFCK1B=0x%02x CONCK1=0x%02x CONCK2=0x%02x\n",
		 wpk_l, wpk_h, conck, bbck2, rfck1b, conck1, conck2);
	return 0;
}

static void mt6369_consys_stage_b_log_readback(struct device *dev,
					       struct regmap *r63,
					       struct regmap *r69)
{
	unsigned int vrfio18 = 0, vcn13 = 0;
	unsigned int rc63[6] = {};
	unsigned int vcn33_1 = 0, vcn33_2 = 0, vosel1 = 0, vosel2 = 0;
	unsigned int rc1[6] = {}, rc2[6] = {};

	regmap_read(r63, MT6363_LDO_VRFIO18_CON0, &vrfio18);
	regmap_read(r63, MT6363_LDO_VCN13_CON0, &vcn13);
	regmap_read(r63, MT6363_LDO_VRFIO18_RC_OP_EN_LO, &rc63[0]);
	regmap_read(r63, MT6363_LDO_VRFIO18_RC_OP_EN_HI, &rc63[1]);
	regmap_read(r63, MT6363_LDO_VRFIO18_RC_OP_CFG_LO, &rc63[2]);
	regmap_read(r63, MT6363_LDO_VRFIO18_RC_OP_CFG_HI, &rc63[3]);
	regmap_read(r63, MT6363_LDO_VRFIO18_RC_OP_MODE_LO, &rc63[4]);
	regmap_read(r63, MT6363_LDO_VRFIO18_RC_OP_MODE_HI, &rc63[5]);

	regmap_read(r69, MT6369_LDO_VCN33_1_CON0, &vcn33_1);
	regmap_read(r69, MT6369_LDO_VCN33_1_ELR0, &vosel1);
	regmap_read(r69, MT6369_LDO_VCN33_1_RC_OP_EN_LO, &rc1[0]);
	regmap_read(r69, MT6369_LDO_VCN33_1_RC_OP_EN_HI, &rc1[1]);
	regmap_read(r69, MT6369_LDO_VCN33_1_RC_OP_CFG_LO, &rc1[2]);
	regmap_read(r69, MT6369_LDO_VCN33_1_RC_OP_CFG_HI, &rc1[3]);
	regmap_read(r69, MT6369_LDO_VCN33_1_RC_OP_MODE_LO, &rc1[4]);
	regmap_read(r69, MT6369_LDO_VCN33_1_RC_OP_MODE_HI, &rc1[5]);

	regmap_read(r69, MT6369_LDO_VCN33_2_CON0, &vcn33_2);
	regmap_read(r69, MT6369_LDO_VCN33_2_ELR0, &vosel2);
	regmap_read(r69, MT6369_LDO_VCN33_2_RC_OP_EN_LO, &rc2[0]);
	regmap_read(r69, MT6369_LDO_VCN33_2_RC_OP_EN_HI, &rc2[1]);
	regmap_read(r69, MT6369_LDO_VCN33_2_RC_OP_CFG_LO, &rc2[2]);
	regmap_read(r69, MT6369_LDO_VCN33_2_RC_OP_CFG_HI, &rc2[3]);
	regmap_read(r69, MT6369_LDO_VCN33_2_RC_OP_MODE_LO, &rc2[4]);
	regmap_read(r69, MT6369_LDO_VCN33_2_RC_OP_MODE_HI, &rc2[5]);

	dev_info(dev,
		 "Stage B MT6363 readback: VRFIO18(0x1bcd)=0x%02x VCN13(0x1d07)=0x%02x RC=0x%02x/%02x/%02x/%02x/%02x/%02x\n",
		 vrfio18, vcn13, rc63[0], rc63[1], rc63[2], rc63[3], rc63[4], rc63[5]);
	dev_info(dev,
		 "Stage B MT6369 readback: VCN33_1(0x1c3f)=0x%02x VOSEL(0x1db1)=0x%02x RC=0x%02x/%02x/%02x/%02x/%02x/%02x; VCN33_2(0x1c4d)=0x%02x VOSEL(0x1db5)=0x%02x RC=0x%02x/%02x/%02x/%02x/%02x/%02x\n",
		 vcn33_1, vosel1, rc1[0], rc1[1], rc1[2], rc1[3], rc1[4], rc1[5],
		 vcn33_2, vosel2, rc2[0], rc2[1], rc2[2], rc2[3], rc2[4], rc2[5]);
}

static int mt6369_consys_stage_b_bringup(struct device *dev,
					 struct mt6369_consys_drvdata *data)
{
	struct regmap *r63;
	int ret;

	/* Guarantee MT6685 CONCK is bound before enabling any CONNSYS rail */
	if (!mt6685_consys_get_regmap())
		return -EPROBE_DEFER;

	r63 = mt6369_consys_find_mt6363_regmap();
	if (!r63)
		return -EPROBE_DEFER;

	data->vrfio18 = mt6369_consys_get_supply(dev, "mt6363_vrfio18");
	if (IS_ERR(data->vrfio18))
		return dev_err_probe(dev, PTR_ERR(data->vrfio18),
				     "waiting for mt6363_vrfio18\n");

	data->vcn33_1 = mt6369_consys_get_supply(dev, "mt6369_vcn33_1");
	if (IS_ERR(data->vcn33_1))
		return dev_err_probe(dev, PTR_ERR(data->vcn33_1),
				     "waiting for mt6369_vcn33_1\n");

	data->vcn33_2 = mt6369_consys_get_supply(dev, "mt6369_vcn33_2");
	if (IS_ERR(data->vcn33_2))
		return dev_err_probe(dev, PTR_ERR(data->vcn33_2),
				     "waiting for mt6369_vcn33_2\n");

	/*
	 * Stock-verified MT6855 / MT6631 power-on order (idempotent with
	 * wmt_drv):
	 *   1. MT6685 CONCK enable (DIG_WPK unlock -> 0x1c92[3:0]=0 -> relock)
	 *   2. MT6369 VCN33_2 VOSEL = 2.8 V (0x1db5[3:0] = 0x9)
	 *   3. MT6363 VRFIO18 = 1.8 V, NORMAL, enabled + 300 us settle
	 *   4. MT6369 VCN33_1 = 3.3 V, NORMAL, enabled
	 *   5. MT6369 VCN33_2 = 2.8 V, NORMAL, enabled
	 *   6. MT6363 VRFIO18 RC6..9 + MT6369 VCN33_1 RC6..9 + VCN33_2 RC6/9
	 *
	 * MT6363 VCN13 stays registered in mt6363-regulator but disabled
	 * (0x1d07=0x00), matching MT6631 PRIMARY_ADIE stock hardware state.
	 */
	ret = mt6685_consys_conck_enable();
	if (ret)
		return dev_err_probe(dev, ret, "MT6685 CONCK enable failed\n");

	ret = regulator_set_voltage(data->vcn33_2, 2800000, 2800000);
	if (ret)
		return dev_err_probe(dev, ret, "VCN33_2 set 2.8 V failed\n");

	ret = regulator_set_voltage(data->vrfio18, 1800000, 1800000);
	if (ret)
		return dev_err_probe(dev, ret, "VRFIO18 set 1.8 V failed\n");
	ret = regulator_set_mode(data->vrfio18, REGULATOR_MODE_NORMAL);
	if (ret)
		return dev_err_probe(dev, ret, "VRFIO18 set NORMAL failed\n");
	ret = regulator_enable(data->vrfio18);
	if (ret)
		return dev_err_probe(dev, ret, "VRFIO18 enable failed\n");
	usleep_range(300, 400);

	ret = regulator_set_voltage(data->vcn33_1, 3300000, 3300000);
	if (ret)
		goto err_disable_vrfio18;
	ret = regulator_set_mode(data->vcn33_1, REGULATOR_MODE_NORMAL);
	if (ret)
		goto err_disable_vrfio18;
	ret = regulator_enable(data->vcn33_1);
	if (ret)
		goto err_disable_vrfio18;

	ret = regulator_set_mode(data->vcn33_2, REGULATOR_MODE_NORMAL);
	if (ret)
		goto err_disable_vcn33_1;
	ret = regulator_enable(data->vcn33_2);
	if (ret)
		goto err_disable_vcn33_1;

	ret = mt6363_consys_configure_rc(r63);
	if (ret)
		goto err_disable_vcn33_2;

	ret = mt6369_consys_configure_rc();
	if (ret)
		goto err_disable_vcn33_2;

	data->stage_b_active = true;
	mt6369_consys_stage_b_log_readback(dev, r63, data->regmap);
	dev_info(dev, "Stage B CONNSYS PMIC handoff complete (VRFIO18/VCN33_1/VCN33_2 + RC6..9 + CONCK)\n");
	return 0;

err_disable_vcn33_2:
	regulator_disable(data->vcn33_2);
err_disable_vcn33_1:
	regulator_disable(data->vcn33_1);
err_disable_vrfio18:
	regulator_disable(data->vrfio18);
	return dev_err_probe(dev, ret, "Stage B CONNSYS PMIC bring-up failed\n");
}

static int mt6369_consys_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct mt6369_consys_drvdata *data;
	struct regmap *regmap;
	enum mt6369_consys_kind kind;
	int ret;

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

	if (IS_ENABLED(CONFIG_MFD_MT6369_CONSYS_STAGE_B)) {
		if (kind == CONSYS_KIND_MT6685)
			ret = mt6369_consys_stage_b_mt6685_init(dev, regmap);
		else
			ret = mt6369_consys_stage_b_bringup(dev, data);

		if (ret) {
			mutex_lock(&consys_pmic_lock);
			if (kind == CONSYS_KIND_MT6369 &&
			    g_mt6369_consys_regmap == regmap)
				g_mt6369_consys_regmap = NULL;
			else if (kind == CONSYS_KIND_MT6685 &&
				 g_mt6685_consys_regmap == regmap)
				g_mt6685_consys_regmap = NULL;
			mutex_unlock(&consys_pmic_lock);
			return ret;
		}
		return 0;
	}

	dev_info(dev, "%s CONNSYS PMIC helper bound (passive, no RF rails touched)\n",
		 kind == CONSYS_KIND_MT6369 ? "mt6369" : "mt6685");
	return 0;
}

static void mt6369_consys_remove(struct platform_device *pdev)
{
	struct mt6369_consys_drvdata *data = platform_get_drvdata(pdev);

	if (data->stage_b_active) {
		regulator_disable(data->vcn33_2);
		regulator_disable(data->vcn33_1);
		regulator_disable(data->vrfio18);
		data->stage_b_active = false;
	}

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

MODULE_DESCRIPTION("MediaTek MT6369/MT6685 CONNSYS PMIC helper (Stage B/C)");
MODULE_AUTHOR("Omnipha");
MODULE_LICENSE("GPL");
