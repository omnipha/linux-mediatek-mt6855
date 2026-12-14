// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6375 PMU battery and charger monitoring driver.
 *
 * Binds to the MT6375 PMU/charger I2C bank (0x34), samples VBAT, CHGVIN
 * (VBUS), IBAT, IBUS, VSYS, and junction temperature via the one-shot PMU
 * ADC, exposes /sys/class/power_supply/battery and /sys/class/power_supply/
 * mt6375-usb, and provides a charge_enable sysfs switch (CHG_TOP1 bit 0).
 *
 * Cell chemistry, voltage limits, design capacity, and OCV-to-capacity table
 * are parsed per-board from a standard DT simple-battery node referenced via
 * monitored-battery.
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/property.h>

#define MT6375_PMU_DEV_INFO		0x00
#define MT6375_PMU_VID_MASK		0xf0
#define MT6375_PMU_VID_VAL		0x70

#define MT6375_PMU_CHG_TOP1		0x20
#define MT6375_CHG_TOP1_EN		BIT(0)

#define MT6375_PMU_CHG_AICR		0x22
#define MT6375_CHG_IAICR_MASK		GENMASK(6, 0)
#define MT6375_CHG_IAICR_MIN_MA		100
#define MT6375_CHG_IAICR_STEP_MA	25
#define MT6375_CHG_IAICR_OFF		2

#define MT6375_PMU_CHG_VCHG		0x25
#define MT6375_CHG_CV_MASK		GENMASK(6, 0)
#define MT6375_CHG_CV_MIN_MV		3900
#define MT6375_CHG_CV_MAX_MV		4710
#define MT6375_CHG_CV_STEP_MV		10

#define MT6375_PMU_CHG_ICHG		0x26
#define MT6375_CHG_ICHG_MASK		GENMASK(5, 0)
#define MT6375_CHG_ICHG_MIN_MA		300
#define MT6375_CHG_ICHG_MAX_MA		3150
#define MT6375_CHG_ICHG_STEP_MA		50
#define MT6375_CHG_ICHG_OFF		6

#define MT6375_PMU_CHG_STAT0		0x34
#define MT6375_CHG_IC_STAT_MASK		GENMASK(3, 0)

enum mt6375_ic_stat {
	MT6375_IC_STAT_SLEEP = 0,
	MT6375_IC_STAT_VBUS_RDY = 1,
	MT6375_IC_STAT_TRICKLE = 2,
	MT6375_IC_STAT_PRE = 3,
	MT6375_IC_STAT_FAST = 4,
	MT6375_IC_STAT_IEOC = 5,
	MT6375_IC_STAT_BG_CHG = 6,
	MT6375_IC_STAT_CHG_DONE = 7,
	MT6375_IC_STAT_CHG_FAULT = 8,
	MT6375_IC_STAT_OTG = 15,
};

#define MT6375_PMU_ADC_CFG3		0xa6
#define MT6375_PMU_ADC_CH1RPTH		0xaa

#define MT6375_ADC_CH_CHGVIN		1
#define MT6375_ADC_CH_VSYS		3
#define MT6375_ADC_CH_VBAT		4
#define MT6375_ADC_CH_IBUS		5
#define MT6375_ADC_CH_IBAT		6
#define MT6375_ADC_CH_TEMPJC		8

struct mt6375_battery {
	struct i2c_client *client;
	struct device *dev;
	struct power_supply *bat_psy;
	struct power_supply *usb_psy;
	struct power_supply_battery_info *bat_info;
	struct mutex lock;
	unsigned long last_update;
	int vbat_mv;
	int vsys_mv;
	int vbus_mv;
	int ibat_ma;
	int ibus_ma;
	int temp_c;
	int full_mv;
	int ic_stat;
	int ichg_ma;
	int cv_mv;
	int aicr_ma;
	bool hv_cell_4450;
};

struct mt6375_ocv_pt {
	int mv;
	int pct;
};

static const struct mt6375_ocv_pt mt6375_fallback_ocv[] = {
	{ 3450, 0 },  { 3500, 3 },  { 3550, 6 },  { 3600, 10 },
	{ 3650, 15 }, { 3700, 21 }, { 3750, 28 }, { 3800, 36 },
	{ 3850, 45 }, { 3900, 54 }, { 3950, 63 }, { 4000, 71 },
	{ 4050, 78 }, { 4100, 84 }, { 4150, 90 }, { 4200, 95 },
	{ 4250, 98 }, { 4300, 100 },
};

