# Cubot KingKong 11 · Battery, Charger & Direct-Charge Pump (`#24`, `#43`)

> **Status:** Repo-side driver, DT, defconfig, and build prepared (`pending device verification` — blocked on active 12 h unattended soak `#22`/`#23` reaching `h=12`). Nothing below has been measured on hardware yet; `/sys/class/power_supply` has not been read on the unit.

## Stock Hardware Verification (`vendor_boot_a` DTB + `dtbo_a`)

Verified directly from the archived stock Cubot KingKong 11 (`KINGKONG_11`) `vendor_boot_a.bin` FDT, `dtbo_a.bin`, and stock kernel modules (`mt6375-charger.ko`, `sc853x_charger.ko`):

| Component | Bus / Address | Details |
|---|---|---|
| **MT6375** PMU / Charger / ADC | `i2c5` (`i2c@11b20000`, GIC SPI `405`), I2C slave `0x34` | Primary buck charger (`primary_chg`), one-shot ADC (`CHGVIN`, `VSYS`, `VBAT`, `IBUS`, `IBAT`, `TEMPJC`), `DEV_INFO` (`0x00`) `0x7x`, `CHG_TOP1` (`0x20`) bit 0 `CHG_EN`, `CHG_AICR` (`0x22` `[6:0]`, `100–3225 mA`, `25 mA` step, offset `2`), `CHG_VCHG` (`0x25` `[6:0]`, `3900–4710 mV`, `10 mV` step), `CHG_ICHG` (`0x26` `[5:0]`, `300–3150 mA`, `50 mA` step, offset `6`), `CHG_STAT0` (`0x34` `[3:0]` `IC_STAT`) |
| **MT6375** BM fuel gauge | `i2c5`, I2C slave `0x1a` | Coulomb-counter hardware (vendor GM30 algorithm requires proprietary NVRAM/userspace calibration) |
| **MT6375** TCPC | `i2c5`, I2C slave `0x4e` | USB Type-C PD / CC controller + 5 V / 1.8 A OTG VBUS boost (`#25`, `#42`), shared IRQ GPIO `7` active-low; stock `pd-data` advertises `5 V / 3 A` fixed (`0x1912c`) + `3.3–11 V / 3 A` PPS (`0xc0dc243c`), with `dtbo_a` fragment 26 capping `pd_vbus_upper_bound = 9.0 V` (`0x895440` µV) |
| **Southchip SC853x** | `i2c3` (`i2c@11db0000`, GIC SPI `403`), I2C slave `0x61` | Standalone 2:1 direct-charge pump (`southchip,sc853x-standalone`, `primary_dvchg`, IRQ GPIO `6`, `reg 0x03` `[3:0]` `DEV_ID = 0x03`, `[7:4]` `DEV_REV`) for high-voltage USB-PD PPS fast charging only |

### KingKong 11 Cell Profile (Different from Reference `beryl`)

Unlike `beryl`'s 4.30 V generic OCV table, KingKong 11 uses a **4.45 V high-voltage 9998 mAh Li-Po cell** (`vendor_boot_a` DTB `/charger` `battery_cv = 4450000 uV`, `mtk_gauge` `g_Q_MAX = 9998 mAh`, `battery0_profile_t1` at 25 °C):

- `100%` OCV: `4432 mV`
- `50%` OCV: `3882 mV`
- `0%` OCV: `3367 mV`

This exact 25 °C OCV table is encoded in `mt6855-cubot-kingkong-11.dts` as a standard `simple-battery` node (`battery_cell`) consumed by `drivers/power/supply/mt6375-battery.c` via `power_supply_get_battery_info()` / `power_supply_batinfo_ocv2cap()`.

## Kconfig Audit (`#24`, `#43`)

Checked against `drivers/power/supply/Kconfig`, `drivers/mfd/Kconfig`, `drivers/usb/typec/tcpm/Kconfig`, and `drivers/leds/Kconfig` in this `v7.3.8` tree:

