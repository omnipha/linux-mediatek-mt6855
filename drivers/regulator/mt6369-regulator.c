// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2021 MediaTek Inc.
 * Copyright (c) 2026 Omnipha
 *
 * Regulator driver for MediaTek MT6369 SPMI sub-PMIC (USID 0x05, CID=0x6921),
 * modelled on drivers/regulator/mt6363-regulator.c.
 */

#include <linux/delay.h>
#include <linux/err.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/property.h>
#include <linux/regmap.h>
#include <linux/spmi.h>
#include <linux/string.h>

#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/regulator/mt6369-regulator.h>
#include <linux/regulator/of_regulator.h>

#define MT6369_REGULATOR_MODE_NORMAL	0
#define MT6369_REGULATOR_MODE_FCCM	1
#define MT6369_REGULATOR_MODE_LP	2
#define MT6369_REGULATOR_MODE_ULP	3

#define EN_SET_OFFSET			0x1
#define EN_CLR_OFFSET			0x2

/* Unlock key for BUCK_TOP FCCM/MODESET writes */
#define MT6369_BUCK_TOP_UNLOCK_VALUE	0x5543

enum {
	MT6369_ID_VBUCK1,
	MT6369_ID_VPA,
	MT6369_ID_VSRAM_CORE,
	MT6369_ID_VDIGRF,
	MT6369_ID_VAUX18,
	MT6369_ID_VUSB,
	MT6369_ID_VIBR,
	MT6369_ID_VIO28,
	MT6369_ID_VFP,
	MT6369_ID_VTP,
	MT6369_ID_VMCH,
	MT6369_ID_VMC,
	MT6369_ID_VCN33_1,
	MT6369_ID_VCN33_2,
	MT6369_ID_VAUD28,
	MT6369_ID_VANT18,
	MT6369_ID_VEFUSE,
	MT6369_ID_VMCH_EINT_HIGH,
	MT6369_ID_VMCH_EINT_LOW,
};

/**
 * struct mt6369_regulator_info - MT6369 regulator descriptor metadata
 * @desc: Standard Linux regulator descriptor
 * @lp_mode_reg: Low Power mode control register (normal/idle)
 * @lp_mode_mask: Low Power mode bitmask
 * @modeset_reg: Buck FCCM/AUTO mode control register (0 for LDOs)
 * @modeset_mask: Buck FCCM/AUTO bitmask
 */
struct mt6369_regulator_info {
	struct regulator_desc desc;
	u16 lp_mode_reg;
	u16 lp_mode_mask;
	u16 modeset_reg;
	u16 modeset_mask;
};