/* Stock KingKong 11 4.45 V / 9998 mAh Li-Po 25 C OCV curve (battery_cv=4450 mV) */
static const struct mt6375_ocv_pt mt6375_hv4450_ocv[] = {
	{ 3367, 0 },  { 3558, 2 },  { 3669, 5 },  { 3689, 10 },
	{ 3718, 15 }, { 3743, 20 }, { 3767, 25 }, { 3787, 30 },
	{ 3806, 35 }, { 3827, 40 }, { 3852, 45 }, { 3882, 50 },
	{ 3922, 55 }, { 3979, 60 }, { 4033, 65 }, { 4086, 70 },
	{ 4152, 75 }, { 4210, 80 }, { 4268, 85 }, { 4314, 90 },
	{ 4376, 95 }, { 4406, 98 }, { 4432, 100 },
};

static struct software_node_ref_args mt6375_tcpc_role_refs[] = {
	SOFTWARE_NODE_REFERENCE(NULL),
};

static const struct property_entry mt6375_tcpc_conn_props[] = {
	PROPERTY_ENTRY_STRING("compatible", "usb-c-connector"),
	PROPERTY_ENTRY_STRING("power-role", "dual"),
	PROPERTY_ENTRY_STRING("data-role", "dual"),
	PROPERTY_ENTRY_STRING("try-power-role", "sink"),
	PROPERTY_ENTRY_STRING("typec-power-opmode", "default"),
	PROPERTY_ENTRY_BOOL("pd-disable"),
	PROPERTY_ENTRY_REF_ARRAY("usb-role-switch", mt6375_tcpc_role_refs),
	{ }
};

static const struct property_entry mt6375_tcpc_conn_props_norole[] = {
	PROPERTY_ENTRY_STRING("compatible", "usb-c-connector"),
	PROPERTY_ENTRY_STRING("power-role", "dual"),
	PROPERTY_ENTRY_STRING("data-role", "dual"),
	PROPERTY_ENTRY_STRING("try-power-role", "sink"),
	PROPERTY_ENTRY_STRING("typec-power-opmode", "default"),
	PROPERTY_ENTRY_BOOL("pd-disable"),
	{ }
};

static const struct software_node mt6375_tcpc_parent_swnode = {
	.name = "mt6375-tcpc",
};

static struct software_node mt6375_tcpc_conn_swnode = {
	.name = "connector",
	.parent = &mt6375_tcpc_parent_swnode,
	.properties = mt6375_tcpc_conn_props_norole,
};

static const struct software_node *mt6375_tcpc_swnodes[] = {
	&mt6375_tcpc_parent_swnode,
	&mt6375_tcpc_conn_swnode,
	NULL
};

static int mt6375_read(struct mt6375_battery *b, u8 reg, void *buf, size_t len)
{
	struct i2c_msg msgs[2] = {
		{
			.addr = b->client->addr,
			.flags = 0,
			.len = 1,
			.buf = &reg,
		},
		{
			.addr = b->client->addr,
			.flags = I2C_M_RD,
			.len = len,
			.buf = buf,
		},
	};
	int ret;

	ret = i2c_transfer(b->client->adapter, msgs, ARRAY_SIZE(msgs));
	if (ret < 0)
		return ret;
	return ret == ARRAY_SIZE(msgs) ? 0 : -EIO;
}

static int mt6375_read8(struct mt6375_battery *b, u8 reg, u8 *val)
{
	return mt6375_read(b, reg, val, 1);
}

static int mt6375_write8(struct mt6375_battery *b, u8 reg, u8 val)
{
	u8 buf[2] = { reg, val };
	struct i2c_msg msg = {
		.addr = b->client->addr,
		.flags = 0,
		.len = sizeof(buf),
		.buf = buf,
	};
	int ret;

	ret = i2c_transfer(b->client->adapter, &msg, 1);
	if (ret < 0)
		return ret;
	return ret == 1 ? 0 : -EIO;
}