| Symbol | Status in `v7.3.8` | Setting in `omnipha_mt6855_defconfig` | Notes |
|---|---|---|---|
| `CONFIG_BATTERY_MT6375` | Exists (`drivers/power/supply/mt6375-battery.c`) | `=y` | Sole MT6375 PMU battery/charger driver in this tree; binds `i2c5 @ 0x34`. |
| `CONFIG_CHARGER_MT6375` | **Does not exist** | N/A | Upstream only has `CONFIG_CHARGER_MT6370`; MT6375 has no upstream MFD/charger driver. |
| `CONFIG_BATTERY_MEGACHARGER` / `SC853x` | **Does not exist** | N/A | No direct-charge pump / Southchip SC853x driver exists in `v7.3.8`. |
| `CONFIG_TYPEC` / `CONFIG_TYPEC_TCPM` / `CONFIG_TYPEC_TCPCI` / `CONFIG_TYPEC_TCPCI_MT6375` | Exists (`drivers/usb/typec/tcpm/tcpci_mt6375.c`) | `=y` | Exposes `/sys/class/typec/port0/*` and `/sys/class/power_supply/tcpm-source-psy-*`. |
| `CONFIG_LEDS_TRIGGERS` / `CONFIG_LEDS_TRIGGER_TIMER` | Exists (`drivers/power/supply/power_supply_leds.c`) | `=y` | Compiles `power_supply_leds.o` for kernel-native `battery-charging*` LED triggers (usable by AW2013 `#38` / GPIO115 red LED). |
| `CONFIG_I2C_CHARDEV` | Exists | `=y` | Enables post-soak read-only I2C3 `0x61` (`SC853x`) chip-ID probe without binding a driver. |

## Sysfs Interfaces Exposed Post-Probe (`#24`, `#43`)

### 1. `/sys/class/power_supply/battery` (`mt6375-battery`, `i2c5 @ 0x34`)

| Sysfs attribute | Source | Depends on `charge_enable`? |
|---|---|---|
| `status` | `VBUS > 4.0 V`, `CHG_TOP1.CHG_EN`, `IBAT > 20 mA`, `VBAT >= full_mv` | **Yes** — flips between `Charging` and `Not charging` (unless full) |
| `charge_type` | `CHG_STAT0` (`0x34` `[3:0]` `IC_STAT`: `2/3` → `Trickle`, `4/5/6` → `Fast`, `0/1/7/8/15` → `None`) gated by `online` & `CHG_TOP1.CHG_EN` | **Yes** — reports `None` when `charge_enable == 0` |
| `current_now` | ADC ch 6 `IBAT` (`2.5 mA/LSB`, reported in µA) | **Yes** — drops near `0` when `charge_enable == 0` |
| `voltage_now` | ADC ch 4 `VBAT` (`1.25 mV/LSB`, µV) | Indirect (settles toward resting OCV when charging stops) |
| `capacity` | OCV lookup against `battery_cell` 25 °C table (`0–100%`) | Indirect (voltage-derived) |
| `constant_charge_current` | `CHG_ICHG` (`0x26` `[5:0]`, `300–3150 mA`, `50 mA` step, µA) | No — programmed buck CC register limit |
| `constant_charge_current_max` | Hardware max `3150000` µA (or DT override) | No — static ceiling |
| `constant_charge_voltage` | `CHG_VCHG` (`0x25` `[6:0]`, `3900–4710 mV`, `10 mV` step, µV) | No — programmed buck CV register limit |
| `constant_charge_voltage_max` | `battery_cell` `constant-charge-voltage-max-microvolt` (`4450000` µV) | No — static design ceiling |
| `voltage_max_design`, `voltage_min_design`, `charge_full_design`, `technology`, `present`, `health`, `online`, `temp` | `battery_cell` DT + ADC ch 8 `TEMPJC` (`raw - 56` °C) | No |

