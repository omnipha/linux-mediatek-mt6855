// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2026 Omnipha
 *
 * MediaTek MT6375 PMU battery and charger monitoring driver.
 *
 * Binds to the MT6375 PMU/charger I2C bank (0x34), samples VBAT, CHGVIN
 * (VBUS), IBAT, IBUS, VSYS, and junction temperature (TEMPJC) via the
 * one-shot PMU ADC plus battery-pack NTC temperature (BATON/VREF) via the
 * MT6375 HK2 AUXADC I2C bank (0x64), applies JEITA-guarded CHG_VCHG
 * regulation and termination enable (TE), syncs CHG_AICR (0x22) to the
 * USB-C source current limit advertised by tcpm-source-psy, stabilizes
 * OCV-derived capacity across unplug/load transitions, exposes
 * /sys/class/power_supply/battery and /sys/class/power_supply/mt6375-usb,
 * and provides a charge_enable sysfs switch (CHG_TOP1 bit 0).
 *
 * Cell chemistry, voltage limits, design capacity, and OCV-to-capacity table
 * are parsed per-board from a standard DT simple-battery node referenced via
 * monitored-battery (with stock /charger/battery_cv fallback).
 */

#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/jiffies.h>
#include <linux/math64.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/notifier.h>
#include <linux/of.h>
#include <linux/power_supply.h>
#include <linux/property.h>
#include <linux/string.h>
#include <linux/workqueue.h>

#define MT6375_PMU_DEV_INFO		0x00
#define MT6375_PMU_VID_MASK		0xf0
#define MT6375_PMU_VID_VAL		0x70

#define MT6375_PMU_CHG_TOP1		0x20
#define MT6375_CHG_TOP1_EN		BIT(0)
#define MT6375_CHG_TOP1_OTG_EN		BIT(2)

#define MT6375_PMU_CHG_AICR		0x22
#define MT6375_CHG_IAICR_MASK		GENMASK(6, 0)
#define MT6375_CHG_IAICR_MIN_MA		100
#define MT6375_CHG_IAICR_MAX_MA		3225
#define MT6375_CHG_IAICR_STEP_MA	25
#define MT6375_CHG_IAICR_OFF		2
#define MT6375_CHG_AICR_DEFAULT_MA	500	/* conservative USB SDP / boot default */
#define MT6375_CHG_AICR_HEADROOM_MA	200	/* host-port OCP margin above 500 mA */
#define MT6375_CHG_AICR_MAX_SAFE_MA	3000	/* upper ceiling for 3.0 A / DCP */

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

#define MT6375_PMU_CHG_EOC1		0x28
#define MT6375_CHG_EOC_RST		BIT(0)
#define MT6375_CHG_TE_EN		BIT(1)

#define MT6375_PMU_CHG_STAT0		0x34
#define MT6375_CHG_IC_STAT_MASK		GENMASK(3, 0)

/* MT6375 HK2 AUXADC I2C bank (same I2C bus as PMU 0x34) for pack NTC */
#define MT6375_HK2_I2C_ADDR		0x64
#define MT6375_HK2_AUXADC_BATON		0x08
#define MT6375_HK2_AUXADC_VREF		0x0a
#define MT6375_HK2_AUXADC_RQST0		0x38
#define MT6375_HK2_RQST_BATON		BIT(3)
#define MT6375_HK2_RQST_VREF		BIT(4)
#define MT6375_HK2_AUXADC_RDY		BIT(15)
#define MT6375_HK2_AUXADC_VAL_MASK	GENMASK(11, 0)
#define MT6375_HK2_AUXADC_FS_MV		2760
#define MT6375_HK2_VREF_MIN_RAW		1000
#define MT6375_NTC_PULLUP_OHM		24000

/* JEITA thresholds (0.1 degC) matching KingKong 11 stock /charger FDT */
#define MT6375_JEITA_COLD_DC		0	/*  0.0 C (temp_t0_thres) */
#define MT6375_JEITA_COOL_DC		100	/* 10.0 C (temp_t2_thres) */
#define MT6375_JEITA_WARM_DC		450	/* 45.0 C (temp_t3_thres) */
#define MT6375_JEITA_HOT_DC		500	/* 50.0 C (temp_t4_thres) */
#define MT6375_JEITA_HYST_DC		20	/*  2.0 C recovery hysteresis */
#define MT6375_JEITA_DIE_MAX_C		85	/* PMIC die thermal ceiling */

#define MT6375_JEITA_CV_COLD_MV		4040	/* 0x0e (jeita_temp_below_t0_cv) */
#define MT6375_JEITA_CV_COOL_WARM_MV	4240	/* 0x22 (jeita_temp_t1_to_t2/t3_to_t4_cv) */
#define MT6375_JEITA_CV_FALLBACK_MV	4350	/* 0x2d (safe bootloader default) */

#define MT6375_MONITOR_PERIOD_MS	30000
#define MT6375_EOC_CURRENT_MAX_MA	200	/* taper guard for CHG_DONE -> Full */
#define MT6375_CAP_UNPLUG_HOLD_MS	60000	/* hold SoC across unplug/chg-off sag */
#define MT6375_CAP_CHG_STEP_MS		30000	/* max +1%/30 s while charging */
#define MT6375_CAP_DISCHG_STEP_MS	60000	/* max -1%/60 s while discharging */
#define MT6375_CAP_CRIT_VBAT_MV		3450	/* bypass hold/slew below critical VBAT */