static int mt6375_adc_raw(struct mt6375_battery *b, int chan, u16 *raw)
{
	u8 v = 0, d[2];
	u8 res_reg = MT6375_PMU_ADC_CH1RPTH + (chan - 1) * 2;
	int i, ret;

	ret = mt6375_write8(b, MT6375_PMU_ADC_CFG3, (chan << 4) & 0xf0);
	if (ret)
		return ret;

	for (i = 0; i < 50; i++) {
		ret = mt6375_read8(b, MT6375_PMU_ADC_CFG3, &v);
		if (ret)
			return ret;
		if (!(v & 0xf0))
			break;
		usleep_range(1000, 1500);
	}

	ret = mt6375_read(b, res_reg, d, sizeof(d));
	if (ret)
		return ret;

	*raw = ((u16)d[0] << 8) | d[1];
	return 0;
}

static int mt6375_adc_scaled(struct mt6375_battery *b, int chan, int scale_u)
{
	u16 raw = 0;
	int ret;

	ret = mt6375_adc_raw(b, chan, &raw);
	if (ret)
		return ret;

	return (int)((u64)raw * scale_u / 1000);
}

static int mt6375_table_ocv_to_cap(const struct mt6375_ocv_pt *tbl, int n, int mv)
{
	int i;

	if (mv <= tbl[0].mv)
		return 0;
	if (mv >= tbl[n - 1].mv)
		return 100;

	for (i = 0; i < n - 1; i++) {
		if (mv >= tbl[i].mv && mv < tbl[i + 1].mv) {
			int dv = tbl[i + 1].mv - tbl[i].mv;
			int dp = tbl[i + 1].pct - tbl[i].pct;

			return tbl[i].pct + (mv - tbl[i].mv) * dp / dv;
		}
	}

	return 0;
}

static int mt6375_calc_capacity(struct mt6375_battery *b)
{
	if (b->bat_info) {
		int cap = power_supply_batinfo_ocv2cap(b->bat_info,
						       b->vbat_mv * 1000,
						       b->temp_c);
		if (cap >= 0)
			return clamp(cap, 0, 100);
	}

	if (b->hv_cell_4450)
		return mt6375_table_ocv_to_cap(mt6375_hv4450_ocv,
					       ARRAY_SIZE(mt6375_hv4450_ocv),
					       b->vbat_mv);

	return mt6375_table_ocv_to_cap(mt6375_fallback_ocv,
				       ARRAY_SIZE(mt6375_fallback_ocv),
				       b->vbat_mv);
}

static int mt6375_charge_enabled(struct mt6375_battery *b)
{
	u8 v = 0;
	int ret;

	ret = mt6375_read8(b, MT6375_PMU_CHG_TOP1, &v);
	if (ret)
		return ret;

	return !!(v & MT6375_CHG_TOP1_EN);
}

