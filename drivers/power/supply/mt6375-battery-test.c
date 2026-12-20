// SPDX-License-Identifier: GPL-2.0-only
/*
 * KUnit tests for the MT6375 battery capacity hold and slew state machine.
 *
 * Included directly by mt6375-battery.c when CONFIG_BATTERY_MT6375_KUNIT_TEST
 * is enabled so tests execute the real static state-machine helpers without
 * mocking I2C/ADC or adding live-device hooks.
 */

#include <kunit/test.h>
#include <linux/limits.h>

static void mt6375_test_init_bat(struct mt6375_battery *b)
{
	memset(b, 0, sizeof(*b));
	b->hv_cell_4450 = true;
	b->ic_stat = -1;
}

static void mt6375_test_initial_state(struct kunit *test)
{
	const unsigned long t0 = 1000 * HZ;
	struct mt6375_battery b;

	/* Initial sample at FULL sets 100% regardless of lower OCV */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.ibat_ma = 10;
	b.vbat_mv = 4314; /* 90% on hv4450 */
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_TRUE(test, b.cap_valid);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	KUNIT_EXPECT_EQ(test, b.cap_last_jiffies, t0);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);
	KUNIT_EXPECT_TRUE(test, b.was_online);
	KUNIT_EXPECT_EQ(test, b.prev_chg_en, 1);

	/* Initial sample while CHARGING clamps raw 100% to <= 99% */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_FAST;
	b.ibat_ma = 800;
	b.vbat_mv = 4432; /* 100% on hv4450 */
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_TRUE(test, b.cap_valid);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);

	/* Initial sample while DISCHARGING uses OCV directly without hold */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 0;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	b.vbat_mv = 4210; /* 80% on hv4450 */
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_TRUE(test, b.cap_valid);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 80);
	KUNIT_EXPECT_FALSE(test, b.was_online);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);

	/* Initial sample while NOT_CHARGING uses OCV directly without hold */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 0;
	b.ic_stat = MT6375_IC_STAT_VBUS_RDY;
	b.vbat_mv = 4210; /* 80% on hv4450 */
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_TRUE(test, b.cap_valid);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 80);
	KUNIT_EXPECT_TRUE(test, b.was_online);
	KUNIT_EXPECT_EQ(test, b.prev_chg_en, 0);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);
}

static void mt6375_test_full_and_charging_clamp(struct kunit *test)
{
	const unsigned long chg_step = msecs_to_jiffies(MT6375_CAP_CHG_STEP_MS);
	const unsigned long t0 = 1000 * HZ;
	struct mt6375_battery b;
	int i;

	/* Direct status / CHG_DONE taper guard checks */
	KUNIT_EXPECT_EQ(test,
			mt6375_bat_status_from_state(1, 1, MT6375_IC_STAT_CHG_DONE, 0),
			POWER_SUPPLY_STATUS_FULL);
	KUNIT_EXPECT_EQ(test,
			mt6375_bat_status_from_state(1, 1, MT6375_IC_STAT_CHG_DONE,
						     MT6375_EOC_CURRENT_MAX_MA),
			POWER_SUPPLY_STATUS_FULL);
	KUNIT_EXPECT_EQ(test,
			mt6375_bat_status_from_state(1, 1, MT6375_IC_STAT_CHG_DONE,
						     MT6375_EOC_CURRENT_MAX_MA + 1),
			POWER_SUPPLY_STATUS_CHARGING);
	KUNIT_EXPECT_EQ(test,
			mt6375_bat_status_from_state(0, 1, MT6375_IC_STAT_CHG_DONE, 0),
			POWER_SUPPLY_STATUS_DISCHARGING);
	KUNIT_EXPECT_EQ(test,
			mt6375_bat_status_from_state(1, 0, MT6375_IC_STAT_CHG_DONE, 0),
			POWER_SUPPLY_STATUS_NOT_CHARGING);

	/* Start CHARGING at 90% and slew upward at +1% / 30 s, clamped <= 99% */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_FAST;
	b.ibat_ma = 800;
	b.vbat_mv = 4314; /* 90% */
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 90);

	b.vbat_mv = 4432; /* 100% raw OCV */
	mt6375_update_capacity_at(&b, t0 + chg_step - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 90);

	for (i = 1; i <= 9; i++) {
		mt6375_update_capacity_at(&b, t0 + (unsigned long)i * chg_step);
		KUNIT_EXPECT_EQ(test, b.cap_pct, 90 + i);
	}
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);

	/* Remains clamped at 99% while still CHARGING, even with CHG_DONE + IBAT > 200 mA */
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.ibat_ma = MT6375_EOC_CURRENT_MAX_MA + 50;
	mt6375_update_capacity_at(&b, t0 + 10 * chg_step);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);

	/* Load ripple while CHARGING never steps downward */
	b.ic_stat = MT6375_IC_STAT_FAST;
	b.vbat_mv = 4210; /* 80% */
	mt6375_update_capacity_at(&b, t0 + 12 * chg_step);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);

	/* Tapered CHG_DONE transitions cleanly to 100% FULL */
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.ibat_ma = 2;
	mt6375_update_capacity_at(&b, t0 + 13 * chg_step);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);
}