### 2. `/sys/class/power_supply/mt6375-usb` & Control Switch (`mt6375-battery`, `i2c5 @ 0x34`)

| Sysfs path | Source | Depends on `charge_enable`? |
|---|---|---|
| `/sys/class/power_supply/mt6375-usb/online` | `VBUS > 4.0 V` (`0`/`1`) | No (tracks VBUS presence) |
| `/sys/class/power_supply/mt6375-usb/voltage_now` | ADC ch 1 `CHGVIN` (`6.25 mV/LSB`, µV) | No |
| `/sys/class/power_supply/mt6375-usb/current_now` | ADC ch 5 `IBUS` (`2.5 mA/LSB`, µA) | **Yes** — drops to system-only draw when `charge_enable == 0` |
| `/sys/class/power_supply/mt6375-usb/input_current_limit` | `CHG_AICR` (`0x22` `[6:0]`, `100–3225 mA`, `25 mA` step, µA) | No — programmed AICR register limit |
| `/sys/bus/i2c/devices/*-0034/charge_enable` | R/W `0`/`1` (`CHG_TOP1` `0x20` bit 0 `CHG_EN`); invalidates sample cache and triggers `power_supply_changed()` on both `battery` and `mt6375-usb` | **Control switch itself** |

### 3. Type-C Connector Class & TCPM Source Supply (`tcpci_mt6375`, `i2c5 @ 0x4e`)

- `/sys/class/typec/port0/`: `power_role` (`source [sink]` / `[source] sink`), `data_role`, `port_type`, `preferred_role`, `orientation`, and `power_operation_mode` (`default` = 500 mA USB, `1.5A`, `3.0A`, or `usb_power_delivery` — reports CC `Rp` current advertisement from the attached charger).
- `/sys/class/power_supply/tcpm-source-psy-*-004e/`: automatically registered by `drivers/usb/typec/tcpm/tcpm.c` (`online`, `usb_type`, `voltage_min`, `voltage_max`, `voltage_now`, `current_max`, `current_now`). Reports the CC-advertised (and later PD-negotiated) `current_limit` and `supply_voltage`.
- **Current PD gate:** `mt6855-cubot-kingkong-11.dts` keeps `pd-disable;` on `mt6375_tcpc`'s connector node for safe initial bring-up, so only 5 V Type-C CC `Rp` advertisements (`500 mA` / `1.5 A` / `3.0 A`) are active until USB-PD (`sink-pdos`) and the SC853x pump path are validated post-soak.

## SC853x Direct-Charge Pump Control Path (`#43`)

- **Role on this board:** Southchip `SC853x` (`i2c3 @ 0x61`, IRQ `GPIO6`, stock compatible `"southchip,sc853x-standalone"`, `primary_dvchg`) is a **2:1 switched-capacitor direct-charge pump** sitting in parallel with the MT6375 primary buck charger.
  - Standard **5 V charging** (USB SDP/CDP/DCP and 5 V Type-C CC `1.5 A`/`3.0 A`) runs entirely through the **MT6375 buck charger** (`i2c5 @ 0x34`); SC853x remains idle/disabled (`reg 0x0b` bit 7 = `0`).
  - **High-voltage fast charging** (~9 V PPS → ~4.5 V / 2× current into the 9998 mAh cell) requires USB-PD PPS negotiation on `mt6375_tcpc` (stock PDO `3.3–11 V / 3 A` PPS, capped at `9.0 V` by `dtbo_a` fragment 26 `pd_vbus_upper_bound`) coordinated with a dedicated SC853x control loop (disabling/throttling MT6375 buck, configuring SC853x OVP/OCP thresholds, enabling pump `reg 0x0b[7]`, and monitoring VBAT/IBAT/IBUS/TDIE + GPIO6 fault IRQ).