static void mt6375_sample(struct mt6375_battery *b)
{
	u16 raw = 0;
	int v;

	mutex_lock(&b->lock);

	if (b->last_update && time_before(jiffies, b->last_update + HZ))
		goto out;

	b->last_update = jiffies;

	v = mt6375_adc_scaled(b, MT6375_ADC_CH_VBAT, 1250);
	if (v >= 0)
		b->vbat_mv = v;

	v = mt6375_adc_scaled(b, MT6375_ADC_CH_VSYS, 1250);
	if (v >= 0)
		b->vsys_mv = v;

	v = mt6375_adc_scaled(b, MT6375_ADC_CH_CHGVIN, 6250);
	if (v >= 0)
		b->vbus_mv = v;

	v = mt6375_adc_scaled(b, MT6375_ADC_CH_IBAT, 2500);
	if (v >= 0)
		b->ibat_ma = v;

	v = mt6375_adc_scaled(b, MT6375_ADC_CH_IBUS, 2500);
	if (v >= 0)
		b->ibus_ma = v;

	if (!mt6375_adc_raw(b, MT6375_ADC_CH_TEMPJC, &raw))
		b->temp_c = (int)raw - 56;

	{
		u8 reg = 0;

		if (!mt6375_read8(b, MT6375_PMU_CHG_STAT0, &reg))
			b->ic_stat = reg & MT6375_CHG_IC_STAT_MASK;

		if (!mt6375_read8(b, MT6375_PMU_CHG_ICHG, &reg)) {
			unsigned int sel = reg & MT6375_CHG_ICHG_MASK;

			if (sel <= MT6375_CHG_ICHG_OFF)
				b->ichg_ma = MT6375_CHG_ICHG_MIN_MA;
			else
				b->ichg_ma = min(MT6375_CHG_ICHG_MIN_MA +
						 (int)(sel - MT6375_CHG_ICHG_OFF) *
						 MT6375_CHG_ICHG_STEP_MA,
						 MT6375_CHG_ICHG_MAX_MA);
		}

		if (!mt6375_read8(b, MT6375_PMU_CHG_VCHG, &reg)) {
			unsigned int sel = reg & MT6375_CHG_CV_MASK;

			b->cv_mv = min(MT6375_CHG_CV_MIN_MV +
				       (int)sel * MT6375_CHG_CV_STEP_MV,
				       MT6375_CHG_CV_MAX_MV);
		}

		if (!mt6375_read8(b, MT6375_PMU_CHG_AICR, &reg)) {
			unsigned int sel = reg & MT6375_CHG_IAICR_MASK;

			if (sel <= MT6375_CHG_IAICR_OFF)
				b->aicr_ma = MT6375_CHG_IAICR_MIN_MA;
			else
				b->aicr_ma = MT6375_CHG_IAICR_MIN_MA +
					     (int)(sel - MT6375_CHG_IAICR_OFF) *
					     MT6375_CHG_IAICR_STEP_MA;
		}
	}

out:
	mutex_unlock(&b->lock);
}

static int mt6375_bat_get_property(struct power_supply *psy,
				   enum power_supply_property psp,
				   union power_supply_propval *val)
{
	struct mt6375_battery *b = power_supply_get_drvdata(psy);
	int chg_en, online;

	mt6375_sample(b);
	online = b->vbus_mv > 4000;
	chg_en = mt6375_charge_enabled(b);

	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		if (!online)
			val->intval = POWER_SUPPLY_STATUS_DISCHARGING;
		else if (chg_en > 0 && b->ibat_ma > 20)
			val->intval = POWER_SUPPLY_STATUS_CHARGING;
		else if (b->vbat_mv >= b->full_mv)
			val->intval = POWER_SUPPLY_STATUS_FULL;
		else
			val->intval = POWER_SUPPLY_STATUS_NOT_CHARGING;
		break;
	case POWER_SUPPLY_PROP_CHARGE_TYPE:
		if (!online || chg_en <= 0) {
			val->intval = POWER_SUPPLY_CHARGE_TYPE_NONE;
		} else {
			switch (b->ic_stat) {
			case MT6375_IC_STAT_TRICKLE:
			case MT6375_IC_STAT_PRE:
				val->intval = POWER_SUPPLY_CHARGE_TYPE_TRICKLE;
				break;
			case MT6375_IC_STAT_FAST:
			case MT6375_IC_STAT_IEOC:
			case MT6375_IC_STAT_BG_CHG:
				val->intval = POWER_SUPPLY_CHARGE_TYPE_FAST;
				break;
			case MT6375_IC_STAT_SLEEP:
			case MT6375_IC_STAT_VBUS_RDY:
			case MT6375_IC_STAT_CHG_DONE:
			case MT6375_IC_STAT_CHG_FAULT:
			case MT6375_IC_STAT_OTG:
				val->intval = POWER_SUPPLY_CHARGE_TYPE_NONE;
				break;
			default:
				val->intval = POWER_SUPPLY_CHARGE_TYPE_UNKNOWN;
				break;
			}
		}
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT:
		val->intval = b->ichg_ma * 1000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX:
		if (b->bat_info && b->bat_info->constant_charge_current_max_ua > 0)
			val->intval = b->bat_info->constant_charge_current_max_ua;
		else
			val->intval = MT6375_CHG_ICHG_MAX_MA * 1000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		val->intval = b->cv_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX:
		if (b->bat_info && b->bat_info->constant_charge_voltage_max_uv > 0)
			val->intval = b->bat_info->constant_charge_voltage_max_uv;
		else if (b->hv_cell_4450)
			val->intval = 4450000;
		else
			val->intval = 4350000;
		break;
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = 1;
		break;
	case POWER_SUPPLY_PROP_ONLINE:
		val->intval = online;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = b->vbat_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_MAX_DESIGN:
		if (b->bat_info && b->bat_info->voltage_max_design_uv > 0)
			val->intval = b->bat_info->voltage_max_design_uv;
		else if (b->hv_cell_4450)
			val->intval = 4450000;
		else
			val->intval = 4350000;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_MIN_DESIGN:
		if (b->bat_info && b->bat_info->voltage_min_design_uv > 0)
			val->intval = b->bat_info->voltage_min_design_uv;
		else if (b->hv_cell_4450)
			val->intval = 3367000;
		else
			val->intval = 3400000;
		break;
	case POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN:
		if (b->bat_info && b->bat_info->charge_full_design_uah > 0)
			val->intval = b->bat_info->charge_full_design_uah;
		else if (b->hv_cell_4450)
			val->intval = 9998000;
		else
			return -ENODATA;
		break;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		val->intval = b->ibat_ma * 1000;
		break;
	case POWER_SUPPLY_PROP_TEMP:
		val->intval = b->temp_c * 10;
		break;
	case POWER_SUPPLY_PROP_CAPACITY:
		val->intval = mt6375_calc_capacity(b);
		break;
	case POWER_SUPPLY_PROP_HEALTH:
		val->intval = POWER_SUPPLY_HEALTH_GOOD;
		break;
	case POWER_SUPPLY_PROP_TECHNOLOGY:
		if (b->bat_info &&
		    b->bat_info->technology != POWER_SUPPLY_TECHNOLOGY_UNKNOWN)
			val->intval = b->bat_info->technology;
		else
			val->intval = POWER_SUPPLY_TECHNOLOGY_LION;
		break;
	default:
		return -EINVAL;
	}

	return 0;
}