static void mt6375_test_unplug_hold_and_slew(struct kunit *test)
{
	const unsigned long s1 = msecs_to_jiffies(1000);
	const unsigned long s30 = msecs_to_jiffies(30000);
	const unsigned long hold = msecs_to_jiffies(MT6375_CAP_UNPLUG_HOLD_MS);
	const unsigned long step = msecs_to_jiffies(MT6375_CAP_DISCHG_STEP_MS);
	const unsigned long t0 = 1000 * HZ;
	const unsigned long t1 = t0 + 10 * HZ;
	struct mt6375_battery b;

	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.ibat_ma = 2;
	b.vbat_mv = 4451;
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	/* Unplug with OCV sag to ~92% (4345 mV) */
	b.vbus_mv = 0;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	b.vbat_mv = 4345;
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, t1 + hold);
	KUNIT_EXPECT_EQ(test, b.cap_last_jiffies, t1);

	/* Hold at 1 s, 30 s, and right before 60 s expiry */
	mt6375_update_capacity_at(&b, t1 + s1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t1 + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t1 + hold - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	KUNIT_EXPECT_NE(test, b.cap_hold_until, 0UL);

	/* At 60 s hold expires and allows first -1% step */
	mt6375_update_capacity_at(&b, t1 + hold);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	KUNIT_EXPECT_EQ(test, b.cap_last_jiffies, t1 + hold);

	/* Normal -1% / 60 s slew thereafter */
	mt6375_update_capacity_at(&b, t1 + hold + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	mt6375_update_capacity_at(&b, t1 + hold + step - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	mt6375_update_capacity_at(&b, t1 + hold + step);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 98);
	mt6375_update_capacity_at(&b, t1 + hold + 2 * step);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 97);
}

static void mt6375_test_chg_en_off_hold(struct kunit *test)
{
	const unsigned long s1 = msecs_to_jiffies(1000);
	const unsigned long s30 = msecs_to_jiffies(30000);
	const unsigned long hold = msecs_to_jiffies(MT6375_CAP_UNPLUG_HOLD_MS);
	const unsigned long t0 = 1000 * HZ;
	const unsigned long t1 = t0 + 5 * HZ;
	const unsigned long t2 = t1 + s30;
	struct mt6375_battery b;

	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.ibat_ma = 2;
	b.vbat_mv = 4451;
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	/* CHG_EN -> 0 while tethered holds 100% across 1 s, 30 s, and < 60 s */
	b.chg_en = 0;
	b.ic_stat = MT6375_IC_STAT_VBUS_RDY;
	b.vbat_mv = 4345;
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, t1 + hold);

	mt6375_update_capacity_at(&b, t1 + s1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t1 + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t1 + hold - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	/* Expiry after CHG_EN off slews -1% at 60 s */
	mt6375_update_capacity_at(&b, t1 + hold);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);

	/* Re-arming on subsequent unplug after CHG_EN off holds another 60 s */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.vbat_mv = 4451;
	mt6375_update_capacity_at(&b, t0);

	b.chg_en = 0;
	b.vbat_mv = 4345;
	mt6375_update_capacity_at(&b, t1);
	mt6375_update_capacity_at(&b, t2);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	b.vbus_mv = 0;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	mt6375_update_capacity_at(&b, t2 + s1);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, t2 + s1 + hold);
	mt6375_update_capacity_at(&b, t2 + s1 + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t2 + s1 + hold - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t2 + s1 + hold);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
}

