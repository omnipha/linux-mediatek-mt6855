# Cubot KingKong 11 · Battery and Charger (`#24`)

> **Status:** Repo-side driver, DT, defconfig, and build prepared (`pending device verification` — blocked on active 12 h unattended soak `#22`/`#23` reaching `h=12`). Do not update `STATUS.md` until verified on-device after cold boot.

## Stock Hardware Verification (`vendor_boot_a` DTB)

Verified directly from the archived stock Cubot KingKong 11 (`KINGKONG_11`) `vendor_boot_a.bin` FDT:

| Component | Bus / Address | Details |
|---|---|---|
| **MT6375** PMU / Charger / ADC | `i2c5` (`i2c@11b20000`, GIC SPI `405`), I2C slave `0x34` | Primary buck charger (`primary_chg`), one-shot ADC (`CHGVIN`, `VSYS`, `VBAT`, `IBUS`, `IBAT`, `TEMPJC`), `CHG_TOP1` (`0x20`) bit 0 `CHG_EN`, `DEV_INFO` (`0x00`) `0x7x` |
| **MT6375** BM fuel gauge | `i2c5`, I2C slave `0x1a` | Coulomb-counter hardware (vendor GM30 algorithm requires proprietary NVRAM/userspace calibration) |
| **MT6375** TCPC | `i2c5`, I2C slave `0x4e` | USB Type-C PD / CC controller + 5 V / 1.8 A OTG VBUS boost (`#25`), shared IRQ GPIO `7` active-low |
| **Southchip SC853x** | `i2c3` (`i2c@11db0000`, GIC SPI `403`), I2C slave `0x61` | Standalone 2:1 direct-charge pump (`primary_dvchg`, IRQ GPIO `6`) for high-voltage fast charging only |

### KingKong 11 Cell Profile (Different from Reference `beryl`)

Unlike `beryl`'s 4.30 V generic OCV table, KingKong 11 uses a **4.45 V high-voltage 9998 mAh Li-Po cell** (`vendor_boot_a` DTB `/charger` `battery_cv = 4450000 uV`, `mtk_gauge` `g_Q_MAX = 9998 mAh`, `battery0_profile_t1` at 25 °C):

- `100%` OCV: `4432 mV`
- `50%` OCV: `3882 mV`
- `0%` OCV: `3367 mV`

This exact 25 °C OCV table is encoded in `mt6855-cubot-kingkong-11.dts` as a standard `simple-battery` node (`battery_cell`) consumed by `drivers/power/supply/mt6375-battery.c` via `power_supply_get_battery_info()` / `power_supply_batinfo_ocv2cap()`.

## Interfaces Exposed

- `/sys/class/power_supply/battery`: `status` (`Charging`/`Discharging`/`Full`/`Not charging`), `present`, `online`, `voltage_now`, `voltage_max_design`, `voltage_min_design`, `charge_full_design`, `current_now`, `temp`, `capacity`, `health`, `technology`.
- `/sys/class/power_supply/mt6375-usb`: `online`, `voltage_now` (VBUS), `current_now` (IBUS).
- `/sys/bus/i2c/devices/*-0034/charge_enable`: read/write `0`/`1` to pause or resume charging (`CHG_TOP1.CHG_EN`).

## Known Limitation

Capacity is OCV-derived from the calibrated KingKong 11 25 °C curve rather than coulomb-counted via the MT6375 BM die (GM30). While charging near CV (`4.45 V`), voltage-derived SoC reads slightly higher than resting OCV.

## Pending On-Device Verification (after 12 h soak finishes)

1. Cold-boot the newly built kernel on `boot_a`.
2. Verify `i2c-mt65xx` (`11b20000.i2c`) and `mt6375-battery` probe in `dmesg`:
   ```bash
   dmesg | grep -iE '11b20000|mt6375-battery|MT6375 PMU'
   ```
3. Read battery and USB power supply properties while plugged into USB (charging) and unplugged on battery (discharging, over WLAN SSH):
   ```bash
   grep -H '' /sys/class/power_supply/battery/{status,capacity,voltage_now,current_now,temp,online,present,voltage_max_design,charge_full_design}
   grep -H '' /sys/class/power_supply/mt6375-usb/{online,voltage_now,current_now}
   ```
4. Verify `charge_enable` toggling drops `current_now` and flips `status` cleanly:
   ```bash
   CHG_SW=$(echo /sys/bus/i2c/devices/*-0034/charge_enable)
   cat "$CHG_SW"
   echo 0 > "$CHG_SW"; sleep 2; cat /sys/class/power_supply/battery/{status,current_now}
   echo 1 > "$CHG_SW"; sleep 2; cat /sys/class/power_supply/battery/{status,current_now}
   ```
5. Update `Documentation/kingkong-11/STATUS.md` `"Battery, charger"` row from ⚪ to ✅ with measured values and close `#24`.