enum mt6375_jeita_zone {
	MT6375_JEITA_FALLBACK = 0,
	MT6375_JEITA_COLD,
	MT6375_JEITA_COOL,
	MT6375_JEITA_NORMAL,
	MT6375_JEITA_WARM,
};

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
	struct delayed_work monitor_work;
	struct work_struct aicr_work;
	struct notifier_block psy_nb;
	struct mutex lock;
	char tcpm_psy_name[32];
	unsigned long last_update;
	unsigned long cap_last_jiffies;
	unsigned long cap_hold_until;
	int vbat_mv;
	int vsys_mv;
	int vbus_mv;
	int ibat_ma;
	int ibus_ma;
	int temp_die_c;
	int temp_pack_dc;
	int temp_dc;
	int baton_mv;
	int vref_mv;
	int ntc_ohm;
	int ic_stat;
	int ichg_ma;
	int cv_mv;
	int cv_max_mv;
	int aicr_ma;
	int src_limit_ma;
	int src_aicr_ma;
	int user_aicr_ma;
	int chg_en;
	int prev_chg_en;
	int cap_pct;
	enum mt6375_jeita_zone jeita_zone;
	bool pack_ntc_valid;
	bool hv_cell_4450;
	bool cv_ready;
	bool aicr_ready;
	bool tcpm_online;
	bool otg_active;
	bool cap_valid;
	bool was_online;
};

struct mt6375_ocv_pt {
	int mv;
	int pct;
};

struct mt6375_ntc_pt {
	int temp_dc;
	int ohm;
};