- **Repo-side status:** No upstream `sc853x` driver exists in `v7.3.8`. Rather than adding an untested high-current charge-pump write path blindly without hardware measurement, `i2c3` is enabled with `CONFIG_I2C_CHARDEV=y` so post-soak verification can first confirm the chip responds at `0x61` (`reg 0x03` `[3:0]` = `0x03` per stock `sc853x_detect_device()`), read its default protection registers, and observe its idle state while toggling `mt6375` `charge_enable`. Writing a mainline SC853x driver + enabling USB-PD PPS (`sink-pdos` on `mt6375_tcpc`) is the follow-up step once basic MT6375 5 V charging and `0x61` I2C presence are verified on-device.

## Charge-State & LED Indicator Plan (`#38`, `#43`)

With `CONFIG_LEDS_TRIGGERS=y` and `CONFIG_LEDS_TRIGGER_TIMER=y` enabled, `drivers/power/supply/power_supply_leds.c` automatically registers kernel LED triggers for `battery` and `mt6375-usb` on probe:

- `battery-charging` — on while `status == Charging`, off otherwise
- `battery-full` — on while `status == Full`, off otherwise
- `battery-charging-or-full` — on while charging or full
- `battery-charging-blink-full-solid` — blinks while charging, solid when full, off when discharging
- `battery-charging-orange-full-green` — multicolor trigger (applicable if a single multicolor LED classdev is used)
- `mt6375-usb-online` — on while VBUS > 4.0 V

These can drive the **AW2013 3-channel RGB indicator LED** (`i2c3 @ 0x45`, wired in `#38` as `red:indicator`, `green:indicator`, `blue:indicator`) or the discrete **GPIO115 `red` LED** directly from a udev rule / systemd oneshot with zero background daemon overhead:

```bash
# Example A (single-channel blink-while-charging, solid-when-full on AW2013 green):
echo battery-charging-blink-full-solid > /sys/class/leds/green:indicator/trigger

# Example B (red while charging, green when full on AW2013 RGB):
echo battery-charging > /sys/class/leds/red:indicator/trigger
echo battery-full     > /sys/class/leds/green:indicator/trigger
```

## Known Limitation

Capacity is OCV-derived from the calibrated KingKong 11 25 °C curve rather than coulomb-counted via the MT6375 BM die (GM30). While charging near CV (`4.45 V`), voltage-derived SoC reads slightly higher than resting OCV.

## Pending On-Device Verification (after 12 h soak finishes)

1. Cold-boot the newly built kernel on `boot_a`.
2. Verify `i2c-mt65xx` (`11b20000.i2c`, `11db0000.i2c`), `mt6375-battery`, and `mt6375-tcpc` probe in `dmesg`:
   ```bash
   dmesg | grep -iE '11b20000|11db0000|mt6375-battery|mt6375-tcpc|MT6375 PMU'
   ```
3. Read battery, USB, and Type-C / TCPM power-supply properties while plugged into a USB-C charger and while unplugged on battery (over WLAN SSH):
   ```bash
   grep -H '' /sys/class/power_supply/battery/{status,charge_type,capacity,voltage_now,current_now,constant_charge_current,constant_charge_current_max,constant_charge_voltage,constant_charge_voltage_max,temp,online,present,voltage_max_design,charge_full_design}
   grep -H '' /sys/class/power_supply/mt6375-usb/{online,voltage_now,current_now,input_current_limit}
   grep -H '' /sys/class/power_supply/tcpm-source-psy-*/{online,usb_type,voltage_now,current_max,current_now}
   grep -H '' /sys/class/typec/port0/{power_role,power_operation_mode,data_role,port_type,orientation}
   ```
4. Verify `charge_enable` toggling drops `current_now` (`IBAT` & `IBUS`), flips `status` (`Charging` → `Not charging`) and `charge_type` (`Fast`/`Trickle` → `None`), while hardware limit registers (`constant_charge_current`, `constant_charge_voltage`, `input_current_limit`) remain readable:
   ```bash
   CHG_SW=$(echo /sys/bus/i2c/devices/*-0034/charge_enable)
   cat "$CHG_SW"
   echo 0 > "$CHG_SW"; sleep 2; grep -H '' /sys/class/power_supply/battery/{status,charge_type,current_now}
   echo 1 > "$CHG_SW"; sleep 2; grep -H '' /sys/class/power_supply/battery/{status,charge_type,current_now}
   ```