static void mt6375_test_no_upward_jump_off_charger(struct kunit *test)
{
	const unsigned long t0 = 1000 * HZ;
	struct mt6375_battery b;

	mt6375_test_init_bat(&b);
	b.vbus_mv = 0;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	b.vbat_mv = 4210; /* 80% */
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 80);

	/* OCV rebound while DISCHARGING never increases cap_pct */
	b.vbat_mv = 4432; /* 100% raw OCV */
	mt6375_update_capacity_at(&b, t0 + 1 * HZ);
	mt6375_update_capacity_at(&b, t0 + 60 * HZ);
	mt6375_update_capacity_at(&b, t0 + 300 * HZ);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 80);

	/* NOT_CHARGING (VBUS present, CHG_EN=0) also never steps upward */
	b.vbus_mv = 5000;
	b.chg_en = 0;
	b.ic_stat = MT6375_IC_STAT_VBUS_RDY;
	mt6375_update_capacity_at(&b, t0 + 420 * HZ);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 80);
}

static void mt6375_test_stale_timestamp_before_online_flips(struct kunit *test)
{
	const unsigned long s1 = msecs_to_jiffies(1000);
	const unsigned long s30 = msecs_to_jiffies(30000);
	const unsigned long hold = msecs_to_jiffies(MT6375_CAP_UNPLUG_HOLD_MS);
	const unsigned long t0 = 1000 * HZ;
	const unsigned long t1 = t0 + 300 * HZ;
	const unsigned long t2 = t1 + 5 * HZ;
	struct mt6375_battery b;

	/*
	 * Subcase A: Steady 99% CHARGING leaves cap_last_jiffies stale (t0).
	 * Direct online true -> false at t1 resets both cap_hold_until and
	 * cap_last_jiffies so no drop happens within 60 s.
	 */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_FAST;
	b.vbat_mv = 4432; /* raw 100%, clamped 99% */
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	KUNIT_EXPECT_EQ(test, b.cap_last_jiffies, t0);

	b.vbus_mv = 0;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	b.vbat_mv = 4345; /* 92% */
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	KUNIT_EXPECT_EQ(test, b.cap_last_jiffies, t1);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, t1 + hold);

	mt6375_update_capacity_at(&b, t1 + s1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	mt6375_update_capacity_at(&b, t1 + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	mt6375_update_capacity_at(&b, t1 + hold - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	mt6375_update_capacity_at(&b, t1 + hold);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 98);

	/*
	 * Subcase B: VBUS decay edge case before online flips (vbus > 4000 mV
	 * while IC_STAT transitions to SLEEP/NOT_CHARGING after stale 99%).
	 * Stale cap_last_jiffies allows at most one -1% step (99 -> 98) and
	 * immediately refreshes cap_last_jiffies, then online -> false arms hold.
	 */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_FAST;
	b.vbat_mv = 4432;
	mt6375_update_capacity_at(&b, t0);

	b.vbus_mv = 4200; /* still > 4000 mV */
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	b.vbat_mv = 4345;
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 98);
	KUNIT_EXPECT_EQ(test, b.cap_last_jiffies, t1);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);

	mt6375_update_capacity_at(&b, t1 + s1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 98);

	b.vbus_mv = 0; /* online flips true -> false */
	mt6375_update_capacity_at(&b, t2);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 98);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, t2 + hold);
	mt6375_update_capacity_at(&b, t2 + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 98);
	mt6375_update_capacity_at(&b, t2 + hold - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 98);
}