/* Standard 10 kOhm @ 25 C (B ~ 3435 K) battery-pack NTC table (-40..+60 C) */
static const struct mt6375_ntc_pt mt6375_ntc_10k_table[] = {
	{ -400, 195652 }, { -350, 148171 }, { -300, 113347 }, { -250, 87559 },
	{ -200,  68237 }, { -150,  53650 }, { -100,  42506 }, {  -50, 33892 },
	{    0,  27219 }, {   50,  22021 }, {  100,  17926 }, {  150, 14674 },
	{  200,  12081 }, {  250,  10000 }, {  300,   8315 }, {  350,  6948 },
	{  400,   5834 }, {  450,   4917 }, {  500,   4161 }, {  550,  3535 },
	{  600,   3014 },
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

static int mt6375_read_addr(struct mt6375_battery *b, u16 addr, u8 reg,
			    void *buf, size_t len)
{
	struct i2c_msg msgs[2] = {
		{
			.addr = addr,
			.flags = 0,
			.len = 1,
			.buf = &reg,
		},
		{
			.addr = addr,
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

static int mt6375_write_addr8(struct mt6375_battery *b, u16 addr, u8 reg,
			      u8 val)
{
	u8 buf[2] = { reg, val };
	struct i2c_msg msg = {
		.addr = addr,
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

static int mt6375_read(struct mt6375_battery *b, u8 reg, void *buf, size_t len)
{
	return mt6375_read_addr(b, b->client->addr, reg, buf, len);
}

static int mt6375_read8(struct mt6375_battery *b, u8 reg, u8 *val)
{
	return mt6375_read_addr(b, b->client->addr, reg, val, 1);
}

static int mt6375_write8(struct mt6375_battery *b, u8 reg, u8 val)
{
	return mt6375_write_addr8(b, b->client->addr, reg, val);
}

static int mt6375_hk2_read8(struct mt6375_battery *b, u8 reg, u8 *val)
{
	return mt6375_read_addr(b, MT6375_HK2_I2C_ADDR, reg, val, 1);
}

static int mt6375_hk2_read16_le(struct mt6375_battery *b, u8 reg, u16 *val)
{
	u8 lo = 0, hi = 0;
	int ret;

	/* HK2 bank wraps bulk reads on 16-byte boundaries; read byte-by-byte */
	ret = mt6375_hk2_read8(b, reg, &lo);
	if (ret)
		return ret;
	ret = mt6375_hk2_read8(b, reg + 1, &hi);
	if (ret)
		return ret;

	*val = ((u16)hi << 8) | lo;
	return 0;
}

static int mt6375_ntc_ohm_to_dc(int ohm)
{
	int i, n = ARRAY_SIZE(mt6375_ntc_10k_table);

	if (ohm >= mt6375_ntc_10k_table[0].ohm)
		return mt6375_ntc_10k_table[0].temp_dc;
	if (ohm <= mt6375_ntc_10k_table[n - 1].ohm)
		return mt6375_ntc_10k_table[n - 1].temp_dc;

	for (i = 0; i < n - 1; i++) {
		int r_hi = mt6375_ntc_10k_table[i].ohm;
		int r_lo = mt6375_ntc_10k_table[i + 1].ohm;

		if (ohm <= r_hi && ohm >= r_lo) {
			int dt = mt6375_ntc_10k_table[i + 1].temp_dc -
				 mt6375_ntc_10k_table[i].temp_dc;

			return mt6375_ntc_10k_table[i].temp_dc +
			       (r_hi - ohm) * dt / (r_hi - r_lo);
		}
	}

	return 250;
}

static int mt6375_read_pack_ntc_locked(struct mt6375_battery *b)
{
	const u8 req = MT6375_HK2_RQST_BATON | MT6375_HK2_RQST_VREF;
	u16 baton = 0, vref = 0;
	u32 baton_raw, vref_raw;
	u64 r_ntc;
	int i, ret;

	ret = mt6375_write_addr8(b, MT6375_HK2_I2C_ADDR,
				 MT6375_HK2_AUXADC_RQST0, req);
	if (ret)
		goto err;

	/*
	 * HK2 RQST0 (0x38) is a write-to-trigger register that reads back 0x00
	 * immediately while clearing RDY (BIT(15)) in BATON (0x08) and VREF
	 * (0x0a). Wait for both RDY bits to assert (~1-2 ms on silicon).
	 */
	for (i = 0; i < 20; i++) {
		usleep_range(1500, 2500);
		ret = mt6375_hk2_read16_le(b, MT6375_HK2_AUXADC_BATON, &baton);
		if (ret)
			goto err;
		ret = mt6375_hk2_read16_le(b, MT6375_HK2_AUXADC_VREF, &vref);
		if (ret)
			goto err;
		if ((baton & MT6375_HK2_AUXADC_RDY) &&
		    (vref & MT6375_HK2_AUXADC_RDY))
			break;
	}

	if (!(baton & MT6375_HK2_AUXADC_RDY) || !(vref & MT6375_HK2_AUXADC_RDY)) {
		ret = -EAGAIN;
		goto err;
	}

	baton_raw = baton & MT6375_HK2_AUXADC_VAL_MASK;
	vref_raw = vref & MT6375_HK2_AUXADC_VAL_MASK;
	if (vref_raw < MT6375_HK2_VREF_MIN_RAW || baton_raw == 0 ||
	    baton_raw >= vref_raw - 32) {
		ret = -ERANGE;
		goto err;
	}

	r_ntc = div_u64((u64)MT6375_NTC_PULLUP_OHM * baton_raw,
			vref_raw - baton_raw);
	b->baton_mv = (int)((baton_raw * MT6375_HK2_AUXADC_FS_MV) >> 12);
	b->vref_mv = (int)((vref_raw * MT6375_HK2_AUXADC_FS_MV) >> 12);
	b->ntc_ohm = (int)min_t(u64, r_ntc, INT_MAX);
	b->temp_pack_dc = mt6375_ntc_ohm_to_dc(b->ntc_ohm);
	b->pack_ntc_valid = true;
	return 0;

err:
	b->pack_ntc_valid = false;
	return ret;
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

static int mt6375_ocv_capacity(struct mt6375_battery *b)
{
	if (b->bat_info) {
		int cap = power_supply_batinfo_ocv2cap(b->bat_info,
						       b->vbat_mv * 1000,
						       b->temp_dc / 10);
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

static unsigned int mt6375_aicr_ma_to_sel(int ma)
{
	int clamped = clamp(ma, MT6375_CHG_IAICR_MIN_MA,
			    MT6375_CHG_IAICR_MAX_MA);

	/* Round down to 25 mA step so hardware never exceeds the target limit */
	return MT6375_CHG_IAICR_OFF +
	       (unsigned int)(clamped - MT6375_CHG_IAICR_MIN_MA) /
	       MT6375_CHG_IAICR_STEP_MA;
}

static int mt6375_aicr_sel_to_ma(unsigned int sel)
{
	if (sel <= MT6375_CHG_IAICR_OFF)
		return MT6375_CHG_IAICR_MIN_MA;

	return min(MT6375_CHG_IAICR_MIN_MA +
		   (int)(sel - MT6375_CHG_IAICR_OFF) * MT6375_CHG_IAICR_STEP_MA,
		   MT6375_CHG_IAICR_MAX_MA);
}

static int mt6375_source_to_aicr_ma(bool online, int src_ma)
{
	int limit_ma;

	if (!online || src_ma <= 0)
		return MT6375_CHG_AICR_DEFAULT_MA;

	if (src_ma <= MT6375_CHG_AICR_DEFAULT_MA)
		return clamp(src_ma, MT6375_CHG_IAICR_MIN_MA,
			     MT6375_CHG_AICR_DEFAULT_MA);

	/* Leave OCP headroom below the advertised USB-C source current limit */
	limit_ma = max(src_ma - MT6375_CHG_AICR_HEADROOM_MA,
		       MT6375_CHG_AICR_DEFAULT_MA);
	limit_ma = min(limit_ma, src_ma);
	return clamp(limit_ma, MT6375_CHG_IAICR_MIN_MA,
		     MT6375_CHG_AICR_MAX_SAFE_MA);
}

static int mt6375_apply_aicr_locked(struct mt6375_battery *b,
				    const char *reason)
{
	int eff_ma;
	unsigned int target_sel, cur_sel;
	u8 reg = 0, new_reg, rb = 0;
	int ret;

	eff_ma = b->src_aicr_ma > 0 ? b->src_aicr_ma : MT6375_CHG_AICR_DEFAULT_MA;
	if (b->user_aicr_ma > 0)
		eff_ma = min(eff_ma, b->user_aicr_ma);

	target_sel = mt6375_aicr_ma_to_sel(eff_ma);

	ret = mt6375_read8(b, MT6375_PMU_CHG_AICR, &reg);
	if (ret)
		return ret;

	cur_sel = reg & MT6375_CHG_IAICR_MASK;
	if (cur_sel == target_sel) {
		b->aicr_ma = mt6375_aicr_sel_to_ma(cur_sel);
		return 0;
	}

	new_reg = (reg & ~MT6375_CHG_IAICR_MASK) |
		  (target_sel & MT6375_CHG_IAICR_MASK);
	ret = mt6375_write8(b, MT6375_PMU_CHG_AICR, new_reg);
	if (ret) {
		dev_warn(b->dev, "failed to write CHG_AICR=0x%02x: %d\n",
			 new_reg, ret);
		return ret;
	}

	if (!mt6375_read8(b, MT6375_PMU_CHG_AICR, &rb)) {
		b->aicr_ma = mt6375_aicr_sel_to_ma(rb & MT6375_CHG_IAICR_MASK);
		dev_info(b->dev,
			 "CHG_AICR (%s): 0x%02x->0x%02x (%d mA, src=%d mA, rb=0x%02x)\n",
			 reason, reg, new_reg, b->aicr_ma, b->src_limit_ma, rb);
	}

	return 0;
}

static bool mt6375_is_charger_online(int vbus_mv, bool otg_active, int ic_stat)
{
	return vbus_mv > 4000 && !otg_active && ic_stat != MT6375_IC_STAT_OTG;
}

static int mt6375_charge_enabled_locked(struct mt6375_battery *b)
{
	u8 v = 0;
	int ret;

	ret = mt6375_read8(b, MT6375_PMU_CHG_TOP1, &v);
	if (ret)
		return ret;

	return !!(v & MT6375_CHG_TOP1_EN);
}

static void mt6375_read_otg_state_locked(struct mt6375_battery *b)
{
	u8 top1 = 0, stat0 = 0;
	bool otg = false;

	if (!mt6375_read8(b, MT6375_PMU_CHG_TOP1, &top1)) {
		b->chg_en = !!(top1 & MT6375_CHG_TOP1_EN);
		otg = !!(top1 & MT6375_CHG_TOP1_OTG_EN);
	}

	if (!mt6375_read8(b, MT6375_PMU_CHG_STAT0, &stat0)) {
		b->ic_stat = stat0 & MT6375_CHG_IC_STAT_MASK;
		if (b->ic_stat == MT6375_IC_STAT_OTG)
			otg = true;
	}

	b->otg_active = otg;
}

static const char *mt6375_jeita_zone_name(enum mt6375_jeita_zone zone)
{
	switch (zone) {
	case MT6375_JEITA_COLD:
		return "cold";
	case MT6375_JEITA_COOL:
		return "cool";
	case MT6375_JEITA_NORMAL:
		return "normal";
	case MT6375_JEITA_WARM:
		return "warm";
	default:
		return "fallback";
	}
}

static enum mt6375_jeita_zone mt6375_eval_jeita_zone(struct mt6375_battery *b)
{
	if (!b->pack_ntc_valid)
		return MT6375_JEITA_FALLBACK;

	if (b->temp_die_c >= MT6375_JEITA_DIE_MAX_C)
		return MT6375_JEITA_WARM;

	if (b->temp_pack_dc < MT6375_JEITA_COLD_DC)
		return MT6375_JEITA_COLD;

	if (b->temp_pack_dc < MT6375_JEITA_COOL_DC)
		return MT6375_JEITA_COOL;

	if (b->temp_pack_dc > MT6375_JEITA_WARM_DC)
		return MT6375_JEITA_WARM;

	/* Apply 2.0 C hysteresis before returning from cool/warm to normal */
	if ((b->jeita_zone == MT6375_JEITA_COLD ||
	     b->jeita_zone == MT6375_JEITA_COOL) &&
	    b->temp_pack_dc < MT6375_JEITA_COOL_DC + MT6375_JEITA_HYST_DC)
		return MT6375_JEITA_COOL;

	if (b->jeita_zone == MT6375_JEITA_WARM &&
	    b->temp_pack_dc > MT6375_JEITA_WARM_DC - MT6375_JEITA_HYST_DC)
		return MT6375_JEITA_WARM;

	return MT6375_JEITA_NORMAL;
}

static void mt6375_apply_jeita_locked(struct mt6375_battery *b)
{
	enum mt6375_jeita_zone zone;
	int target_cv_mv, max_allowed_mv;
	unsigned int target_sel, cur_sel;
	u8 reg = 0, new_reg, rb = 0, eoc = 0;

	zone = mt6375_eval_jeita_zone(b);
	b->jeita_zone = zone;

	/* Wait until board CV max is parsed and never write while CHG_EN=0 or OTG boost is active */
	if (!b->cv_ready || b->otg_active || b->chg_en <= 0)
		return;

	max_allowed_mv = clamp(b->cv_max_mv, MT6375_CHG_CV_MIN_MV,
			       MT6375_CHG_CV_MAX_MV);

	switch (zone) {
	case MT6375_JEITA_NORMAL:
		target_cv_mv = max_allowed_mv;
		break;
	case MT6375_JEITA_COLD:
		target_cv_mv = min(max_allowed_mv, MT6375_JEITA_CV_COLD_MV);
		break;
	case MT6375_JEITA_COOL:
	case MT6375_JEITA_WARM:
		target_cv_mv = min(max_allowed_mv, MT6375_JEITA_CV_COOL_WARM_MV);
		break;
	case MT6375_JEITA_FALLBACK:
	default:
		target_cv_mv = min(max_allowed_mv, MT6375_JEITA_CV_FALLBACK_MV);
		break;
	}

	target_cv_mv = clamp(target_cv_mv, MT6375_CHG_CV_MIN_MV, max_allowed_mv);
	target_sel = (unsigned int)(target_cv_mv - MT6375_CHG_CV_MIN_MV) /
		     MT6375_CHG_CV_STEP_MV;

	if (mt6375_read8(b, MT6375_PMU_CHG_VCHG, &reg))
		return;

	cur_sel = reg & MT6375_CHG_CV_MASK;
	if (cur_sel != target_sel) {
		new_reg = (reg & ~MT6375_CHG_CV_MASK) |
			  (target_sel & MT6375_CHG_CV_MASK);
		if (mt6375_write8(b, MT6375_PMU_CHG_VCHG, new_reg)) {
			dev_warn(b->dev, "failed to write CHG_VCHG=0x%02x\n",
				 new_reg);
			return;
		}

		if (!mt6375_read8(b, MT6375_PMU_CHG_VCHG, &rb)) {
			unsigned int rb_sel = rb & MT6375_CHG_CV_MASK;

			b->cv_mv = min(MT6375_CHG_CV_MIN_MV +
				       (int)rb_sel * MT6375_CHG_CV_STEP_MV,
				       MT6375_CHG_CV_MAX_MV);
			dev_info(b->dev,
				 "JEITA %s (T_pack=%s%d.%d C, T_die=%d C): CHG_VCHG 0x%02x->0x%02x (%d mV, rb=0x%02x)\n",
				 mt6375_jeita_zone_name(zone),
				 b->temp_dc < 0 ? "-" : "",
				 abs(b->temp_dc) / 10, abs(b->temp_dc) % 10,
				 b->temp_die_c, reg, new_reg, b->cv_mv, rb);
		}
	}

	/*
	 * Enable hardware charge termination (TE, reg 0x28 bit 1) after
	 * CHG_VCHG is programmed so the buck charger transitions cleanly from
	 * IEOC (0x05) to CHG_DONE (0x07) at the target CV. If CV was raised
	 * after hardware had already latched CHG_DONE, pulse EOC_RST (bit 0)
	 * and cycle CHG_EN (0x20 bit 0) off/on to exit CHG_DONE cleanly.
	 */
	if (!mt6375_read8(b, MT6375_PMU_CHG_EOC1, &eoc)) {
		bool need_te = !(eoc & MT6375_CHG_TE_EN);
		bool need_rst = target_sel > cur_sel &&
				b->ic_stat == MT6375_IC_STAT_CHG_DONE;

		if (need_te || need_rst) {
			u8 eoc_new = (eoc & ~MT6375_CHG_EOC_RST) |
				     MT6375_CHG_TE_EN |
				     (need_rst ? MT6375_CHG_EOC_RST : 0);

			if (!mt6375_write8(b, MT6375_PMU_CHG_EOC1, eoc_new) &&
			    !mt6375_read8(b, MT6375_PMU_CHG_EOC1, &rb) &&
			    need_te)
				dev_info(b->dev,
					 "enabled MT6375 charge termination TE (0x28: 0x%02x->0x%02x, rb=0x%02x)\n",
					 eoc, eoc_new, rb);
		}

		if (need_rst) {
			u8 top1 = 0;

			if (!mt6375_read8(b, MT6375_PMU_CHG_TOP1, &top1) &&
			    (top1 & MT6375_CHG_TOP1_EN)) {
				mt6375_write8(b, MT6375_PMU_CHG_TOP1,
					      top1 & ~MT6375_CHG_TOP1_EN);
				usleep_range(10000, 15000);
				mt6375_write8(b, MT6375_PMU_CHG_TOP1, top1);
			}
		}
	}
}

static int mt6375_bat_status_from_state(int online, int chg_en, int ic_stat,
					int ibat_ma)
{
	if (!online)
		return POWER_SUPPLY_STATUS_DISCHARGING;
	if (chg_en <= 0)
		return POWER_SUPPLY_STATUS_NOT_CHARGING;
	if (ic_stat == MT6375_IC_STAT_CHG_DONE) {
		if (ibat_ma <= MT6375_EOC_CURRENT_MAX_MA)
			return POWER_SUPPLY_STATUS_FULL;
		return POWER_SUPPLY_STATUS_CHARGING;
	}

	switch (ic_stat) {
	case MT6375_IC_STAT_TRICKLE:
	case MT6375_IC_STAT_PRE:
	case MT6375_IC_STAT_FAST:
	case MT6375_IC_STAT_IEOC:
	case MT6375_IC_STAT_BG_CHG:
		return POWER_SUPPLY_STATUS_CHARGING;
	default:
		return POWER_SUPPLY_STATUS_NOT_CHARGING;
	}
}

static void mt6375_update_capacity_at(struct mt6375_battery *b,
				      unsigned long now)
{
	bool online = mt6375_is_charger_online(b->vbus_mv, b->otg_active,
					       b->ic_stat);
	int status = mt6375_bat_status_from_state(online, b->chg_en,
						  b->ic_stat, b->ibat_ma);
	int raw_cap = mt6375_ocv_capacity(b);
	int target_cap = raw_cap;

	if (!b->cap_valid) {
		if (status == POWER_SUPPLY_STATUS_FULL)
			b->cap_pct = 100;
		else if (status == POWER_SUPPLY_STATUS_CHARGING)
			b->cap_pct = min(raw_cap, 99);
		else
			b->cap_pct = raw_cap;
		b->cap_valid = true;
		b->cap_last_jiffies = now;
		b->was_online = online;
		b->prev_chg_en = b->chg_en;
		return;
	}

	/*
	 * Without a coulomb-counter fuel gauge, unplugging or disabling charge
	 * drops VBAT immediately from the CV plateau to resting OCV. Hold the
	 * anchored percentage across the relaxation window instead of jumping.
	 */
	if ((b->was_online && !online) ||
	    (online && b->prev_chg_en > 0 && b->chg_en == 0)) {
		b->cap_hold_until = now +
				    msecs_to_jiffies(MT6375_CAP_UNPLUG_HOLD_MS);
		b->cap_last_jiffies = now;
	}

	b->was_online = online;
	b->prev_chg_en = b->chg_en;

	if (status == POWER_SUPPLY_STATUS_FULL) {
		b->cap_pct = 100;
		b->cap_hold_until = 0;
		b->cap_last_jiffies = now;
		return;
	}

	if (status == POWER_SUPPLY_STATUS_CHARGING) {
		/*
		 * Anchor tethered charging at <= 99% until hardware reaches
		 * CHG_DONE with tapered current; never step downward on load
		 * ripple, and slew upward smoothly (+1% per 30 s).
		 */
		b->cap_hold_until = 0;
		target_cap = min(raw_cap, 99);
		if (target_cap > b->cap_pct &&
		    time_after_eq(now, b->cap_last_jiffies +
				  msecs_to_jiffies(MT6375_CAP_CHG_STEP_MS))) {
			b->cap_pct++;
			b->cap_last_jiffies = now;
		}
		return;
	}

	/* Discharging or Not charging */
	if (b->vbat_mv > 0 && b->vbat_mv <= MT6375_CAP_CRIT_VBAT_MV) {
		if (target_cap < b->cap_pct) {
			b->cap_pct = target_cap;
			b->cap_last_jiffies = now;
		}
		b->cap_hold_until = 0;
		return;
	}

	if (b->cap_hold_until) {
		if (time_before(now, b->cap_hold_until))
			return;
		b->cap_hold_until = 0;
	}

	/* Never jump upward off-charger; slew downward at most -1% per 60 s */
	if (target_cap < b->cap_pct &&
	    time_after_eq(now, b->cap_last_jiffies +
			  msecs_to_jiffies(MT6375_CAP_DISCHG_STEP_MS))) {
		b->cap_pct--;
		b->cap_last_jiffies = now;
	}
}

static void mt6375_update_capacity_locked(struct mt6375_battery *b)
{
	mt6375_update_capacity_at(b, jiffies);
}

static void mt6375_sample_locked(struct mt6375_battery *b, bool force)
{
	u16 raw = 0;
	u8 reg = 0;
	int v;

	if (!force && b->last_update &&
	    time_before(jiffies, b->last_update + HZ))
		return;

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
		b->temp_die_c = (int)raw - 56;

	if (!mt6375_read_pack_ntc_locked(b))
		b->temp_dc = b->temp_pack_dc;
	else
		b->temp_dc = b->temp_die_c * 10;

	mt6375_read_otg_state_locked(b);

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

	if (!mt6375_read8(b, MT6375_PMU_CHG_AICR, &reg))
		b->aicr_ma = mt6375_aicr_sel_to_ma(reg & MT6375_CHG_IAICR_MASK);

	if (b->aicr_ready)
		mt6375_apply_aicr_locked(b, "reclamp");

	mt6375_apply_jeita_locked(b);
	mt6375_update_capacity_locked(b);
}

static void mt6375_sync_tcpm_source(struct mt6375_battery *b, bool resample)
{
	struct power_supply *tcpm_psy;
	union power_supply_propval on_val = {}, cur_val = {};
	bool online = false;
	bool src_changed;
	int src_ma = 0, new_aicr_ma;
	int prev_aicr, new_aicr;
	bool prev_online, new_online;
	int prev_status, new_status, prev_cap, new_cap;

	tcpm_psy = power_supply_get_by_name(b->tcpm_psy_name);
	if (tcpm_psy) {
		if (!power_supply_get_property(tcpm_psy,
					       POWER_SUPPLY_PROP_ONLINE,
					       &on_val) &&
		    on_val.intval > 0)
			online = true;
		if (!power_supply_get_property(tcpm_psy,
					       POWER_SUPPLY_PROP_CURRENT_MAX,
					       &cur_val) &&
		    cur_val.intval > 0)
			src_ma = cur_val.intval / 1000;
		power_supply_put(tcpm_psy);
	}

	new_aicr_ma = mt6375_source_to_aicr_ma(online, src_ma);

	mutex_lock(&b->lock);
	src_changed = (b->tcpm_online != online || b->src_limit_ma != src_ma ||
		       b->src_aicr_ma != new_aicr_ma);
	b->tcpm_online = online;
	b->src_limit_ma = src_ma;
	b->src_aicr_ma = new_aicr_ma;

	prev_aicr = b->aicr_ma;
	prev_online = mt6375_is_charger_online(b->vbus_mv, b->otg_active,
					       b->ic_stat);
	prev_status = mt6375_bat_status_from_state(prev_online,
						   b->chg_en, b->ic_stat,
						   b->ibat_ma);
	prev_cap = b->cap_pct;

	mt6375_apply_aicr_locked(b, online ? "tcpm-sync" : "tcpm-offline");
	if (resample)
		mt6375_sample_locked(b, true);

	new_aicr = b->aicr_ma;
	new_online = mt6375_is_charger_online(b->vbus_mv, b->otg_active,
					      b->ic_stat);
	new_status = mt6375_bat_status_from_state(new_online,
						  b->chg_en, b->ic_stat,
						  b->ibat_ma);
	new_cap = b->cap_pct;
	mutex_unlock(&b->lock);

	if (b->usb_psy && (new_aicr != prev_aicr || new_online != prev_online ||
			   src_changed))
		power_supply_changed(b->usb_psy);
	if (b->bat_psy && resample &&
	    (new_status != prev_status || new_online != prev_online ||
	     new_cap != prev_cap || src_changed))
		power_supply_changed(b->bat_psy);
}

static void mt6375_aicr_work(struct work_struct *work)
{
	struct mt6375_battery *b =
		container_of(work, struct mt6375_battery, aicr_work);

	mt6375_sync_tcpm_source(b, true);
}

static int mt6375_psy_notifier(struct notifier_block *nb,
			       unsigned long evt, void *data)
{
	struct mt6375_battery *b =
		container_of(nb, struct mt6375_battery, psy_nb);
	struct power_supply *psy = data;

	if (evt != PSY_EVENT_PROP_CHANGED || !psy || !psy->desc ||
	    !psy->desc->name)
		return NOTIFY_OK;

	if (strcmp(psy->desc->name, b->tcpm_psy_name) != 0)
		return NOTIFY_OK;

	schedule_work(&b->aicr_work);
	return NOTIFY_OK;
}

static void mt6375_external_power_changed(struct power_supply *psy)
{
	struct mt6375_battery *b = power_supply_get_drvdata(psy);

	schedule_work(&b->aicr_work);
}

static void mt6375_monitor_work(struct work_struct *work)
{
	struct mt6375_battery *b =
		container_of(work, struct mt6375_battery, monitor_work.work);
	bool prev_online, new_online;
	int prev_status, new_status, prev_cv, new_cv, prev_cap, new_cap;

	mt6375_sync_tcpm_source(b, false);

	mutex_lock(&b->lock);
	prev_online = mt6375_is_charger_online(b->vbus_mv, b->otg_active,
					       b->ic_stat);
	prev_status = mt6375_bat_status_from_state(prev_online,
						   b->chg_en, b->ic_stat,
						   b->ibat_ma);
	prev_cv = b->cv_mv;
	prev_cap = b->cap_pct;

	mt6375_sample_locked(b, true);

	new_online = mt6375_is_charger_online(b->vbus_mv, b->otg_active,
					      b->ic_stat);
	new_status = mt6375_bat_status_from_state(new_online,
						  b->chg_en, b->ic_stat,
						  b->ibat_ma);
	new_cv = b->cv_mv;
	new_cap = b->cap_pct;
	mutex_unlock(&b->lock);

	if (b->usb_psy && new_online != prev_online)
		power_supply_changed(b->usb_psy);
	if (new_status != prev_status || new_online != prev_online ||
	    new_cv != prev_cv || new_cap != prev_cap)
		power_supply_changed(b->bat_psy);

	schedule_delayed_work(&b->monitor_work,
			      msecs_to_jiffies(MT6375_MONITOR_PERIOD_MS));
}

static void mt6375_cleanup_work(void *data)
{
	struct mt6375_battery *b = data;

	power_supply_unreg_notifier(&b->psy_nb);
	cancel_work_sync(&b->aicr_work);
	cancel_delayed_work_sync(&b->monitor_work);
}

static int mt6375_bat_get_property(struct power_supply *psy,
				   enum power_supply_property psp,
				   union power_supply_propval *val)
{
	struct mt6375_battery *b = power_supply_get_drvdata(psy);
	int chg_en, online, ic_stat, vbat_mv, ibat_ma, ichg_ma, cv_mv, temp_dc;
	int cap, ret = 0;
	bool pack_ntc_valid;

	mutex_lock(&b->lock);
	mt6375_sample_locked(b, false);
	online = mt6375_is_charger_online(b->vbus_mv, b->otg_active,
					  b->ic_stat);
	chg_en = b->chg_en;
	ic_stat = b->ic_stat;
	vbat_mv = b->vbat_mv;
	ibat_ma = b->ibat_ma;
	ichg_ma = b->ichg_ma;
	cv_mv = b->cv_mv;
	temp_dc = b->temp_dc;
	pack_ntc_valid = b->pack_ntc_valid;
	cap = b->cap_pct;
	mutex_unlock(&b->lock);

	switch (psp) {
	case POWER_SUPPLY_PROP_STATUS:
		val->intval = mt6375_bat_status_from_state(online, chg_en,
							   ic_stat, ibat_ma);
		break;
	case POWER_SUPPLY_PROP_CHARGE_TYPE:
		if (!online || chg_en <= 0) {
			val->intval = POWER_SUPPLY_CHARGE_TYPE_NONE;
		} else {
			switch (ic_stat) {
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
		val->intval = ichg_ma * 1000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_CURRENT_MAX:
		if (b->bat_info && b->bat_info->constant_charge_current_max_ua > 0)
			val->intval = b->bat_info->constant_charge_current_max_ua;
		else
			val->intval = MT6375_CHG_ICHG_MAX_MA * 1000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE:
		val->intval = cv_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_CONSTANT_CHARGE_VOLTAGE_MAX:
		val->intval = b->cv_max_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_PRESENT:
		val->intval = 1;
		break;
	case POWER_SUPPLY_PROP_ONLINE:
		val->intval = online;
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = vbat_mv * 1000;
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
			ret = -ENODATA;
		break;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		val->intval = ibat_ma * 1000;
		break;
	case POWER_SUPPLY_PROP_TEMP:
		val->intval = temp_dc;
		break;
	case POWER_SUPPLY_PROP_CAPACITY:
		val->intval = cap;
		break;
	case POWER_SUPPLY_PROP_HEALTH:
		if (pack_ntc_valid && temp_dc < MT6375_JEITA_COLD_DC)
			val->intval = POWER_SUPPLY_HEALTH_COLD;
		else if (pack_ntc_valid && temp_dc > MT6375_JEITA_HOT_DC)
			val->intval = POWER_SUPPLY_HEALTH_OVERHEAT;
		else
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
		ret = -EINVAL;
		break;
	}

	return ret;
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
	.external_power_changed = mt6375_external_power_changed,
};

static int mt6375_usb_get_property(struct power_supply *psy,
				   enum power_supply_property psp,
				   union power_supply_propval *val)
{
	struct mt6375_battery *b = power_supply_get_drvdata(psy);
	int vbus_mv, ibus_ma, aicr_ma, ic_stat;
	bool otg_active, prev_otg, otg_changed = false;

	mutex_lock(&b->lock);
	prev_otg = b->otg_active;
	mt6375_sample_locked(b, false);
	if (psp == POWER_SUPPLY_PROP_ONLINE) {
		mt6375_read_otg_state_locked(b);
		otg_changed = (b->otg_active != prev_otg);
	}
	vbus_mv = b->vbus_mv;
	ibus_ma = b->ibus_ma;
	aicr_ma = b->aicr_ma;
	ic_stat = b->ic_stat;
	otg_active = b->otg_active;
	mutex_unlock(&b->lock);

	if (otg_changed)
		schedule_work(&b->aicr_work);

	switch (psp) {
	case POWER_SUPPLY_PROP_ONLINE:
		val->intval = mt6375_is_charger_online(vbus_mv, otg_active,
						       ic_stat);
		break;
	case POWER_SUPPLY_PROP_VOLTAGE_NOW:
		val->intval = vbus_mv * 1000;
		break;
	case POWER_SUPPLY_PROP_CURRENT_NOW:
		val->intval = ibus_ma * 1000;
		break;
	case POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT:
		val->intval = aicr_ma * 1000;
		break;
	default:
		return -EINVAL;
	}

	return 0;
}

static int mt6375_usb_set_property(struct power_supply *psy,
				   enum power_supply_property psp,
				   const union power_supply_propval *val)
{
	struct mt6375_battery *b = power_supply_get_drvdata(psy);
	int req_ma, ret;

	if (psp != POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT)
		return -EINVAL;
	if (val->intval < 0)
		return -EINVAL;

	req_ma = val->intval / 1000;

	mutex_lock(&b->lock);
	if (req_ma == 0)
		b->user_aicr_ma = 0;
	else
		b->user_aicr_ma = clamp(req_ma, MT6375_CHG_IAICR_MIN_MA,
					MT6375_CHG_AICR_MAX_SAFE_MA);
	ret = mt6375_apply_aicr_locked(b, "sysfs");
	mutex_unlock(&b->lock);

	if (!ret)
		power_supply_changed(b->usb_psy);

	return ret;
}

static int mt6375_usb_prop_is_writeable(struct power_supply *psy,
					enum power_supply_property psp)
{
	return psp == POWER_SUPPLY_PROP_INPUT_CURRENT_LIMIT;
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
	.set_property = mt6375_usb_set_property,
	.property_is_writeable = mt6375_usb_prop_is_writeable,
	.external_power_changed = mt6375_external_power_changed,
};

static ssize_t charge_enable_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct mt6375_battery *b = dev_get_drvdata(dev);
	int en;

	mutex_lock(&b->lock);
	en = mt6375_charge_enabled_locked(b);
	mutex_unlock(&b->lock);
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
		if (!ret) {
			b->chg_en = !!en;
			mt6375_sample_locked(b, true);
		}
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
	b->cv_max_mv = MT6375_JEITA_CV_FALLBACK_MV;
	b->src_aicr_ma = MT6375_CHG_AICR_DEFAULT_MA;
	b->ic_stat = -1;
	snprintf(b->tcpm_psy_name, sizeof(b->tcpm_psy_name),
		 "tcpm-source-psy-%d-004e", client->adapter->nr);
	mutex_init(&b->lock);
	INIT_DELAYED_WORK(&b->monitor_work, mt6375_monitor_work);
	INIT_WORK(&b->aicr_work, mt6375_aicr_work);
	b->psy_nb.notifier_call = mt6375_psy_notifier;
	i2c_set_clientdata(client, b);

	ret = mt6375_read8(b, MT6375_PMU_DEV_INFO, &dev_info);
	if (ret)
		return dev_err_probe(dev, ret, "failed to read MT6375 DEV_INFO\n");

	if ((dev_info & MT6375_PMU_VID_MASK) != MT6375_PMU_VID_VAL)
		return dev_err_probe(dev, -ENODEV,
				     "unexpected MT6375 DEV_INFO 0x%02x\n",
				     dev_info);

	/*
	 * Cap CHG_AICR to a conservative 500 mA boot default BEFORE raising
	 * CHG_VCHG or enabling charging so a 1.5 A host port's OCP is never
	 * tripped by Preloader/LK's 2.0 A (0x4e) default before TCPM syncs.
	 */
	mutex_lock(&b->lock);
	b->aicr_ready = true;
	mt6375_apply_aicr_locked(b, "boot-default");
	mutex_unlock(&b->lock);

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
		if (b->bat_info->constant_charge_voltage_max_uv > 0)
			b->cv_max_mv = b->bat_info->constant_charge_voltage_max_uv / 1000;
		else if (b->bat_info->voltage_max_design_uv > 0)
			b->cv_max_mv = b->bat_info->voltage_max_design_uv / 1000;
		b->cv_max_mv = clamp(b->cv_max_mv, MT6375_CHG_CV_MIN_MV,
				     MT6375_CHG_CV_MAX_MV);
	} else {
		struct device_node *chg_np __free(device_node) =
			of_find_node_by_path("/charger");
		u32 cv_uv = 0;

		b->bat_info = NULL;
		if (chg_np &&
		    !of_property_read_u32(chg_np, "battery_cv", &cv_uv) &&
		    cv_uv >= MT6375_CHG_CV_MIN_MV * 1000 &&
		    cv_uv <= MT6375_CHG_CV_MAX_MV * 1000) {
			b->cv_max_mv = cv_uv / 1000;
			if (cv_uv >= 4450000)
				b->hv_cell_4450 = true;
		}
	}

	usb_cfg.drv_data = b;
	b->usb_psy = devm_power_supply_register(dev, &mt6375_usb_desc, &usb_cfg);
	if (IS_ERR(b->usb_psy))
		return dev_err_probe(dev, PTR_ERR(b->usb_psy),
				     "failed to register USB power_supply\n");

	ret = power_supply_reg_notifier(&b->psy_nb);
	if (ret)
		return dev_err_probe(dev, ret,
				     "failed to register power_supply notifier\n");

	ret = devm_add_action_or_reset(dev, mt6375_cleanup_work, b);
	if (ret)
		return ret;

	mutex_lock(&b->lock);
	b->cv_ready = true;
	b->cap_valid = false;
	mt6375_sample_locked(b, true);
	dev_info(dev,
		 "MT6375 PMU (DEV_INFO=0x%02x): VBAT=%d mV (%d%%) IBAT=%d mA VBUS=%d mV AICR=%d mA CV=%d/%d mV T_pack=%s%d.%d C (%s, BATON=%d mV VREF=%d mV R=%d ohm) T_die=%d C JEITA=%s ic_stat=0x%x chg_en=%d\n",
		 dev_info, b->vbat_mv, b->cap_pct,
		 b->ibat_ma, b->vbus_mv, b->aicr_ma, b->cv_mv, b->cv_max_mv,
		 b->temp_dc < 0 ? "-" : "",
		 abs(b->temp_dc) / 10, abs(b->temp_dc) % 10,
		 b->pack_ntc_valid ? "HK2-NTC" : "TEMPJC-fallback",
		 b->baton_mv, b->vref_mv, b->ntc_ohm,
		 b->temp_die_c, mt6375_jeita_zone_name(b->jeita_zone),
		 b->ic_stat, b->chg_en);
	mutex_unlock(&b->lock);

	schedule_delayed_work(&b->monitor_work,
			      msecs_to_jiffies(MT6375_MONITOR_PERIOD_MS));

	if (of_device_is_compatible(dev->of_node, "mediatek,mt6375"))
		mt6375_maybe_spawn_stock_tcpc(client);

	/* Sync immediately in case tcpm-source-psy was already registered */
	schedule_work(&b->aicr_work);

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

#if IS_ENABLED(CONFIG_BATTERY_MT6375_KUNIT_TEST)
#include "mt6375-battery-test.c"
#endif