static enum power_supply_property mt6375_bat_props[] = {
	POWER_SUPPLY_PROP_STATUS,
	POWER_SUPPLY_PROP_CHARGE_TYPE,
	POWER_SUPPLY_PROP_PRESENT,
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_VOLTAGE_MAX_DESIGN,
	POWER_SUPPLY_PROP_VOLTAGE_MIN_DESIGN,
	POWER_SUPPLY_PROP_CHARGE_FULL_DESIGN,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE,
	POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX,
	POWER_SUPPLY_PROP_TEMP,
	POWER_SUPPLY_PROP_CAPACITY,
	POWER_SUPPLY_PROP_HEALTH,
	POWER_SUPPLY_PROP_TECHNOLOGY,
};

static const struct power_supply_desc mt6375_bat_desc = {
	.name = "battery",
	.type = POWER_SUPPLY_TYPE_BATTERY,
	.properties = mt6375_bat_props,
	.num_properties = ARRAY_SIZE(mt6375_bat_props),
	.get_property = mt6375_bat_get_property,
};

static int mt6375_usb_get_property(struct power_supply *psy,
				   enum power_supply_property psp,
				   union power_supply_propval *val)
{
	struct mt6375_battery *b = power_supply_get_drvdata(psy);

	mt6375_sample(b);

	switch (psp) {
	case POWER_SUPPLY_PROP_ONLINE:
		val->intval = b->vbus_mv > 4000;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = b->vbus_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		val->intval = b->ibus_ma * 1000;
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		val->intval = b->aicr_ma * 1000;
		break;
	default:
		return -EINVAL;
	}

	return 0;
}

static enum power_supply_property mt6375_usb_props[] = {
	POWER_SUPPLY_PROP_ONLINE,
	POWER_SUPPLY_PROP_VOLTAGE_NOW,
	POWER_SUPPLY_PROP_CURRENT_NOW,
	POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT,
};

static const struct power_supply_desc mt6375_usb_desc = {
	.name = "mt6375-usb",
	.type = POWER_SUPPLY_TYPE_USB,
	.properties = mt6375_usb_props,
	.num_properties = ARRAY_SIZE(mt6375_usb_props),
	.get_property = mt6375_usb_get_property,
};

static ssize_t charge_enable_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct mt6375_battery *b = dev_get_drvdata(dev);
	int en = mt6375_charge_enabled(b);

	if (en < 0)
		return en;
	return sysfs_emit(buf, "%d\n", en);
}