static void mt6375_test_timer_expiry_and_jiffies_wrap(struct kunit *test)
{
	const unsigned long s1 = msecs_to_jiffies(1000);
	const unsigned long s30 = msecs_to_jiffies(30000);
	const unsigned long hold = msecs_to_jiffies(MT6375_CAP_UNPLUG_HOLD_MS);
	const unsigned long t0 = ULONG_MAX - s30;
	const unsigned long t1 = t0 + s1;
	const unsigned long t_zero_hold = 0UL - hold;
	struct mt6375_battery b;

	/* Hold spans ULONG_MAX -> 0 wraparound cleanly */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.vbat_mv = 4451;
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	b.vbus_mv = 0;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	b.vbat_mv = 4345;
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	mt6375_update_capacity_at(&b, t1 + s1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t1 + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t1 + hold - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t1 + hold);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);

	/* Even if cap_hold_until computes to 0UL, cap_last_jiffies enforces 60 s */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.vbat_mv = 4451;
	mt6375_update_capacity_at(&b, t_zero_hold - s1);

	b.vbus_mv = 0;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	b.vbat_mv = 4345;
	mt6375_update_capacity_at(&b, t_zero_hold);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	mt6375_update_capacity_at(&b, t_zero_hold + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t_zero_hold + hold - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t_zero_hold + hold);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
}

static void mt6375_test_negative_unavailable_vbat(struct kunit *test)
{
	const unsigned long s1 = msecs_to_jiffies(1000);
	const unsigned long s30 = msecs_to_jiffies(30000);
	const unsigned long hold = msecs_to_jiffies(MT6375_CAP_UNPLUG_HOLD_MS);
	const unsigned long step = msecs_to_jiffies(MT6375_CAP_DISCHG_STEP_MS);
	const unsigned long t0 = 1000 * HZ;
	const unsigned long t1 = t0 + 10 * HZ;
	struct mt6375_battery b;

	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.vbat_mv = 4451;
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	/* 0 mV or negative VBAT must NOT trigger the <= 3450 mV safety bypass */
	b.vbus_mv = 0;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	b.vbat_mv = 0;
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	KUNIT_EXPECT_NE(test, b.cap_hold_until, 0UL);

	b.vbat_mv = -50;
	mt6375_update_capacity_at(&b, t1 + s1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t1 + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	mt6375_update_capacity_at(&b, t1 + hold - 1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	/* After hold expires, slews only -1% / 60 s instead of snapping to 0% */
	mt6375_update_capacity_at(&b, t1 + hold);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 99);
	mt6375_update_capacity_at(&b, t1 + hold + step);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 98);
}

static void mt6375_test_critical_voltage_bypass(struct kunit *test)
{
	const unsigned long s1 = msecs_to_jiffies(1000);
	const unsigned long s30 = msecs_to_jiffies(30000);
	const unsigned long t0 = 1000 * HZ;
	const unsigned long t1 = t0 + 10 * HZ;
	struct mt6375_battery b;

	/* 3451 mV (> 3450 mV) stays protected by unplug hold */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.vbat_mv = 4451;
	mt6375_update_capacity_at(&b, t0);

	b.vbus_mv = 0;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	b.vbat_mv = MT6375_CAP_CRIT_VBAT_MV + 1;
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	KUNIT_EXPECT_NE(test, b.cap_hold_until, 0UL);
	mt6375_update_capacity_at(&b, t1 + s30);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	/* <= 3450 mV triggers intentional critical-voltage safety bypass */
	b.vbat_mv = MT6375_CAP_CRIT_VBAT_MV;
	mt6375_update_capacity_at(&b, t1 + s30 + s1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 0);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);
	KUNIT_EXPECT_EQ(test, b.cap_last_jiffies, t1 + s30 + s1);

	/* NOT_CHARGING (CHG_EN=0) also honors critical-voltage bypass */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.vbat_mv = 4451;
	mt6375_update_capacity_at(&b, t0);

	b.chg_en = 0;
	b.ic_stat = MT6375_IC_STAT_VBUS_RDY;
	b.vbat_mv = 3400;
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 0);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, 0UL);

	/* Active CHARGING does not trigger the discharging safety drop */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_FAST;
	b.vbat_mv = 3689; /* 10% */
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 10);

	b.vbat_mv = 3400;
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 10);
}