5. Read-only SC853x I2C3 probe (`0x61`): confirm ACK and `reg 0x03` (`DEV_ID` bits `[3:0]` == `0x3`) and verify `reg 0x0b` bit 7 (`CHG_EN`) remains `0` during 5 V buck charging:
   ```bash
   I2C3_BUS=$(basename "$(readlink -f /sys/bus/platform/devices/11db0000.i2c/i2c-*)")
   i2cget -y "${I2C3_BUS#i2c-}" 0x61 0x03   # expect low nibble 0x3 (DEV_ID)
   i2cget -y "${I2C3_BUS#i2c-}" 0x61 0x0b   # check bit 7 (pump CHG_EN) == 0
   ```
6. Optional charge indicator check (after `#38` AW2013 probe): verify `battery-charging-blink-full-solid` appears in `/sys/class/leds/green:indicator/trigger` and follows `charge_enable` `0`/`1`.
7. Update `Documentation/kingkong-11/STATUS.md` `"Battery, charger"` row with measured values and close `#24` / update `#43`.

## Initial Hardware Probe (`2026-12-14`, `7.3.8-g25ba6febbc43`, rescue initramfs — pre-rollback)

Captured live on Cubot KingKong 11 (`KINGKONG_11`) on USB-C host power (`5 V`) before rolling back `boot_a` over the `#26` UFS regulator deferral:

- **Driver bind:** `mt6375-battery 5-0034: MT6375 PMU (DEV_INFO=0x72): VBAT=4360 mV (93%) IBAT=25 mA VBUS=4987 mV TEMP=35 C chg_en=1`; `mt6375-tcpc 5-004e: MT6375 TCPC registered (irq 22)`.
- **`/sys/class/power_supply/battery`:** `status=Charging`, `charge_type=Fast`, `capacity=93`, `voltage_now=4360000` µV, `current_now=25000` µA, `temp=350` (`35.0 °C`), `online=1`, `present=1`, `constant_charge_current=2000000` µA, `constant_charge_current_max=3150000` µA, `constant_charge_voltage=4350000` µV, `constant_charge_voltage_max=4450000` µV, `voltage_max_design=4450000` µV, `voltage_min_design=3367000` µV, `charge_full_design=9998000` µAh.
- **`/sys/class/power_supply/mt6375-usb`:** `online=1`, `voltage_now=5018000` µV, `current_now=527000` µA, `input_current_limit=2000000` µA.
- **`/sys/bus/i2c/devices/5-0034/charge_enable` toggle verified live:**
  - `charge_enable=0`: `status=Not charging`, `charge_type=N/A`, `current_now=2000` µA, `usb/voltage_now=4993000` µV, `usb/current_now=475000` µA.
  - `charge_enable=1`: `status=Charging`, `charge_type=Fast`, `current_now=22000` µA, `usb/voltage_now=4993000` µV, `usb/current_now=427000` µA.
- **`/sys/class/typec/port0` & `tcpm-source-psy-5-004e`:** `power_role=source [sink]`, `data_role=host [device]`, `port_type=[dual] source sink`, `preferred_role=sink`, `power_operation_mode=default`, `orientation=unknown`; `tcpm-source-psy-5-004e` `usb_type=[C] PD PD_PPS PD_SPR_AVS PD_PPS_SPR_AVS`, `online=0` (expected while `pd-disable` / sink role with no PD source contract).
- **Still pending full Debian cold boot (after `#26` UFS fix):** unplugged discharging check over WLAN SSH, read-only `i2c3 @ 0x61` SC853x `DEV_ID` (`reg 0x03`) + `reg 0x0b` check (busybox rescue lacked `i2cget`), and AW2013 LED trigger check (`#38`).