static ssize_t charge_enable_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct mt6375_battery *b = dev_get_drvdata(dev);
	u8 v = 0;
	int en, ret;

	if (kstrtoint(buf, 0, &en))
		return -EINVAL;

	mutex_lock(&b->lock);
	ret = mt6375_read8(b, MT6375_PMU_CHG_TOP1, &v);
	if (!ret) {
		v = en ? (v | MT6375_CHG_TOP1_EN) : (v & ~MT6375_CHG_TOP1_EN);
		ret = mt6375_write8(b, MT6375_PMU_CHG_TOP1, v);
		if (!ret)
			b->last_update = 0;
	}
	mutex_unlock(&b->lock);
	if (ret)
		return ret;

	power_supply_changed(b->bat_psy);
	power_supply_changed(b->usb_psy);
	return count;
}
static DEVICE_ATTR_RW(charge_enable);

static struct attribute *mt6375_attrs[] = {
	&dev_attr_charge_enable.attr,
	NULL,
};
ATTRIBUTE_GROUPS(mt6375);

static void mt6375_put_bat_info(void *data)
{
	struct mt6375_battery *b = data;

	if (b->bat_info)
		power_supply_put_battery_info(b->bat_psy, b->bat_info);
}

static void mt6375_unregister_tcpc_client(void *data)
{
	i2c_unregister_device(data);
}

static void mt6375_unregister_tcpc_swnodes(void *data)
{
	struct device_node *usb_np = data;

	software_node_unregister_node_group(mt6375_tcpc_swnodes);
	mt6375_tcpc_role_refs[0] = SOFTWARE_NODE_REFERENCE(NULL);
	mt6375_tcpc_conn_swnode.properties = mt6375_tcpc_conn_props_norole;
	of_node_put(usb_np);
}

static void mt6375_maybe_spawn_stock_tcpc(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct device_node *tcpc_np __free(device_node) =
		of_get_child_by_name(dev->of_node, "tcpc");
	struct device_node *usb_np;
	struct i2c_board_info info = {
		I2C_BOARD_INFO("mt6375-tcpc", 0x4e),
	};
	struct i2c_client *tcpc_client;
	int ret;

	if (!tcpc_np)
		return;

	/*
	 * Stock vendor_boot DT wires /soc/usb0@11210000's graph endpoint to
	 * the unbound /soc/extcon_usb node instead of the TCPC connector.
	 * Attach a direct fwnode usb-role-switch reference to the synthetic
	 * connector software node so tcpm's fwnode_usb_role_switch_get()
	 * resolves 11210000.usb0-role-switch directly.
	 */
	usb_np = of_find_compatible_node(NULL, NULL, "mediatek,mt6855-usb20");
	if (usb_np && of_property_read_bool(usb_np, "usb-role-switch")) {
		mt6375_tcpc_role_refs[0] =
			SOFTWARE_NODE_REFERENCE(of_fwnode_handle(usb_np));
		mt6375_tcpc_conn_swnode.properties = mt6375_tcpc_conn_props;
	} else {
		of_node_put(usb_np);
		usb_np = NULL;
		mt6375_tcpc_role_refs[0] = SOFTWARE_NODE_REFERENCE(NULL);
		mt6375_tcpc_conn_swnode.properties = mt6375_tcpc_conn_props_norole;
	}

	ret = software_node_register_node_group(mt6375_tcpc_swnodes);
	if (ret) {
		dev_warn(dev, "failed to register mt6375-tcpc swnodes: %d\n", ret);
		mt6375_tcpc_role_refs[0] = SOFTWARE_NODE_REFERENCE(NULL);
		mt6375_tcpc_conn_swnode.properties = mt6375_tcpc_conn_props_norole;
		of_node_put(usb_np);
		return;
	}

	ret = devm_add_action_or_reset(dev, mt6375_unregister_tcpc_swnodes, usb_np);
	if (ret)
		return;

	if (usb_np)
		dev_info(dev, "linked mt6375-tcpc connector to %pOF (usb-role-switch)\n",
			 usb_np);

	info.swnode = &mt6375_tcpc_parent_swnode;
	info.irq = client->irq;

	tcpc_client = i2c_new_client_device(client->adapter, &info);
	if (IS_ERR(tcpc_client)) {
		dev_warn(dev, "failed to instantiate stock mt6375-tcpc@4e: %ld\n",
			 PTR_ERR(tcpc_client));
		return;
	}

	devm_add_action_or_reset(dev, mt6375_unregister_tcpc_client, tcpc_client);
}