static void mt6375_test_otg_boost_not_online_or_charging(struct kunit *test)
{
	const unsigned long hold = msecs_to_jiffies(MT6375_CAP_UNPLUG_HOLD_MS);
	const unsigned long t0 = 1000 * HZ;
	const unsigned long t1 = t0 + 10 * HZ;
	struct mt6375_battery b;

	/* Sourcing 5 V OTG boost must never report charger online */
	KUNIT_EXPECT_FALSE(test,
			   mt6375_is_charger_online(5018, true, MT6375_IC_STAT_OTG));
	KUNIT_EXPECT_FALSE(test,
			   mt6375_is_charger_online(5018, false, MT6375_IC_STAT_OTG));
	KUNIT_EXPECT_FALSE(test,
			   mt6375_is_charger_online(5018, true, MT6375_IC_STAT_FAST));
	KUNIT_EXPECT_TRUE(test,
			  mt6375_is_charger_online(5018, false, MT6375_IC_STAT_FAST));
	KUNIT_EXPECT_FALSE(test,
			   mt6375_is_charger_online(3900, false, MT6375_IC_STAT_SLEEP));

	/* Full charger -> OTG boost transitions to offline/Discharging and arms hold */
	mt6375_test_init_bat(&b);
	b.vbus_mv = 5000;
	b.chg_en = 1;
	b.ic_stat = MT6375_IC_STAT_CHG_DONE;
	b.ibat_ma = 2;
	b.vbat_mv = 4451;
	mt6375_update_capacity_at(&b, t0);
	KUNIT_EXPECT_TRUE(test, b.was_online);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);

	b.vbus_mv = 5018;
	b.otg_active = true;
	b.ic_stat = MT6375_IC_STAT_OTG;
	b.vbat_mv = 4345;
	mt6375_update_capacity_at(&b, t1);
	KUNIT_EXPECT_FALSE(test, b.was_online);
	KUNIT_EXPECT_EQ(test,
			mt6375_bat_status_from_state(b.was_online, b.chg_en,
						     b.ic_stat, b.ibat_ma),
			POWER_SUPPLY_STATUS_DISCHARGING);
	KUNIT_EXPECT_EQ(test, b.cap_pct, 100);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, t1 + hold);

	/* Exiting OTG boost with no charger stays offline without re-arming hold */
	b.vbus_mv = 0;
	b.otg_active = false;
	b.ic_stat = MT6375_IC_STAT_SLEEP;
	mt6375_update_capacity_at(&b, t1 + 5 * HZ);
	KUNIT_EXPECT_FALSE(test, b.was_online);
	KUNIT_EXPECT_EQ(test, b.cap_hold_until, t1 + hold);
}

static struct kunit_case mt6375_battery_test_cases[] = {
	KUNIT_CASE(mt6375_test_initial_state),
	KUNIT_CASE(mt6375_test_full_and_charging_clamp),
	KUNIT_CASE(mt6375_test_unplug_hold_and_slew),
	KUNIT_CASE(mt6375_test_chg_en_off_hold),
	KUNIT_CASE(mt6375_test_no_upward_jump_off_charger),
	KUNIT_CASE(mt6375_test_stale_timestamp_before_online_flips),
	KUNIT_CASE(mt6375_test_timer_expiry_and_jiffies_wrap),
	KUNIT_CASE(mt6375_test_negative_unavailable_vbat),
	KUNIT_CASE(mt6375_test_critical_voltage_bypass),
	KUNIT_CASE(mt6375_test_otg_boost_not_online_or_charging),
	{}
};

static struct kunit_suite mt6375_battery_test_suite = {
	.name = "mt6375-battery",
	.test_cases = mt6375_battery_test_cases,
};

kunit_test_suite(mt6375_battery_test_suite);