#define MT6369_BUCK(match, vreg, min, max, step, mset_reg, mset_bit)	\
[MT6369_ID_##vreg] = {							\
	.desc = {							\
		.name = match,						\
		.of_match = of_match_ptr(match),			\
		.ops = &mt6369_buck_ops,				\
		.type = REGULATOR_VOLTAGE,				\
		.id = MT6369_ID_##vreg,					\
		.owner = THIS_MODULE,					\
		.n_voltages = ((max) - (min)) / (step) + 1,		\
		.min_uV = min,						\
		.uV_step = step,					\
		.enable_reg = MT6369_RG_BUCK_##vreg##_EN_ADDR,		\
		.enable_mask = BIT(MT6369_RG_BUCK_##vreg##_EN_BIT),	\
		.vsel_reg = MT6369_RG_BUCK_##vreg##_VOSEL_ADDR,		\
		.vsel_mask = MT6369_RG_BUCK_##vreg##_VOSEL_MASK,	\
		.of_map_mode = mt6369_map_mode,				\
	},								\
	.lp_mode_reg = MT6369_RG_BUCK_##vreg##_LP_ADDR,			\
	.lp_mode_mask = BIT(MT6369_RG_BUCK_##vreg##_LP_BIT),		\
	.modeset_reg = mset_reg,					\
	.modeset_mask = BIT(mset_bit),					\
}

#define MT6369_LDO_LINEAR(match, vreg, min, max, step)			\
[MT6369_ID_##vreg] = {							\
	.desc = {							\
		.name = match,						\
		.of_match = of_match_ptr(match),			\
		.ops = &mt6369_ldo_linear_ops,				\
		.type = REGULATOR_VOLTAGE,				\
		.id = MT6369_ID_##vreg,					\
		.owner = THIS_MODULE,					\
		.n_voltages = ((max) - (min)) / (step) + 1,		\
		.min_uV = min,						\
		.uV_step = step,					\
		.enable_reg = MT6369_RG_LDO_##vreg##_ADDR,		\
		.enable_mask = BIT(MT6369_RG_LDO_##vreg##_EN_BIT),	\
		.vsel_reg = MT6369_RG_LDO_##vreg##_VOSEL_ADDR,		\
		.vsel_mask = MT6369_RG_LDO_##vreg##_VOSEL_MASK,		\
		.of_map_mode = mt6369_map_mode,				\
	},								\
	.lp_mode_reg = MT6369_RG_LDO_##vreg##_ADDR,			\
	.lp_mode_mask = BIT(MT6369_RG_LDO_##vreg##_LP_BIT),		\
}

#define MT6369_LDO_VT(match, vreg, vtable)				\
[MT6369_ID_##vreg] = {							\
	.desc = {							\
		.name = match,						\
		.of_match = of_match_ptr(match),			\
		.ops = &mt6369_ldo_vtable_ops,				\
		.type = REGULATOR_VOLTAGE,				\
		.id = MT6369_ID_##vreg,					\
		.owner = THIS_MODULE,					\
		.n_voltages = ARRAY_SIZE(vtable),			\
		.volt_table = vtable,					\
		.enable_reg = MT6369_RG_LDO_##vreg##_ADDR,		\
		.enable_mask = BIT(MT6369_RG_LDO_##vreg##_EN_BIT),	\
		.vsel_reg = MT6369_RG_##vreg##_VOSEL_ADDR,		\
		.vsel_mask = MT6369_RG_##vreg##_VOSEL_MASK,		\
		.of_map_mode = mt6369_map_mode,				\
	},								\
	.lp_mode_reg = MT6369_RG_LDO_##vreg##_ADDR,			\
	.lp_mode_mask = BIT(MT6369_RG_LDO_##vreg##_LP_BIT),		\
}

#define MT6369_VMCH_EINT(match, id_suffix, vtable)			\
[MT6369_ID_VMCH_##id_suffix] = {					\
	.desc = {							\
		.name = match,						\
		.of_match = of_match_ptr(match),			\
		.ops = &mt6369_vmch_eint_ops,				\
		.type = REGULATOR_VOLTAGE,				\
		.id = MT6369_ID_VMCH_##id_suffix,			\
		.owner = THIS_MODULE,					\
		.n_voltages = ARRAY_SIZE(vtable),			\
		.volt_table = vtable,					\
		.enable_reg = MT6369_LDO_VMCH_EINT,			\
		.enable_mask = MT6369_RG_LDO_VMCH_EINT_EN_MASK,		\
		.vsel_reg = MT6369_RG_VMCH_VOSEL_ADDR,			\
		.vsel_mask = MT6369_RG_VMCH_VOSEL_MASK,			\
		.of_map_mode = mt6369_map_mode,				\
	},								\
	.lp_mode_reg = MT6369_RG_LDO_VMCH_ADDR,				\
	.lp_mode_mask = BIT(MT6369_RG_LDO_VMCH_LP_BIT),			\
}

static const unsigned int mt6369_ldo_volt_table1[] = {
	1800000, 1900000, 2000000, 2100000, 2200000, 2300000, 2400000, 2500000,
	2600000, 2700000, 2800000, 2900000, 3000000, 3100000, 3200000, 3300000,
};

static const unsigned int mt6369_ldo_volt_table2[] = {
	1200000, 1300000, 1500000, 1700000, 1800000, 2000000, 2500000, 2600000,
	2700000, 2800000, 2900000, 3000000, 3100000, 3300000, 3400000, 3500000,
};

static const unsigned int mt6369_ldo_volt_table3[] = {
	600000, 700000, 800000, 900000, 1000000, 1100000, 1200000, 1300000,
	1400000, 1500000, 1600000, 1700000, 1800000, 1900000, 2000000, 2100000,
};

static int mt6369_buck_enable(struct regulator_dev *rdev)
{
	return regmap_write(rdev->regmap, rdev->desc->enable_reg + EN_SET_OFFSET,
			    rdev->desc->enable_mask);
}

static int mt6369_buck_disable(struct regulator_dev *rdev)
{
	return regmap_write(rdev->regmap, rdev->desc->enable_reg + EN_CLR_OFFSET,
			    rdev->desc->enable_mask);
}

static inline unsigned int mt6369_map_mode(unsigned int mode)
{
	switch (mode) {
	case MT6369_REGULATOR_MODE_NORMAL:
		return REGULATOR_MODE_NORMAL;
	case MT6369_REGULATOR_MODE_FCCM:
		return REGULATOR_MODE_FAST;
	case MT6369_REGULATOR_MODE_LP:
		return REGULATOR_MODE_IDLE;
	case MT6369_REGULATOR_MODE_ULP:
		return REGULATOR_MODE_STANDBY;
	default:
		return REGULATOR_MODE_INVALID;
	}
}

static unsigned int mt6369_regulator_get_mode(struct regulator_dev *rdev)
{
	struct mt6369_regulator_info *info = rdev_get_drvdata(rdev);
	unsigned int val = 0;
	int ret;

	if (info->modeset_reg) {
		ret = regmap_read(rdev->regmap, info->modeset_reg, &val);
		if (ret) {
			dev_err(&rdev->dev, "Failed to get mt6369 mode: %d\n", ret);
			return ret;
		}

		if (val & info->modeset_mask)
			return REGULATOR_MODE_FAST;
	}

	ret = regmap_read(rdev->regmap, info->lp_mode_reg, &val);
	if (ret) {
		dev_err(&rdev->dev, "Failed to get lp mode: %d\n", ret);
		return ret;
	}

	if (val & info->lp_mode_mask)
		return REGULATOR_MODE_IDLE;

	return REGULATOR_MODE_NORMAL;
}

static int mt6369_buck_unlock(struct regmap *map, bool unlock)
{
	__le16 buf = cpu_to_le16(unlock ? MT6369_BUCK_TOP_UNLOCK_VALUE : 0);

	return regmap_bulk_write(map, MT6369_BUCK_TOP_KEY_PROT_LO, &buf, sizeof(buf));
}

static int mt6369_regulator_set_mode(struct regulator_dev *rdev,
				     unsigned int mode)
{
	struct mt6369_regulator_info *info = rdev_get_drvdata(rdev);
	struct regmap *regmap = rdev->regmap;
	int cur_mode, ret;

	if (!info->modeset_reg && mode == REGULATOR_MODE_FAST)
		return -EOPNOTSUPP;

	switch (mode) {
	case REGULATOR_MODE_FAST:
		ret = mt6369_buck_unlock(regmap, true);
		if (ret)
			break;

		ret = regmap_set_bits(regmap, info->modeset_reg, info->modeset_mask);
		mt6369_buck_unlock(regmap, false);
		break;
	case REGULATOR_MODE_NORMAL:
		cur_mode = mt6369_regulator_get_mode(rdev);
		if (cur_mode < 0) {
			ret = cur_mode;
			break;
		}

		if (cur_mode == REGULATOR_MODE_FAST) {
			ret = mt6369_buck_unlock(regmap, true);
			if (ret)
				break;

			ret = regmap_clear_bits(regmap, info->modeset_reg, info->modeset_mask);
			mt6369_buck_unlock(regmap, false);
		} else if (cur_mode == REGULATOR_MODE_IDLE) {
			ret = regmap_clear_bits(regmap, info->lp_mode_reg, info->lp_mode_mask);
			if (!ret)
				usleep_range(100, 200);
		} else {
			ret = 0;
		}
		break;
	case REGULATOR_MODE_IDLE:
		ret = regmap_set_bits(regmap, info->lp_mode_reg, info->lp_mode_mask);
		break;
	default:
		ret = -EINVAL;
	}

	if (ret) {
		dev_err(&rdev->dev, "Failed to set mode %u: %d\n", mode, ret);
		return ret;
	}

	return 0;
}

static int mt6369_vmch_eint_enable(struct regulator_dev *rdev)
{
	unsigned int val;
	int ret;

	val = (rdev->desc->id == MT6369_ID_VMCH_EINT_HIGH) ?
	      MT6369_RG_LDO_VMCH_EINT_POL_MASK : 0;

	ret = regmap_update_bits(rdev->regmap, MT6369_LDO_VMCH_EINT,
				 MT6369_RG_LDO_VMCH_EINT_POL_MASK, val);
	if (ret)
		return ret;

	ret = regmap_set_bits(rdev->regmap, MT6369_RG_LDO_VMCH_ADDR,
			      BIT(MT6369_RG_LDO_VMCH_EN_BIT));
	if (ret)
		return ret;

	return regmap_set_bits(rdev->regmap, rdev->desc->enable_reg,
			       rdev->desc->enable_mask);
}

static int mt6369_vmch_eint_disable(struct regulator_dev *rdev)
{
	int ret;

	ret = regmap_clear_bits(rdev->regmap, MT6369_RG_LDO_VMCH_ADDR,
				BIT(MT6369_RG_LDO_VMCH_EN_BIT));
	if (ret)
		return ret;

	/* Allow VMCH rail to discharge before releasing EINT control */
	usleep_range(1500, 2000);

	return regmap_clear_bits(rdev->regmap, rdev->desc->enable_reg,
				 rdev->desc->enable_mask);
}

static const struct regulator_ops mt6369_buck_ops = {
	.list_voltage = regulator_list_voltage_linear,
	.map_voltage = regulator_map_voltage_linear,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_time_sel = regulator_set_voltage_time_sel,
	.enable = mt6369_buck_enable,
	.disable = mt6369_buck_disable,
	.is_enabled = regulator_is_enabled_regmap,
	.set_mode = mt6369_regulator_set_mode,
	.get_mode = mt6369_regulator_get_mode,
};

static const struct regulator_ops mt6369_ldo_linear_ops = {
	.list_voltage = regulator_list_voltage_linear,
	.map_voltage = regulator_map_voltage_linear,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_time_sel = regulator_set_voltage_time_sel,
	.enable = regulator_enable_regmap,
	.disable = regulator_disable_regmap,
	.is_enabled = regulator_is_enabled_regmap,
	.set_mode = mt6369_regulator_set_mode,
	.get_mode = mt6369_regulator_get_mode,
};

static const struct regulator_ops mt6369_ldo_vtable_ops = {
	.list_voltage = regulator_list_voltage_table,
	.map_voltage = regulator_map_voltage_iterate,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_time_sel = regulator_set_voltage_time_sel,
	.enable = regulator_enable_regmap,
	.disable = regulator_disable_regmap,
	.is_enabled = regulator_is_enabled_regmap,
	.set_mode = mt6369_regulator_set_mode,
	.get_mode = mt6369_regulator_get_mode,
};

static const struct regulator_ops mt6369_vmch_eint_ops = {
	.list_voltage = regulator_list_voltage_table,
	.map_voltage = regulator_map_voltage_iterate,
	.set_voltage_sel = regulator_set_voltage_sel_regmap,
	.get_voltage_sel = regulator_get_voltage_sel_regmap,
	.set_voltage_time_sel = regulator_set_voltage_time_sel,
	.enable = mt6369_vmch_eint_enable,
	.disable = mt6369_vmch_eint_disable,
	.is_enabled = regulator_is_enabled_regmap,
	.set_mode = mt6369_regulator_set_mode,
	.get_mode = mt6369_regulator_get_mode,
};

/* Indexed by MT6369_ID_* */
static struct mt6369_regulator_info mt6369_regulators[] = {
	MT6369_BUCK("vbuck1", VBUCK1, 0, 1193750, 6250,
		    MT6369_RG_VBUCK1_FCCM_ADDR, MT6369_RG_VBUCK1_FCCM_BIT),
	MT6369_BUCK("vpa", VPA, 500000, 3600000, 50000,
		    MT6369_RG_VPA_MODESET_ADDR, MT6369_RG_VPA_MODESET_BIT),
	MT6369_LDO_LINEAR("vsram-core", VSRAM_CORE, 400000, 1193750, 6250),
	MT6369_LDO_LINEAR("vdigrf", VDIGRF, 400000, 1193750, 6250),
	MT6369_LDO_VT("vaux18", VAUX18, mt6369_ldo_volt_table1),
	MT6369_LDO_VT("vusb", VUSB, mt6369_ldo_volt_table2),
	MT6369_LDO_VT("vibr", VIBR, mt6369_ldo_volt_table2),
	MT6369_LDO_VT("vio28", VIO28, mt6369_ldo_volt_table2),
	MT6369_LDO_VT("vfp", VFP, mt6369_ldo_volt_table2),
	MT6369_LDO_VT("vtp", VTP, mt6369_ldo_volt_table2),
	MT6369_LDO_VT("vmch", VMCH, mt6369_ldo_volt_table2),
	MT6369_LDO_VT("vmc", VMC, mt6369_ldo_volt_table2),
	MT6369_LDO_VT("vcn33-1", VCN33_1, mt6369_ldo_volt_table2),
	MT6369_LDO_VT("vcn33-2", VCN33_2, mt6369_ldo_volt_table2),
	MT6369_LDO_VT("vaud28", VAUD28, mt6369_ldo_volt_table1),
	MT6369_LDO_VT("vant18", VANT18, mt6369_ldo_volt_table3),
	MT6369_LDO_VT("vefuse", VEFUSE, mt6369_ldo_volt_table2),
	MT6369_VMCH_EINT("vmch-eint-high", EINT_HIGH, mt6369_ldo_volt_table2),
	MT6369_VMCH_EINT("vmch-eint-low", EINT_LOW, mt6369_ldo_volt_table2),
};

static void mt6369_spmi_remove(void *data)
{
	struct spmi_device *sdev = data;

	spmi_device_remove(sdev);
}

static struct regmap *mt6369_get_regmap(struct device *dev)
{
	struct regmap_config cfg = {
		.reg_bits = 16,
		.val_bits = 8,
		.max_register = 0x2000,
		.fast_io = true,
	};
	struct spmi_device *sdev, *sparent;
	struct regmap *map;
	u32 base = 0;
	int ret;

	if (!dev->parent)
		return ERR_PTR(-ENODEV);

	device_property_read_u32(dev, "reg", &base);

	/* Reuse the parent MFD SPMI regmap when no non-zero reg offset is set */
	if (!base) {
		map = dev_get_regmap(dev->parent, NULL);
		if (map)
			return map;
	}

	sparent = to_spmi_device(dev->parent);
	if (!sparent)
		return ERR_PTR(-ENODEV);

	sdev = spmi_device_alloc(sparent->ctrl);
	if (!sdev)
		return ERR_PTR(-ENODEV);

	sdev->usid = sparent->usid;
	dev_set_name(&sdev->dev, "%d-%02x-regulator", sdev->ctrl->nr, sdev->usid);
	ret = device_add(&sdev->dev);
	if (ret) {
		put_device(&sdev->dev);
		return ERR_PTR(ret);
	}

	ret = devm_add_action_or_reset(dev, mt6369_spmi_remove, sdev);
	if (ret)
		return ERR_PTR(ret);

	cfg.reg_base = base;
	return devm_regmap_init_spmi_ext(sdev, &cfg);
}

static struct device_node *mt6369_find_stock_reg_node(struct device_node *reg_np,
						      const char *name)
{
	struct device_node *child;
	char norm[32];
	size_t i = 0;

	if (!reg_np || !name)
		return NULL;

	/* Map mainline kebab-case names (e.g. vsram-core, vcn33-1) to stock uppercase */
	for (; *name && i < sizeof(norm) - 1; name++) {
		if (*name == '-')
			norm[i++] = '_';
		else if (*name >= 'a' && *name <= 'z')
			norm[i++] = *name - 'a' + 'A';
		else
			norm[i++] = *name;
	}
	norm[i] = '\0';

	for_each_child_of_node(reg_np, child) {
		if (!strcasecmp(child->name, norm))
			return child;
	}

	return NULL;
}

/*
 * Conservative safe-rail allowlist (#45, Stage A):
 *
 * Enable only rails proven safe and non-dual-owned on KingKong 11 against live
 * SPMI regmap 0-05 and stock vendor_boot_a DTB, with zero CONNSYS/RF,
 * GPU/GPUEB, modem, or TEE coupling and zero HW writes on probe or
 * regulator_late_cleanup() (t + 30 s):
 *   - OFF at boot (exclusive single consumers):
 *       VIBR (0x1bc1=0x00, 1800 mV): /soc/regulator_vibrator (#36)
 *       VMCH (0x1c95=0x00, 3000 mV): /soc/mmc@11240000 vmmc (#35)
 *       VMC  (0x1ca4=0x00, 1800 mV): /soc/mmc@11240000 vqmmc (#35)
 *   - Always-on at boot (stock regulator-always-on, live VSEL within stock
 *     [min, max], defense-in-depth always_on=1 below):
 *       VBUCK1 (0x0240=0x02, 0x024d=0xaa -> 1062.5 mV, [0.3..1.19375 V])
 *       VAUX18 (0x1cc0=0x01, 0x1d89=0x00 -> 1800 mV,   [1.8..3.3 V])
 *       VUSB   (0x1c23=0x01, 0x1d95=0x0b -> 3000 mV,   [1.2..3.5 V])
 *       VIO28  (0x1bcf=0x01, 0x1d9d=0x09 -> 2800 mV,   [1.2..3.5 V])
 *       VAUD28 (0x1c31=0x01, 0x1db9=0x0a -> 2800 mV,   [1.8..3.3 V], audio)
 *
 * Explicitly kept unbound (93fd2c380 deferral & hard exclusions):
 *   - CONNSYS/RF: VCN33_1 (0x1c3f), VCN33_2 (0x1c4d), VDIGRF (0x1d21),
 *     VANT18 (0x1cb2, boot-on without stock always-on), VPA (0x0243, absent
 *     from stock KingKong 11 DT). Out-of-tree wmt_drv lacks a mt6369-consys
 *     driver, so Stage B/C CONNSYS handoff remains blocked there.
 *   - Dual-owned / TEE / OTP / unused / alias rails: VSRAM_CORE
 *     (mt6855_mfg_pwr + GPUEB DVFS), VFP (TEE fingerprint), VTP (unused on
 *     KK11), VEFUSE (OTP), VMCH_EINT_HIGH/LOW (alias VMCH).
 */
static bool mt6369_rail_is_safe(unsigned int id)
{
	switch (id) {
	case MT6369_ID_VBUCK1:
	case MT6369_ID_VAUX18:
	case MT6369_ID_VUSB:
	case MT6369_ID_VIBR:
	case MT6369_ID_VIO28:
	case MT6369_ID_VMCH:
	case MT6369_ID_VMC:
	case MT6369_ID_VAUD28:
		return true;
	case MT6369_ID_VCN33_1:
	case MT6369_ID_VCN33_2:
		return IS_ENABLED(CONFIG_MFD_MT6369_CONSYS_STAGE_B);
	default:
		return false;
	}
}

static int mt6369_regulator_probe(struct platform_device *pdev)
{
	struct device_node *stock_reg_np = NULL;
	struct regulator_config config = {};
	struct mt6369_regulator_info *info;
	struct device *dev = &pdev->dev;
	struct regulator_dev *rdev;
	unsigned int val;
	int i, registered = 0;

	config.regmap = mt6369_get_regmap(dev);
	if (IS_ERR(config.regmap))
		return dev_err_probe(dev, PTR_ERR(config.regmap),
				     "Cannot get regmap\n");
	config.dev = dev;

	if (!dev->of_node && dev->parent && dev->parent->of_node)
		stock_reg_np = of_get_child_by_name(dev->parent->of_node, "regulators");

	/* Wake the slave if left in sleep mode by the bootloader */
	regmap_read(config.regmap, MT6369_TOP_CFG_ELR5, &val);

	for (i = 0; i < ARRAY_SIZE(mt6369_regulators); i++) {
		struct device_node *child_np = NULL;

		if (!mt6369_rail_is_safe(i))
			continue;

		info = &mt6369_regulators[i];
		config.init_data = NULL;
		config.of_node = NULL;

		if (dev->of_node) {
			child_np = of_get_child_by_name(dev->of_node,
							info->desc.name);
			if (!child_np || !of_device_is_available(child_np)) {
				of_node_put(child_np);
				continue;
			}
		} else if (stock_reg_np) {
			child_np = mt6369_find_stock_reg_node(stock_reg_np,
							      info->desc.name);
			if (!child_np)
				continue;
			config.of_node = child_np;
			config.init_data =
				of_get_regulator_init_data(dev, child_np,
							   &info->desc);
		}

		/*
		 * Defense-in-depth on stock DTs: preserve any rail already
		 * enabled by the bootloader from regulator_late_cleanup().
		 */
		if (!dev->of_node && info->desc.enable_reg && info->desc.enable_mask) {
			unsigned int en_val = 0;

			if (!regmap_read(config.regmap, info->desc.enable_reg, &en_val) &&
			    (en_val & info->desc.enable_mask)) {
				struct regulator_init_data *idata =
					(struct regulator_init_data *)config.init_data;

				if (!idata) {
					idata = devm_kzalloc(dev, sizeof(*idata),
							     GFP_KERNEL);
					if (!idata) {
						of_node_put(child_np);
						of_node_put(stock_reg_np);
						return -ENOMEM;
					}
					config.init_data = idata;
				}
				idata->constraints.always_on = 1;
			}
		}

		config.driver_data = info;
		rdev = devm_regulator_register(dev, &info->desc, &config);
		of_node_put(child_np);
		if (IS_ERR(rdev)) {
			of_node_put(stock_reg_np);
			return dev_err_probe(dev, PTR_ERR(rdev),
					     "failed to register %s\n",
					     info->desc.name);
		}
		registered++;
	}

	of_node_put(stock_reg_np);
	dev_info(dev, "registered %d MT6369 rails (%s)\n", registered,
		 IS_ENABLED(CONFIG_MFD_MT6369_CONSYS_STAGE_B) ?
		 "Stage A + Stage B CONNSYS" : "Stage A safe subset");
	return 0;
}

static const struct of_device_id mt6369_regulator_match[] = {
	{ .compatible = "mediatek,mt6369-regulator" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6369_regulator_match);

static const struct platform_device_id mt6369_regulator_id[] = {
	{ "mt6369-regulator", 0 },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(platform, mt6369_regulator_id);

static struct platform_driver mt6369_regulator_driver = {
	.driver = {
		.name = "mt6369-regulator",
		.probe_type = PROBE_PREFER_ASYNCHRONOUS,
		.of_match_table = mt6369_regulator_match,
	},
	.probe = mt6369_regulator_probe,
	.id_table = mt6369_regulator_id,
};
module_platform_driver(mt6369_regulator_driver);

MODULE_DESCRIPTION("Regulator Driver for MediaTek MT6369 SPMI PMIC");
MODULE_LICENSE("GPL");