static int mt6375_battery_probe(struct i2c_client *client)
{
	struct device *dev = &client->dev;
	struct power_supply_config bat_cfg = {};
	struct power_supply_config usb_cfg = {};
	struct mt6375_battery *b;
	u8 dev_info = 0;
	int ret;

	b = devm_kzalloc(dev, sizeof(*b), GFP_KERNEL);
	if (!b)
		return -ENOMEM;

	b->client = client;
	b->dev = dev;
	b->full_mv = 4250;
	b->ic_stat = -1;
	mutex_init(&b->lock);
	i2c_set_clientdata(client, b);

	ret = mt6375_read8(b, MT6375_PMU_DEV_INFO, &dev_info);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read MT6375 DEV_INFO\n");

	if ((dev_info & MT6375_PMU_VID_MASK) != MT6375_PMU_VID_VAL)
		return dev_err_probe(dev, -ENODEV,
				     "unexpected MT6375 DEV_INFO 0x%02x\n",
				     dev_info);

	bat_cfg.drv_data = b;
	bat_cfg.fwnode = dev_fwnode(dev);
	b->bat_psy = devm_power_supply_register(dev, &mt6375_bat_desc, &bat_cfg);
	if (IS_ERR(b->bat_psy))
		return dev_err_probe(dev, PTR_ERR(b->bat_psy),
				     "failed to register battery power_supply\n");

	ret = power_supply_get_battery_info(b->bat_psy, &b->bat_info);
	if (!ret) {
		ret = devm_add_action_or_reset(dev, mt6375_put_bat_info, b);
		if (ret)
			return ret;
		if (b->bat_info->voltage_max_design_uv > 3500000)
			b->full_mv = (b->bat_info->voltage_max_design_uv / 1000) - 75;
	} else {
		struct device_node *chg_np __free(device_node) =
			of_find_node_by_path("/charger");
		u32 cv_uv = 0;

		b->bat_info = NULL;
		if (chg_np &&
		    !of_property_read_u32(chg_np, "battery_cv", &cv_uv) &&
		    cv_uv >= 4450000) {
			b->hv_cell_4450 = true;
			b->full_mv = 4375;
		}
	}

	usb_cfg.drv_data = b;
	b->usb_psy = devm_power_supply_register(dev, &mt6375_usb_desc, &usb_cfg);
	if (IS_ERR(b->usb_psy))
		return dev_err_probe(dev, PTR_ERR(b->usb_psy),
				     "failed to register USB power_supply\n");

	mt6375_sample(b);
	dev_info(dev,
		 "MT6375 PMU (DEV_INFO=0x%02x): VBAT=%d mV (%d%%) IBAT=%d mA VBUS=%d mV TEMP=%d C chg_en=%d\n",
		 dev_info, b->vbat_mv, mt6375_calc_capacity(b),
		 b->ibat_ma, b->vbus_mv, b->temp_c, mt6375_charge_enabled(b));

	if (of_device_is_compatible(dev->of_node, "mediatek,mt6375"))
		mt6375_maybe_spawn_stock_tcpc(client);

	return 0;
}

static const struct of_device_id mt6375_battery_of_match[] = {
	{ .compatible = "mediatek,mt6375-battery" },
	{ .compatible = "mediatek,mt6375" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(of, mt6375_battery_of_match);

static const struct i2c_device_id mt6375_battery_id[] = {
	{ "mt6375-battery" },
	{ /* sentinel */ }
};
MODULE_DEVICE_TABLE(i2c, mt6375_battery_id);

static struct i2c_driver mt6375_battery_driver = {
	.driver = {
		.name = "mt6375-battery",
		.of_match_table = mt6375_battery_of_match,
		.dev_groups = mt6375_groups,
	},
	.probe = mt6375_battery_probe,
	.id_table = mt6375_battery_id,
};
module_i2c_driver(mt6375_battery_driver);

MODULE_DESCRIPTION("MediaTek MT6375 PMU battery and charger monitor");
MODULE_LICENSE("GPL");
