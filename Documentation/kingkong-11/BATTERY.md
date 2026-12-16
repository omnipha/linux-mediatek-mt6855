# Cubot KingKong 11 · Battery, Charger & Direct-Charge Pump (`#24`, `#43`, `#65`, `#69`, `#70`)

> **Status:** Live on `7.3.8-gbaaaa3604772` (#24, #43, #62, #65, #70 closed; #69 open pending timed ≥30 s physical cable-unplug readout): `mt6375-battery` on `i2c-5 @ 0x34`, `mt6375-tcpc` on `i2c-5 @ 0x4e`, `SC853x` on `i2c-3 @ 0x61` (idle), `MT6375 BM` on `i2c-5 @ 0x1a` (ACKs, no mainline GM30 driver). Pack NTC via HK2 `0x64` = `27.9 °C` (`30.8 °C` earlier on `ba69b76e4`). `CHG_AICR` syncs `0x4e→0x12 (500 mA)→0x32 (1300 mA)` on `1.5 A` or `0x6e (2800 mA)` on `3.0 A` Type-C with `0` OCP bounces; `CHG_VCHG 0x37` (4.45 V) + `TE` reaches `Full` / `capacity=100%`, `VBAT=4.451 V`, `IBAT=0–2 mA`, `upower=fully-charged`.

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
| `/sys/class/power_supply/mt6375-usb/input_current_limit` | R/W `CHG_AICR` (`0x22` `[6:0]`, `100–3225 mA`, `25 mA` step, offset `2`, µA); auto-synced to `tcpm-source-psy` (`500 mA` boot/SDP default, `src - 200 mA` above `500 mA`, `1300 mA` for `1.5 A` CC, up to `2800 mA` for `3.0 A` CC/DCP); sysfs writes clamped to `<= source limit` (`0` clears user cap) | No — programmed AICR register limit |
| `/sys/bus/i2c/devices/*-0034/charge_enable` | R/W `0`/`1` (`CHG_TOP1` `0x20` bit 0 `CHG_EN`); invalidates sample cache and triggers `power_supply_changed()` on both `battery` and `mt6375-usb` | **Control switch itself** |

### 3. Type-C Connector Class & TCPM Source Supply (`tcpci_mt6375`, `i2c5 @ 0x4e`)

- `/sys/class/typec/port0/`: `power_role` (`source [sink]` / `[source] sink`), `data_role`, `port_type`, `preferred_role`, `orientation`, and `power_operation_mode` (`default` = 500 mA USB, `1.5A`, `3.0A`, or `usb_power_delivery` — reports CC `Rp` current advertisement from the attached charger).
- `/sys/class/power_supply/tcpm-source-psy-*-004e/`: automatically registered by `drivers/usb/typec/tcpm/tcpm.c` (`online`, `usb_type`, `voltage_min`, `voltage_max`, `voltage_now`, `current_max`, `current_now`). Reports the CC-advertised (and later PD-negotiated) `current_limit` and `supply_voltage`.
- **Current PD gate:** `mt6855-cubot-kingkong-11.dts` keeps `pd-disable;` on `mt6375_tcpc`'s connector node for safe initial bring-up, so only 5 V Type-C CC `Rp` advertisements (`500 mA` / `1.5 A` / `3.0 A`) are active until USB-PD (`sink-pdos`) and the SC853x pump path are validated post-soak.

## SC853x Direct-Charge Pump Control Path (`#43`)

- **Role on this board:** Southchip `SC853x` (`i2c3 @ 0x61`, IRQ `GPIO6`, stock compatible `"southchip,sc853x-standalone"`, `primary_dvchg`) is a **2:1 switched-capacitor direct-charge pump** sitting in parallel with the MT6375 primary buck charger.
  - Standard **5 V charging** (USB SDP/CDP/DCP and 5 V Type-C CC `1.5 A`/`3.0 A`) runs entirely through the **MT6375 buck charger** (`i2c5 @ 0x34`); SC853x remains idle/disabled (`reg 0x0b` bit 7 = `0`).
  - **High-voltage fast charging** (~9 V PPS → ~4.5 V / 2× current into the 9998 mAh cell) requires USB-PD PPS negotiation on `mt6375_tcpc` (stock PDO `3.3–11 V / 3 A` PPS, capped at `9.0 V` by `dtbo_a` fragment 26 `pd_vbus_upper_bound`) coordinated with a dedicated SC853x control loop (disabling/throttling MT6375 buck, configuring SC853x OVP/OCP thresholds, enabling pump `reg 0x0b[7]`, and monitoring VBAT/IBAT/IBUS/TDIE + GPIO6 fault IRQ).
- **Board DTS modeling (`arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts`):**
  - Primary 5 V buck charger & battery monitor: `mt6375_battery: battery@34` (`mediatek,mt6375-battery`) on `&i2c5` referencing `battery_cell` (`simple-battery`, `4.45 V / 9998 mAh` KK11 25 °C OCV curve), exposing `/sys/class/power_supply/{battery,mt6375-usb}` and `5-0034/charge_enable` (`CHG_TOP1` bit 0).
  - Type-C CC / current-limit reporting: `mt6375_tcpc: tcpc@4e` (`mediatek,mt6375-tcpc`, IRQ GPIO `7`) on `&i2c5` exposing `/sys/class/typec/port0/{power_role,power_operation_mode,data_role,orientation}` and `/sys/class/power_supply/tcpm-source-psy-5-004e`.
  - Direct-charge pump placeholder: `sc853x_charger: charger@61` (`southchip,sc853x-standalone`, `sc853x_pins` IRQ GPIO `6`, `status = "disabled"`) under `&i2c3`.
- **Exact upstream gap:** No `CONFIG_CHARGER_MT6375`, `CONFIG_BATTERY_MEGACHARGER`, or Southchip `SC853x` driver exists in Linux `v7.3.8` (`drivers/power/supply/Kconfig` only has `CONFIG_CHARGER_MT6370` for MT6370 and our `CONFIG_BATTERY_MT6375`). Enabling 9 V USB-PD PPS direct charging requires (1) a mainline `sc853x` charger driver with OVP/OCP/TDIE protection and GPIO6 fault IRQ handling, (2) removing `pd-disable;` and wiring `sink-pdos` (`5 V / 3 A` fixed + `3.3–9.0 V / 3 A` PPS per `dtbo_a` frag 26) on `mt6375_tcpc`, and (3) a coordinated MT6375 buck-throttle + SC853x pump regulation loop. Until then, 5 V charging runs safely and reliably through `mt6375-battery` (`i2c5 @ 0x34`) while SC853x stays idle.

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

## Verification Procedure (Completed for `#24` & `#43` — Both Closed)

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

## Live Silicon Measurements (`2026-12-14`, `7.3.8-g287cb1379eb1` & `7.3.8-g93fd2c380f7a-dirty`)

Measured on Cubot KingKong 11 (`KINGKONG_11`) on full Debian cold boot (5 V tethered USB-C host input):

- **`/sys/class/power_supply/battery` (`5-0034`, `DEV_INFO=0x72`):**
  - `STATUS=Charging`, `CHARGE_TYPE=Fast`, `HEALTH=Good`, `PRESENT=1`, `ONLINE=1`, `TECHNOLOGY=Li-ion`
  - `VOLTAGE_NOW=4362000` µV (`4.362 V`), `CURRENT_NOW=42000` µA (`+42 mA`), `CAPACITY=93%`, `TEMP=310` (`31.0 °C` `TEMPJC`)
  - `CONSTANT_CHARGE_CURRENT=2000000` µA (`max=3150000`), `CONSTANT_CHARGE_VOLTAGE=4350000` µV (`max=4450000`)
  - `VOLTAGE_MAX_DESIGN=4450000` µV, `VOLTAGE_MIN_DESIGN=3367000` µV, `CHARGE_FULL_DESIGN=9998000` µAh
- **`/sys/class/power_supply/mt6375-usb` (`5-0034`):**
  - `ONLINE=1`, `VOLTAGE_NOW=5075000` µV (`5.075 V`), `CURRENT_NOW=200000` µA (`200 mA`), `INPUT_CURRENT_LIMIT=2000000` µA (`2.0 A`)
- **`/sys/class/power_supply/tcpm-source-psy-5-004e` & `/sys/class/typec/port0/` (`5-004e`, after `630f127d4` IRQ fix):**
  - `tcpm-source-psy-5-004e`: `ONLINE=1`, `USB_TYPE=[C]`, `VOLTAGE_NOW=5000000` µV, `CURRENT_NOW=1500000` µA (`CURRENT_MAX=1500000` µA)
  - `port0`: `power_role=source [sink]`, `data_role=host [device]`, `port_type=[dual] source sink`, `preferred_role=sink`, `power_operation_mode=1.5A`, `orientation=normal`
- **`/sys/bus/i2c/devices/5-0034/charge_enable`:** `1` (live `1→0→1` transitions verified: `Charging/Fast` ↔ `Not charging/N/A` with `IBAT` drop to `~2 mA`).
- **`SC853x` (`i2c-3 @ 0x61`, `3-0061` unbound `southchip,sc853x-standalone`) read-only register dump `0x00..0x2f`:**
  - `0x00..0x07`: `5a d1 13 03 e4 00 01 01` (`reg 0x03 DEV_ID = 0x03`)
  - `0x08..0x0f`: `98 00 e0 87 00 82 01 00` (`reg 0x0b = 0x87`, idle during 5 V buck charging)
  - `0x10..0x17`: `40 0f 00 00 20 0e 00 00`
  - `0x18..0x1f`: `20 18 27 00 00 00 00 00`
  - `0x20..0x27`: `00 00 00 00 00 00 00 00`
  - `0x28..0x2f`: `00 00 00 00 00 00 00 1a`
- **Live `charge_enable` (`5-0034`) `1→0→1` toggle + MT6375 ADC + `SC853x` (`i2c-3 @ 0x61`) + `/sys/class/leds/red` (`battery-charging` trigger) on `7.3.8-gb76e7b369464` (`uptime 247.40 s`):**
  - `chg_en=1` (initial): `status=Charging`, `charge_type=Fast`, `VBAT=4361000` µV, `IBAT=32000` µA, `cap=93%`, `temp=330`, `VBUS=5006000` µV, `IBUS=395000` µA, `led_red=1`, `SC853x` `0x03=0x03 0x0b=0x87 0x0c=0x00 0x0d=0x82 0x0e=0x01 0x0f=0x00`.
  - `chg_en=0`: `status=Not charging`, `charge_type=N/A`, `VBAT=4361000` µV, `IBAT=2000` µA, `VBUS=5037000` µV, `IBUS=465000` µA, `led_red=0`, `SC853x` unchanged (`0x03=0x03 0x0b=0x87`).
  - `chg_en=1` (restored): `status=Charging`, `charge_type=Fast`, `VBAT=4362000` µV, `IBAT=35000` µA, `VBUS=5031000` µV, `IBUS=472000` µA, `led_red=1`, `SC853x` unchanged (`0x03=0x03 0x0b=0x87`).
  - `/sys/class/leds/red` cleanly restored to `trigger=none`, `brightness=0`; `AW2013` (`3-0045`) NACKed (`-ENXIO`, confirmed unfitted on this SKU in `#38` post-soak verification; discrete `GPIO115` `/sys/class/leds/red` is the fitted indicator LED).
- **Closure (`#43` closed):** Both repo-side (DT + defconfig 0 warnings, `BATTERY.md` SC853x path & gap) and device-side (`/sys/class/power_supply/{battery,mt6375-usb,tcpm-source-psy-5-004e}`, `charge_enable` ADC transition, SC853x monitoring, LED trigger) acceptance met. Optional future enhancement: mainline SC853x driver + 9 V USB-PD PPS negotiation (`sink-pdos`) and unplugged discharging readout.

## Userspace UPower & `deck` Battery Indicator (`2026-12-15`, `7.3.8-g7d43ff9980fb`, `#62` CLOSED)

- **Root cause:** Kernel `/sys/class/power_supply/battery` reported live `CAPACITY=93`, `STATUS=Charging`, `VOLTAGE_NOW=4362000` µV, but the Debian rootfs lacked the `upower` package (`libupower-glib3` only, no `upowerd` / `org.freedesktop.UPower.service`), leaving `deck`'s `PhoshBatteryManager` (`UpClient` → `up_client_get_display_device()`) with no display device (`0%` / missing battery icon).
- **Fix (`7d43ff998`):** Installed Debian `upower` (`1.91.5-1+b1`) in the rootfs and reconciled `upower.service` enablement, `/etc/systemd/system/deck.service.d/30-upower.conf` (`Wants`/`After=upower.service`), and `/etc/dconf/db/local.d/10-kingkong11-battery` (`show-battery-percentage=true`) in [`kingkong-11-rootfs-sync`](kingkong-11-rootfs-sync).
- **Live cold-boot verification (`7.3.8-g7d43ff9980fb`):**
  - `upower.service` `active`, `org.freedesktop.UPower` owned on the system bus by `upowerd`.
  - `upower -i /org/freedesktop/UPower/devices/DisplayDevice`: `present: yes`, `percentage: 93%`, `state: charging`, `icon-name: battery-full-charging-symbolic`.
  - Live `charge_enable` (`5-0034`) `1 → 0 → 1` transition verified on UPower `DisplayDevice`: `charging` (`battery-full-charging-symbolic`) → `fully-charged` (`battery-full-charged-symbolic`) → `charging` (`battery-full-charging-symbolic`).
  - `deck` top panel renders live `93%` + charging icon ([screenshot](images/deck-battery-93pct-orientation-normal-2026-12-15.png)); `0` `on_battery_clicked` or UPower D-Bus errors in `journalctl -b`.

## Tethered 93% Charge-State Plateau Measurement & Root Cause (`2026-12-15`, `#65`)

Investigated owner report that `deck` stays stuck at `93%` while permanently tethered to the charger instead of reaching `100%`. Sampled `/sys/class/power_supply/battery/*`, `upower -i`, and direct MT6375 I2C registers (`5-0034`) across 5 timestamps spanning `7.3.8-gda4f8d1ad6cc` and `7.3.8-g41d57ff2d1a8` (18 min span):

| Sample (UTC) | Kernel | `capacity` | `voltage_now` | `current_now` | `CV` (`0x25`) | `IC_STAT` (`0x34`) | `status` / `charge_type` | `upower` DisplayDevice |
|---|---|---|---|---|---|---|---|---|
| `12:05` | `7.3.8-gda4f8d1ad6cc` | `93%` | `4.362 V` | `27 mA` | `4.35 V` (`0x2d`) | — | `Charging` / `Fast` | `charging`, `93%` |
| `12:08` | `7.3.8-gda4f8d1ad6cc` | `93%` | `4.362 V` | `30 mA` | `4.35 V` (`0x2d`) | `0x05` (`IEOC`) | `Charging` / `Fast` | `charging`, `93%` |
| `12:20` | `7.3.8-g41d57ff2d1a8` | `93%` | `4.361 V` | `25 mA` | `4.35 V` (`0x2d`) | — | `Charging` / `Fast` | `charging`, `93%` |
| `12:22` | `7.3.8-g41d57ff2d1a8` | `93%` | `4.361 V` | `25 mA` | `4.35 V` (`0x2d`) | `0x05` (`IEOC`) | `Charging` / `Fast` | `charging`, `93%` |
| `12:23` | `7.3.8-g41d57ff2d1a8` | `93%` | `4.361 V` | `22 mA` | `4.35 V` (`0x2d`) | `0x05` (`IEOC`) | `Charging` / `Fast` | `fully-charged`, `93%` |

- **Direct MT6375 register dump (`i2c-5 @ 0x34`, identical pre- and post-flash):** `0x20 (CHG_TOP1) = 0xb3` (`CHG_EN=1`), `0x22 (CHG_AICR) = 0x4e` (`2000 mA`), `0x25 (CHG_VCHG) = 0x2d` (`3900 + 45*10 = 4350 mV`), `0x26 (CHG_ICHG) = 0x28` (`2000 mA`), `0x34 (CHG_STAT0) = 0x05` (`MT6375_IC_STAT_IEOC`, CV taper / end-of-charge).
- **Root cause (real driver gap, NOT a `deck`/`upower` UI bug or gauge re-learn issue):**
  1. Preloader/LK leaves MT6375 `CHG_VCHG` (`0x25`) at the conservative `4.35 V` (`0x2d`) boot default; stock Android's charger driver raises `CHG_VCHG` to the KingKong 11 HV cell's rated `4.45 V` (`0x37`, `battery_cv = 4450000 µV`) under JEITA battery-NTC temperature supervision.
  2. `drivers/power/supply/mt6375-battery.c` only reads `CHG_VCHG` and never programs it. Consequently, the hardware buck charger genuinely terminates/floats the 4.45 V Li-Po cell at `~4.36 V` (`IC_STAT=IEOC`, `IBAT 22–30 mA`), which maps directly to `93%` on the calibrated 4.45 V OCV curve (`4314 mV = 90%`, `4376 mV = 95%`, `4432 mV = 100%`: `90 + (4361 - 4314)*5/62 = 93%`).
  3. Because `mt6375_bat_get_property()` checks `vbat_mv >= full_mv (4375 mV)` and `ibat_ma > 20 mA` rather than `IC_STAT == CHG_DONE`, transient dips of `IBAT` around `20 mA` flip `status` between `Charging` and `Not charging` (`upower` `charging` ↔ `fully-charged` at `93%`).
- **Tracked in `#65`:** Wiring battery-pack NTC temperature readout + JEITA-guarded `CHG_VCHG` (`4.45 V`) programming and `IC_STAT == CHG_DONE` full-state reporting in `mt6375-battery.c`.

## Pack-NTC Enumeration, JEITA-Guarded CV Programming & `CHG_DONE` Verification (`2026-12-15`, `7.3.8-g61a542f714e2`, `#65` OPEN)

### 1. Battery-Pack NTC Hardware Path (Measured on Silicon)

1. **PMU ADC (`i2c-5 @ 0x34`) channel enumeration (`ADC_CFG` `0xa0..0xa9` = `04 15 55 00 c0 00 00 00 00 00`, one-shot via `ADC_CFG3` `0xa6`):**
   - `ch 1` (`0xaa`): `CHGVIN` (`raw=805`, `5031 mV`, `6.25 mV/LSB`)
   - `ch 2` (`0xac`): `0` (unused)
   - `ch 3` (`0xae`): `VSYS` (`raw=3489`, `4361 mV`, `1.25 mV/LSB`)
   - `ch 4` (`0xb0`): `VBAT` (`raw=3489`, `4361 mV`, `1.25 mV/LSB`)
   - `ch 5` (`0xb2`): `IBUS` (`raw=131`, `327 mA`, `2.5 mA/LSB`)
   - `ch 6` (`0xb4`): `IBAT` (`raw=9`, `22 mA`, `2.5 mA/LSB`)
   - `ch 7` (`0xb6`): `0` (`PDVBUS` / unused)
   - `ch 8` (`0xb8`): `TEMPJC` (`raw=89`, `33 °C`, PMIC die temperature)
   - `ch 9` (`0xba`): `VREFTS` (`raw=1443`, `1804 mV`)
   - `ch 10` (`0xbc`): `TS` (`raw=1443`, `1804 mV == VREFTS` — PMU `TS` is pulled high to `VREFTS`, not wired to a pack NTC; `MT6363` `iio:device1` `in_temp2` `batt_temp` also reads raw `1`, unused on this board).
2. **Real pack NTC located on MT6375 HK2 AUXADC (`i2c-5 @ 0x64`):**
   - Stock FDT `/i2c@11b20000/mt6375@34/mtk_gauge` wires `bat_temp` and `vref` to `mt6375_auxadc` with `RBAT_PULL_UP_VOLT = 1840 mV` and default `RBAT_PULL_UP_R = 24000 Ω` (`10 kΩ @ 25 °C`, `B ≈ 3435 K` 21-point `-40..+60 °C` NTC curve).
   - Live silicon readback on `i2c-5 @ 0x64` (single-byte reads required because HK2 wraps bulk transfers on 16-byte boundaries):
     - Trigger `RQST0` (`0x38`) = `0x18` (`BIT(3)` `BATON` | `BIT(4)` `VREF`). `0x38` is write-to-trigger (reads `0x00` immediately while clearing `BIT(15)` `RDY` in `0x08`/`0x0a`); both `RDY` bits assert in `~1 ms`.
     - `0x08` `BATON` (12-bit LE, `2760 mV` FS): `0x82ed..0x82ee` (`rdy=1`, `raw=749..750`, **`504.7–505.4 mV`**).
     - `0x0a` `VREF` (12-bit LE, `2760 mV` FS): `0x8aa8` (`rdy=1`, `raw=2728`, **`1838.2 mV`**, matching FDT `1840 mV` to `0.1%`).
     - Ratiometric resistance: `R_ntc = 24000 * 750 / (2728 - 750) = 9100 Ω` → **`T_pack = 27.5–27.6 °C`** (vs PMIC die `TEMPJC = 33–35 °C`).

### 2. JEITA Policy & Register Encoding (`drivers/power/supply/mt6375-battery.c`)

- **`CHG_VCHG` (`0x25` `[6:0]`):** `CV_mV = 3900 + sel * 10` (`3900..4710 mV`; `0x2d` = `4350 mV`, `0x37` = `4450 mV`, `0x22` = `4240 mV`, `0x0e` = `4040 mV`). Writes are read-modify-write (preserving bit 7), clamped to `<= constant_charge_voltage_max`, skipped when `CHG_TOP1.CHG_EN == 0` or unchanged, and read back to confirm.
- **JEITA windows (from KingKong 11 stock `/charger` FDT `temp_t0..t4` & `jeita_temp_*_cv`, `2.0 °C` recovery hysteresis, PMIC die ceiling `85 °C`):**
  - Normal (`10.0..45.0 °C`, valid HK2 pack NTC, die `< 85 °C`): `4450 mV` (`0x37`).
  - Cool (`0.0..10.0 °C`) / Warm (`> 45.0 °C` or die `>= 85 °C`): `4240 mV` (`0x22`).
  - Cold (`< 0.0 °C`): `4040 mV` (`0x0e`).
  - Pack NTC read fault fallback: `4350 mV` (`0x2d`, never applies `4.45 V` without valid pack NTC).
- **Hardware termination (`CHG_EOC1` `0x28`):** enables `TE` (`BIT(1)`) after programming `CHG_VCHG` (`0x20 -> 0x22`, preserving `IEOC = 0x2` = `150 mA`), and reports `POWER_SUPPLY_STATUS_FULL` directly on `IC_STAT == MT6375_IC_STAT_CHG_DONE` (`0x07`).

### 3. Live Post-Flash Measurement (`7.3.8-g61a542f714e2`, `boot.img` SHA-256 `0b5715b0c7e4...`) & Remaining Gap

- **Proven live on silicon (`61a542f71`):**
  - `TE` enable: `mt6375-battery 5-0034: enabled MT6375 charge termination TE (0x28: 0x20->0x22, rb=0x22)`.
  - `JEITA normal` CV write & readback: at `16.477 s`, `T_pack = 27.5 °C` (`T_die = 35 °C`) programmed `CHG_VCHG 0x2d->0x37 (4450 mV, rb=0x37)`.
  - `CHG_DONE` full-status transition: `CHG_STAT0 (0x34) = 0x07` (`MT6375_IC_STAT_CHG_DONE`), `/sys/class/power_supply/battery/status = Full`, `charge_type = N/A`, `upower DisplayDevice` = `fully-charged`; `charge_enable` `1→0→1` cleanly flipped `Full → Not charging → Full`.
  - All `>= 120 s` boot-survival gates passed (`120.64 s` wlan0 / `127.28 s` usb0; `0` fatal kernel errors, `0` failed systemd units, `deck` `NRestarts=0`, PVR `OK`/`HWR=0`, `watchdog0` `active 60`, microSD SDR104 `/dev/mmcblk0p1` intact).
- **Exact remaining gap (keeping `#65` OPEN):**
  - `61a542f71` polled `HK2 0x38` (`RQST0`) for completion; live timing probe proved `0x38` reads back `0x00` immediately at `t = 0 ms` while `BATON`/`VREF` `RDY` (`BIT(15)`) is still `0`, asserting `RDY = 1` at `t = 1 ms` (`20/20` reads succeeded when polling `BIT(15)` after `2 ms`). Because `61a542f71` read before `RDY` asserted, it reverted safely to `JEITA fallback` (`CHG_VCHG 0x37->0x2d`, `4350 mV`, `rb=0x2d`), leaving the cell at `4.361 V` / `93%` (`CHG_STAT0 = 0x07`).
  - Follow-up fix committed in `d2649242c` (polls `BATON`/`VREF` `BIT(15)` `RDY` after `1.5–2.5 ms` per iteration and cycles `CHG_TOP1.CHG_EN` alongside `EOC_RST` when raising CV from `CHG_DONE`).

### 4. Live Post-Flash Verification of `d2649242c` (`2026-12-15`, `7.3.8-g3f07eb3d50d5`, `boot.img` SHA-256 `3eb6b314b1c5...`, `#65` OPEN + `#70` Filed)

Flashed `7.3.8-g3f07eb3d50d5` (commit `3f07eb3d5`, containing `d2649242c`; `LLVM=1 W=1` 0 warnings on `mt6375-battery.o`) to `boot_a` (`/dev/sdc30`, readback-verified, rollback baseline `0b5715b0c7e4...` saved locally):

- **Boot-time `dmesg` proof (`0` JEITA fallbacks across 47 min uptime):**
  - `13.302832 s`: `JEITA normal (T_pack=28.2 C, T_die=34 C): CHG_VCHG 0x2d->0x37 (4450 mV, rb=0x37)`
  - `13.308790 s`: `enabled MT6375 charge termination TE (0x28: 0x20->0x22, rb=0x22)`
  - `13.314624 s`: `MT6375 PMU (DEV_INFO=0x72): VBAT=4361 mV (93%) IBAT=25 mA VBUS=4993 mV CV=4450/4450 mV T_pack=28.2 C (HK2-NTC, BATON=497 mV VREF=1838 mV R=8900 ohm) T_die=34 C JEITA=normal ic_stat=0x5 chg_en=1`
- **New functional gap discovered on silicon (`#70` filed): `CHG_AICR` (`0x22`) 2.0 A bootloader default vs 1.5 A host USB-C OCP:**
  - Because `d2649242c` holds `CHG_VCHG = 0x37` (`4450 mV`), the MT6375 buck immediately begins actively charging the 9,998 mAh cell above `4.361 V`. Preloader/LK leaves `CHG_AICR` (`0x22`) = `0x4e` (`2000 mA`), which exceeds the tethered host USB-C port's `1.5 A` (`Rp-1.5A`, `tcpm-source-psy-5-004e` `CURRENT_MAX = 1500000` µA) current rating.
  - `/sys/kernel/debug/usb/tcpm-5-004e/log` recorded `VBUS on -> SNK_READY (1500 mA)` followed `~145 ms` later by `VBUS off -> SNK_UNATTACHED` repeating every `~1.3 s`, blocking `usb0` enumeration until `CHG_AICR` (`0x22`) was lowered via `i2c-5 @ 0x34` to `0x26` (`1000 mA`) and then `0x32` (`1300 mA`). Once capped within `1.5 A`, VBUS locked stably (`4.768–4.862 V`), `usb0` enumerated and held SSH cleanly for 45+ min, and charging proceeded without interruption. Tracked in `#70`.
- **7-sample tethered charge telemetry (`13:31:50Z`–`14:15:41Z`, `43.9 min` sampling span / `47.0 min` uptime; `CHG_TOP1 0x20=0xb3`, `CHG_ICHG 0x26=0x28`, `CHG_EOC1 0x28=0x22`, `CHG_VCHG 0x25=0x37` persisting `0` reversions across all samples):**

| Sample (UTC) | Uptime | `CHG_VCHG` (`0x25`) | `CHG_AICR` (`0x22`) | `CHG_STAT0` (`0x34`) | `VBAT` | `IBAT` | `VBUS` / `IBUS` | `T_pack` (`R_ntc`) | `T_die` | `capacity` / `status` | `upower` DisplayDevice |
|---|---|---|---|---|---|---|---|---|---|---|---|
| `13:31:50Z` | `164.9 s` | `0x37` (`4450 mV`) | `0x26` (`1000 mA`) | `0x04` (`FAST`) | `4.388 V` | `+375 mA` | `4.862 V` / `947 mA` | `28.2 °C` (`8922 Ω`) | `36 °C` | `96%` / `Charging` | `charging`, `96%` |
| `13:33:30Z` | `264.5 s` | `0x37` (`4450 mV`) | `0x32` (`1300 mA`) | `0x04` (`FAST`) | `4.412 V` | `+835 mA` | `4.768 V` / `1220 mA` | `28.3 °C` (`8872 Ω`) | `37 °C` | `98%` / `Charging` | `charging`, `98%` |
| `13:40:23Z` | `677.3 s` | `0x37` (`4450 mV`) | `0x32` (`1300 mA`) | `0x04` (`FAST`) | `4.426 V` | `+860 mA` | `4.768 V` / `1217 mA` | `28.9 °C` (`8659 Ω`) | `38 °C` | `99%` / `Charging` | `charging`, `100%` |
| `13:48:37Z` | `1171.3 s` | `0x37` (`4450 mV`) | `0x32` (`1300 mA`) | `0x04` (`FAST`) | `4.453 V` | `+1027 mA` | `4.768 V` / `1220 mA` | `29.1 °C` (`8610 Ω`) | `38 °C` | `100%` / `Charging` | `charging`, `100%` |
| `13:56:49Z` | `1664.1 s` | `0x37` (`4450 mV`) | `0x32` (`1300 mA`) | `0x04` (`FAST`) | `4.453 V` | `+702 mA` | `4.768 V` / `1220 mA` | `29.2 °C` (`8577 Ω`) | `39 °C` | `100%` / `Charging` | `charging`, `100%` |
| `14:05:10Z` | `2165.1 s` | `0x37` (`4450 mV`) | `0x32` (`1300 mA`) | `0x04` (`FAST`) | `4.461 V` | `+695 mA` | `4.768 V` / `1140 mA` | `29.7 °C` (`8400 Ω`) | `39 °C` | `100%` / `Charging` | `charging`, `100%` |
| `14:15:41Z` | `2795.7 s` | `0x37` (`4450 mV`) | `0x32` (`1300 mA`) | `0x04` (`FAST`) | `4.462 V` | `+590 mA` | `4.850 V` / `1102 mA` | `30.2 °C` (`8256 Ω`) | `39 °C` | `100%` / `Charging` | `charging`, `100%` |

  *(Follow-up gate check at `14:16:07Z`, `2821.3 s`: `VBAT = 4.461 V`, `IBAT = +585 mA`, `capacity = 100%`, `constant_charge_voltage = 4450000` µV, `temp = 302`.)*
- **Exact remaining gap keeping `#65` OPEN (at `3f07eb3d5`):**
  1. `d2649242c`'s HK2 `RDY` polling fix is **100% proven on silicon**: `CHG_VCHG = 0x37` (`4450 mV`) persisted across `47 min` with `0` reversions, `T_pack` tracked cleanly (`28.2 → 30.2 °C`), and the cell reached `4.453–4.462 V` and `capacity = 100%` entering true CV taper (`IBUS 1220 → 1102 mA`, `IBAT 1027 → 585 mA`).
  2. Two items remained at `3f07eb3d5`: exponential CV taper down to `IEOC = 150 mA` (`CHG_DONE`) and `#70` (`CHG_AICR` sync with `tcpm-source-psy`). Both are resolved below in `ba69b76e4`.

### 5. Live Post-Flash Verification of `ba69b76e4` (`2026-12-15`, `7.3.8-gba69b76e423f`, `boot.img` SHA-256 `0166e6f2c78a...`, `#70` & `#65` CLOSED, `#69` OPEN for physical unplug)

Implemented `CHG_AICR` TCPM source sync (`#70`) and charger-state-machine capacity stability (`#69`) in `drivers/power/supply/mt6375-battery.c` (commit `ba69b76e4`, `LLVM=1 W=1` 0 warnings on `mt6375-battery.o`), backed up `boot_a` (`7.3.8-g3f07eb3d50d5`, SHA-256 `3eb6b314b1c5...`), and flashed `boot_a` once via `kingkong-11-kernel-update --slot a`:

- **`#69` Fuel-gauge I2C probe (`i2c-5 @ 0x1a`, MT6375 BM/FGADC bank):**
  - **Result: ACK.** `0x1a` responds on `i2c-5` with structured internal PMIC registers (`0x00=0x00`, `0x01=0x5f`, `0x02=0x00`, `0x03=0x12`, `0x07=0x0b`, `0x08=0x1b`, `0x09=0x24`, `0x0a=0x02`, `0x0b=0x20`, `0x5d..0x60=8f 07 33 03`, `0xf6=8f 07`; cross-checked against `0x34=0x72`, `0x4e=0xcf`, `0x64=0x00`).
  - Hardware is the internal MT6375 BM/FGADC register bank (`mt6375@34/mtk_gauge` in stock FDT, not a separate I2C chip `5-001a`). Because no mainline MT6375 BM driver exists in `v7.3.8` and stock Android requires proprietary MediaTek GM30 + NVRAM calibration blobs (excluded by policy), no DT node is instantiated.
- **`#70` `CHG_AICR` TCPM source sync & OCP-bounce-free cold boot (CLOSED):**
  - Cold-boot `dmesg` (`0` manual I2C writes, `usb0` SSH live by `uptime 20.50 s`, `wlan0` SSH live by `40.65 s`):
    - `13.282603 s`: `CHG_AICR (boot-default): 0x4e->0x12 (500 mA, src=0 mA, rb=0x12)` (clamped Preloader's `2000 mA` before raising `CHG_VCHG`).
    - `13.311693 s`: `JEITA normal (T_pack=30.9 C, T_die=37 C): CHG_VCHG 0x2d->0x37 (4450 mV, rb=0x37)`.
    - `13.323618 s`: `enabled MT6375 charge termination TE (0x28: 0x20->0x22, rb=0x22)`.
    - `14.496737 s` (`tcpm-5-004e/log`): `Setting voltage/current limit 5000 mV 1500 mA` → `SNK_DISCOVERY -> SNK_READY`.
    - `14.497101 s`: `CHG_AICR (tcpm-sync): 0x12->0x32 (1300 mA, src=1500 mA, rb=0x32)` (`0.36 ms` after `SNK_READY`).
  - **`tcpm-5-004e/log`:** **0** `SNK_READY -> VBUS off` OCP bounces across the entire cold boot through `178.44 s` uptime (`33` lines initial attach → `SNK_READY`, `0` subsequent lines).
  - **Writable `input_current_limit` clamping verified live:** `initial = 1300000 (0x32)` → write `1000000` → `1000000 (0x26)` → write `2000000` → clamped to `1300000 (0x32)` (never exceeds `1500 mA` source) → write `0` → `1300000 (0x32)`.
- **`#65` Tethered `4.45 V` → `CHG_DONE` (`Full`) / `upower fully-charged` verification (CLOSED):**
  - Cold-boot steady-state (`uptime 20.50 s` – `69.30 s`):
    - Direct MT6375 PMU readback (`i2c-5 @ 0x34`, `uptime 40.65 s`): `0x20=0xb3` (`CHG_EN=1`), `0x22=0x32` (`1300 mA`), `0x25=0x37` (`4450 mV`), `0x26=0x28` (`2000 mA`), `0x28=0x22` (`TE=1`), **`0x34 (CHG_STAT0) = 0x07` (`MT6375_IC_STAT_CHG_DONE`)**.
    - `/sys/class/power_supply/battery`: **`status=Full`**, `charge_type=N/A`, **`capacity=100`**, **`voltage_now=4440000–4441000` µV (`4.440–4.441 V`)**, `current_now=0–2000` µA (`0–2 mA`), `constant_charge_voltage=4450000` µV, `temp=308` (`30.8 °C` HK2 pack NTC).
    - `upower -i /org/freedesktop/UPower/devices/DisplayDevice`: `present: yes`, **`state: fully-charged`**, **`percentage: 100%`**, `icon-name: 'battery-full-charged-symbolic'`.
- **`#69` Capacity stability & load-transition hold (KEPT OPEN for physical cable unplug):**
  - `charge_enable` `1 → 0` hold verified across `40.7 s` (`uptime 69.35 s → 110.05 s`): `status` immediately switched `Full → Not charging`, **`capacity` held `100%` (`0%` drop)** across the entire `40.7 s` window (`VBAT=4.441 V`, `IBAT=2 mA`); restoring `charge_enable = 1` smoothly returned `status=Charging` at `100%` (`VBAT=4.462 V`, `IBAT=472→337 mA`).
  - Remaining gap for `#69`: physical USB-C cable unplug confirmation (`online 1→0`, `status=Discharging`, `capacity` within `±1%` for `>= 30 s` over WLAN SSH — requires owner physical action).

### 6. Post-Reboot `99% -> 100%` CV-Taper Investigation & Steady-State Reproduction (`2026-12-16`, `7.3.8-gbaaaa3604772`, `#69` OPEN)

Investigated owner feedback on `7.3.8-gbaaaa3604772` (booted `2026-12-16 13:13:36 CET`, `0` reboots) reporting `99%` after prolonged connection and the charging icon disappearing while staying at `99%` on unplug (no timed 30 s unplug log recorded), plus an earlier single sample (`~13:20 CET`) showing `capacity=99`, `status=Charging`, `voltage_now=4461000 µV`, `current_now=192000 µA`, `temp=295` (`29.5 °C`).

- **Boot `dmesg` & TCPM attach/detach timeline (`2026-12-16`):**
  - `13:13:57 CET`: `CHG_AICR (boot-default): 0x4e->0x12 (500 mA, rb=0x12)`, `JEITA normal (T_pack=29.0 C, T_die=35 C): CHG_VCHG 0x2d->0x37 (4450 mV, rb=0x37)`, `enabled MT6375 charge termination TE (0x28: 0x20->0x22, rb=0x22)`, initial probe `VBAT=4416 mV (98%) IBAT=0 mA VBUS=5118 mV CV=4450/4450 mV ic_stat=0x5 chg_en=1`.
  - `13:13:58 CET`: `CHG_AICR (tcpm-sync): 0x12->0x6e (2800 mA, src=3000 mA, rb=0x6e)`.
  - `13:17:00–13:17:37` and `13:18:18–13:18:51 CET`: `/sys/kernel/debug/usb/tcpm-5-004e/log` and `dmesg` recorded two physical detach/reattach cycles (`SNK_READY -> SNK_UNATTACHED -> SNK_READY`, `5000 mV / 3000 mA`, `CHG_AICR` `0x6e -> 0x12 -> 0x6e`).
- **Interpretation of the `13:20 CET` `99%` / `Charging` sample (truthful CV taper, not a stuck indicator):**
  - At `~13:20 CET` (`~70 s` after the `13:18:51` replug), `current_now = 192 mA` was still above the MT6375 hardware end-of-charge termination threshold (`IEOC = 150 mA` in `CHG_EOC1` `0x28`). The cell was still genuinely tapering in the `4.45 V` CV phase after boot raised `CHG_VCHG` from `4.35 V` to `4.45 V`.
  - By driver design (`drivers/power/supply/mt6375-battery.c`), `status` remains `Charging` and `capacity` is intentionally capped at `<= 99%` until `IC_STAT == MT6375_IC_STAT_CHG_DONE (0x07)` and `IBAT <= 200 mA`.
- **Historical `99% -> 100%` transition record (not observed live in this session):**
  - Persisted `upowerd` history (`/var/lib/upower/history-charge-generic_id.dat` and `history-voltage-generic_id.dat`, plus `DisplayDevice` `updated` timestamp) records `charging` at `4.461–4.462 V` from `13:18:52` through `13:24:59 CET`, then **`100.000%`**, **`fully-charged`**, and **`4.452 V`** at **`13:25:04 CET`** (`~5 min` after the `13:20` `192 mA` sample; the `~9 mV` drop from `4.461 V` to `4.452 V` matches buck termination cutting off charge current).
  - Limitation: the `13:25:04 CET` timestamp is `upowerd`'s persisted userspace record from earlier in this boot, not a direct kernel sysfs or register trace captured live during the transition.
- **Live bounded steady-state reproduction (`13:50:52` – `13:51:41 CET`, `uptime 2255.31 – 2285.49 s`, 6 samples @ 6 s intervals over `30.18 s`, plus `upower --dump` at `13:50:37`):**
  - Reproduces and independently verifies the `13:49` steady-state sample (`capacity=100`, `status=Full`, `4.451 V`, `0 mA`):
  - `/sys/class/power_supply/battery` (all `6/6` samples): `status=Full`, `charge_type=N/A`, `capacity=100`, `voltage_now=4451000` µV (`4.451 V`), `current_now=0–2000` µA (`0–2 mA`, `2.5 mA/LSB` ADC floor: `2000, 0, 2000, 0, 2000, 2000` µA), `constant_charge_voltage=4450000` µV, `constant_charge_current=2000000` µA, `temp=279` (`27.9 °C` HK2 pack NTC; `thermal_zone21=27.9 °C`, SoC/CPU/GPU thermal zones `32.5–34.7 °C`), `online=1`, `present=1`, `health=Good`.
  - `/sys/class/power_supply/mt6375-usb`: `online=1`, `voltage_now=5050000–5075000` µV, `current_now=250000–355000` µA (system/idle draw), `input_current_limit=2800000` µA (`CHG_AICR 0x6e`).
  - `/sys/class/power_supply/tcpm-source-psy-5-004e` & `/sys/class/typec/port0`: `online=1`, `usb_type=[C]` (`pd-disable` active), `voltage_now=5000000` µV, `current_max=3000000` µA, `power_role=source [sink]`, `power_operation_mode=3.0A`, `data_role=host [device]`, `orientation=reverse` (`usb0` `NO-CARRIER` — connected to a 3.0 A Type-C supply, not a USB host).
  - `/sys/bus/i2c/devices/5-0034/charge_enable=1`; `upower`: `battery_battery` (`13:50:37`) and `DisplayDevice` (`13:25:04`) both report `state=fully-charged`, `percentage=100%`, `voltage=4.451 V`, `temperature=27.8 °C`.
- **Readback & SoC-interpretation limitations (kept `#69` OPEN):**
  - Direct runtime raw I2C readback of MT6375 `0x34` (`CHG_STAT0`, `CHG_EOC1`, `CHG_TOP1`) was not performed because probing a live I2C bus is restricted in this verification pass; only boot `dmesg` register readbacks (`CHG_VCHG rb=0x37`, `CHG_EOC1 rb=0x22`, `CHG_AICR rb=0x6e`) and read-only sysfs are directly observed. By `mt6375-battery.c` (`mt6375_bat_status_from_state()`), `status=Full` + `charge_type=N/A` + `online=1` + `charge_enable=1` + `current_now=0–2 mA` is only returned when `ic_stat == MT6375_IC_STAT_CHG_DONE (0x07)` and `IBAT <= 200 mA`.
  - Without a bound coulomb-counter fuel gauge, `capacity=100%` / `Full` reflects hardware `CHG_DONE` termination at the `4.45 V` CV setpoint (`4.451 V`, `0–2 mA`), not a coulomb-counted Ah state-of-charge measurement.
  - Physical cable-unplug verification with timed `>= 30 s` sysfs readings (`online 1->0`, `status=Discharging`, `capacity` within `±1%`) still requires the owner (do not unplug in a way that disconnects the sole control channel; use WLAN SSH per `OWNER-VERIFICATION-RUNBOOK.md` §5).

### 7. Capacity State-Machine Review & Isolated KUnit Suite (`2026-12-16`, `1e5112f54`, `#69` OPEN)

Reviewed `drivers/power/supply/mt6375-battery.c` (state-machine logic unchanged since `ba69b76e4`, matching the `7.3.8-gbaaaa3604772` kernel on the device). **Conclusion (normal cell voltage `vbat_mv > MT6375_CAP_CRIT_VBAT_MV = 3450 mV`, or `<= 0 mV` unavailable ADC): no race, stale-timestamp, or missing-reset defect was found in the normal hold/slew paths that can produce a `> 1%` capacity jump within 30 s after cable unplug or `CHG_EN` off.**

**Intentional critical-voltage safety exception (`0 < vbat_mv <= 3450 mV`):** When `status` is `DISCHARGING` or `NOT_CHARGING`, `0 < b->vbat_mv <= MT6375_CAP_CRIT_VBAT_MV` (`3450 mV`), and `target_cap < b->cap_pct`, `mt6375_update_capacity_at()` intentionally bypasses `cap_hold_until` and the `-1% / 60 s` slew and drops `b->cap_pct` immediately to `target_cap` (so a drop `> 1%` within `30 s` is intentional at critical low battery voltage). This review and KUnit suite exercise driver logic only and are **not** physical proof on silicon.

#### Isolated KUnit Test Suite, Bounded `arm64` Compile Check & Host Harness (`kingkong-11` / `aarch64`)

- **Test design (`drivers/power/supply/Kconfig`, `drivers/power/supply/mt6375-battery.c`, `drivers/power/supply/mt6375-battery-test.c`):**
  - `mt6375_update_capacity_locked()` was narrowed to call `mt6375_update_capacity_at(struct mt6375_battery *b, unsigned long now)` with `jiffies` (preserving identical runtime behavior), without mocking I2C/ADC or adding live-device hooks and without modifying `arch/arm64/configs/omnipha_mt6855_defconfig`.
  - Under `CONFIG_BATTERY_MT6375_KUNIT_TEST` (`depends on BATTERY_MT6375 && KUNIT=y`), `mt6375-battery.c` `#include`s `mt6375-battery-test.c` (`9` KUnit cases in `mt6375_battery_test_suite`, `scripts/checkpatch.pl --no-tree -f`: `0` errors, `0` warnings): initial state (`FULL`, `CHARGING` clamp `<= 99%`, `DISCHARGING`, `NOT_CHARGING`), `FULL`/charging `+1% / 30 s` slew & `CHG_DONE` `<= 200 mA` taper guard, unplug hold at `1 s`/`30 s`/`<60 s` + expiry at `60 s` + `-1% / 60 s` slew, `CHG_EN` off hold + re-arm on subsequent unplug, no upward jump off-charger, stale `cap_last_jiffies` before `online` flips (direct unplug and VBUS decay edge case), `ULONG_MAX -> 0` `jiffies` wraparound & `cap_hold_until == 0UL` edge case, `0 mV`/`-50 mV` unavailable VBAT (no safety bypass), and the intentional `<= 3450 mV` critical-voltage bypass (`3451 mV` held vs `<= 3450 mV` immediate drop when off-charger).
  - **Out of unit-test scope:** Real kernel suspend/resume `jiffies`-freeze semantics are explicitly left out of the KUnit suite because tests pass synthetic `now` timestamps to `mt6375_update_capacity_at()`.
- **Bounded `arm64` KUnit compile check (`2026-12-16 20:36 CET`, `2617ecbaf`, isolated `out/kunit/.config`):**
  - Verified memory headroom (`MemAvailable=13267 MiB >= 6144 MiB`) and compiled only the single object target against `out/kunit/.config` (`CONFIG_ARM64=y`, `CONFIG_CC_IS_CLANG=y`, `CONFIG_HZ=250`, `CONFIG_KUNIT=y`, `CONFIG_BATTERY_MT6375=y`, `CONFIG_BATTERY_MT6375_KUNIT_TEST=y`; `omnipha_mt6855_defconfig` untouched):
    - Command: `KCONFIG_CONFIG=/home/user/github_repos/linux-mediatek-mt6855/out/kunit/.config timeout 240 make -j2 O=out/kunit ARCH=arm64 LLVM=1 drivers/power/supply/mt6375-battery.o </dev/null`
    - Result: `rc=0` in `32 s` (`0` errors), producing `out/kunit/drivers/power/supply/mt6375-battery.o` (`441,616 B`). `llvm-nm out/kunit/drivers/power/supply/mt6375-battery.o` confirms `mt6375_battery_test_suite`, `mt6375_battery_test_cases`, and all `9` `mt6375_test_*` symbols were compiled into the `arm64` kernel object.
- **Host-side KUnit execution harness (`Documentation/kingkong-11/tests/`, `2026-12-16`, extracted/shimmed logic — NOT hardware proof):**
  - Because native in-kernel KUnit execution is blocked on this `aarch64` host (see below), added [mt6375_kunit_runner.c](tests/mt6375_kunit_runner.c), minimal kernel/KUnit header shims ([tests/mt6375_kunit_shims/](tests/mt6375_kunit_shims/)), and [test_mt6375_battery_kunit.py](tests/test_mt6375_battery_kunit.py). The harness compiles `drivers/power/supply/mt6375-battery.c` directly with `-DCONFIG_BATTERY_MT6375_KUNIT_TEST=1` (including `mt6375-battery-test.c` verbatim, `HZ=250`, zero driver changes and zero reimplementation) and executes all `9` KUnit cases in userspace.
  - Commands & results:
    - `clang -O2 -Wall -Werror=implicit-function-declaration -DCONFIG_BATTERY_MT6375_KUNIT_TEST=1 -IDocumentation/kingkong-11/tests/mt6375_kunit_shims drivers/power/supply/mt6375-battery.c Documentation/kingkong-11/tests/mt6375_kunit_runner.c -o "$tmpdir/mt6375_kunit" && "$tmpdir/mt6375_kunit"`: `rc=0` (`0` warnings), `Totals: suites=1 cases=9 assertions=117 failures=0`.
    - `gcc -O2 -Wall -Werror=implicit-function-declaration -DCONFIG_BATTERY_MT6375_KUNIT_TEST=1 -IDocumentation/kingkong-11/tests/mt6375_kunit_shims drivers/power/supply/mt6375-battery.c Documentation/kingkong-11/tests/mt6375_kunit_runner.c -o "$tmpdir/mt6375_kunit_gcc" && "$tmpdir/mt6375_kunit_gcc"`: `rc=0` (`0` warnings), `Totals: suites=1 cases=9 assertions=117 failures=0`.
    - `python3 -B -m unittest discover -s Documentation/kingkong-11/tests -p 'test_*.py' -v`: `22/22` tests passed (`9/9` in-tree KUnit cases + `1` negative KUnit failure-detection check in `test_mt6375_battery_kunit.py`, plus `12` existing `#76`/`#79` tests).
  - **Scope warning:** The host harness executes extracted/shimmed state-machine logic in userspace (`CONFIG_HZ=250`) and is **not** physical hardware proof on MT6375 silicon or a substitute for booting a KUnit-enabled kernel.
- **Concrete native in-kernel KUnit execution blocker on this `aarch64` host (`7.3.8-gbaaaa3604772`):** Full kernel KUnit execution (`kunit.py` / QEMU / live kernel KUnit) still cannot run here:
  1. **No `arm64` UML support:** User-Mode Linux (`ARCH=um`) in Linux `v7.3.8` only supports `x86` (`arch/x86/um`); `arch/arm64/Makefile.um` does not exist.
  2. **No `x86_64` UML cross-exec capability:** No `x86_64` cross-sysroot/libc (`/usr/include/x86_64-linux-gnu` has only `asm/`) or `x86_64` userspace emulator (`qemu-x86_64`, `box64`, `binfmt_misc`) is present on this `aarch64` host.
  3. **No QEMU / KVM on host:** Neither `qemu-system-aarch64` nor `qemu-system-x86_64` is installed, `/dev/kvm` is absent, and device package/configuration changes are disallowed.
  4. **Live kernel KUnit disabled:** `# CONFIG_KUNIT is not set` in `omnipha_mt6855_defconfig` / `out/.config`, `CONFIG_BATTERY_MT6375=y` is built-in, and defconfig edits, driver loads, flashing, and reboots are disallowed.
  - Native kernel KUnit execution on an `x86_64` UML or QEMU-equipped host remains: `./tools/testing/kunit/kunit.py run --kconfig_add CONFIG_I2C=y --kconfig_add CONFIG_POWER_SUPPLY=y --kconfig_add CONFIG_BATTERY_MT6375=y --kconfig_add CONFIG_BATTERY_MT6375_KUNIT_TEST=y --arch=um` (or `--arch=arm64`).

#### Reviewed Capacity-Hold & State-Machine Trace Table (`drivers/power/supply/mt6375-battery.c`)

Every assignment to `b->cap_pct` after `b->cap_valid` becomes `true` is bounded to: `= 100` (`FULL`), `++` (`CHARGING`, max `+1% / 30 s`), `= target_cap` (`0 < vbat_mv <= 3450 mV` critical-voltage safety bypass when `DISCHARGING`/`NOT_CHARGING` and `target_cap < b->cap_pct`), or `--` (`DISCHARGING`/`NOT_CHARGING`, max `-1% / 60 s` after `cap_hold_until` expires).

| Path / Scenario | Code Path & Guards (`mt6375-battery.c`) | State & Timestamp Behaviour (first `30 s` & expiry) | Max Drop `<= 30 s` (normal `vbat_mv > 3450 mV` / invalid `<= 0 mV`) |
|---|---|---|---|
| **Cable unplug from `Full` (`100%`) or `Charging` (`<= 99%`) with OCV sag** | `mt6375_psy_notifier` / `mt6375_external_power_changed` → `aicr_work` → `mt6375_sync_tcpm_source(b, true)` → `mt6375_sample_locked(b, true)` → `mt6375_update_capacity_locked(b)` → `mt6375_update_capacity_at(b, jiffies)` | `online` (`vbus_mv > 4000`) flips `true → false`; `mt6375_bat_status_from_state()` returns `DISCHARGING` immediately on `!online` (L753). `b->was_online && !online` (L803) sets `b->cap_hold_until = now + msecs_to_jiffies(60000)` and `b->cap_last_jiffies = now` (L805–L807). Under normal voltage (`vbat_mv > 3450 mV` or `<= 0 mV`), `time_before(now, b->cap_hold_until)` (L848) returns early before any OCV-based decrement for `60 s`, even if `vbat_mv` sags from `4.45 V` (`100%`) to `4.35 V` (`92%`). | **`0%`** (safety drop to `target_cap` if `0 < vbat_mv <= 3450 mV`) |
| **Unplug during brief VBUS capacitor decay (`4000 < vbus_mv < VBAT`, `IC_STAT = SLEEP`/`VBUS_RDY`)** | `aicr_work` runs on TCPM `SNK_UNATTACHED` before `CHGVIN` decays below `4000 mV` | `online` is momentarily `true` and `chg_en == 1` while `IC_STAT` (`0`/`1`) yields `status = NOT_CHARGING`, so neither `L803` nor `L804` arms `cap_hold_until` yet. If prior state was `FULL`, `cap_last_jiffies` was refreshed on the last sample (`<= 30 s` old via `monitor_work`, L816), so `L855` (`60 s`) is false (`0%`). If prior state was `CHARGING` steady at e.g. `99%` for `>= 60 s`, `cap_last_jiffies` was not refreshed while holding `99%`, so `L857` executes `b->cap_pct--` (`-1%`) once and sets `b->cap_last_jiffies = now` (L858), locking out any further drop for `60 s`; once `vbus_mv <= 4000`, `L803` arms the `60 s` hold. | **`0%` (from `Full`) / at most `-1%` (never `> 1%` above `3450 mV`)** |
| **`CHG_EN` off (`charge_enable 1 → 0`) while tethered (`online == true`)** | `charge_enable_store()` (L1336) writes `CHG_TOP1` bit 0 = `0`, sets `b->chg_en = 0`, calls `mt6375_sample_locked(b, true)` | `online && b->prev_chg_en > 0 && b->chg_en == 0` (L804) sets `cap_hold_until = now + 60 s` and `cap_last_jiffies = now`. `status = NOT_CHARGING`; capacity holds for `60 s` under normal voltage (confirmed live for `40.7 s` in `ba69b76e4`). A subsequent cable unplug (`online: true → false`) re-arms `L803` for another `60 s`. | **`0%`** (safety drop to `target_cap` if `0 < vbat_mv <= 3450 mV`) |
| **`CHG_DONE` taper guard (`MT6375_EOC_CURRENT_MAX_MA = 200`)** | `mt6375_bat_status_from_state()` (L757–L761) | `FULL` (`cap_pct = 100`, L813–L818) requires `online && chg_en > 0 && ic_stat == MT6375_IC_STAT_CHG_DONE (7) && ibat_ma <= 200`. If `ic_stat == 7` with `ibat_ma > 200 mA`, `status` stays `CHARGING` (`cap_pct <= 99%`). Note: `mt6375_adc_scaled()` reads `IBAT` as unsigned `u16`; on `!online`, L753 returns `DISCHARGING` before checking `ibat_ma`, and on `CHG_DONE` with `VBUS` present, `IBAT` is `0–2 mA`. Even if `status` transitions `FULL → CHARGING`, L828 only increments (`target_cap > b->cap_pct`), never stepping down from `100%`. | **`0%` (no false `Full` / no downward step)** |
| **Hold timer expiry (`t >= 60 s`) & `jiffies` wraparound** | L847–L859; `CONFIG_HZ=250`, 64-bit `unsigned long jiffies` | At `t = t0 + 60 s`, `time_before(now, cap_hold_until)` becomes `false`, clearing `cap_hold_until = 0` (L850). Because `cap_last_jiffies = t0` (L807), `L855` allows at most one `b->cap_pct--` (`-1%`) at `t = 60 s` and resets `b->cap_last_jiffies = now`, locking out the next `-1%` step until `t = 120 s`. Even if `cap_hold_until` wraps to `0UL`, `cap_last_jiffies = now` still enforces the `60 s` lockout before the first `-1%` step. | **`0%` in `0..59 s`; `-1%` at `60 s`, then `-1% / 60 s`** |
| **Critical low-battery bypass (`0 < VBAT <= 3450 mV`)** | L838–L845 (`MT6375_CAP_CRIT_VBAT_MV = 3450`) | Intentional low-battery safety bypass: if `0 < b->vbat_mv <= 3450 mV` while `DISCHARGING`/`NOT_CHARGING` and `target_cap < b->cap_pct`, `cap_pct` drops immediately to `target_cap` (`0–1%` on the 4.45 V HV OCV table) and clears `cap_hold_until`. Does not fire on `CHARGING`, normal cells (`> 3450 mV`), or `<= 0 mV` unavailable/negative ADC readings. | **Intentional safety bypass (`> 1%` drop allowed at `0 < vbat_mv <= 3450 mV`)** |
| **Concurrency (`aicr_work`, `monitor_work`, `sysfs`, `charge_enable`)** | `mutex_lock(&b->lock)` around all `mt6375_sample_locked()` and `b->cap_*` / `b->was_online` / `b->prev_chg_en` accesses (L971, L1043, L1085, L1247, L1352, L1559) | All capacity state transitions and `mt6375_update_capacity_locked()` calls are serialized by `b->lock`. `aicr_work`, `monitor_work`, `charge_enable_store()`, and `probe()` call `mt6375_sample_locked(b, true)` (`force = true`), bypassing the `1 s` (`HZ`) `last_update` read cache (L873). | **`0%` race risk** |
| **Probe & removal (`mt6375_battery_probe`, `mt6375_cleanup_work`)** | L1465–L1585, L1067–L1074 | `probe()` initializes `cap_valid = false`, `cap_hold_until = 0`, `ic_stat = -1` and runs `mt6375_sample_locked(b, true)` under `b->lock`, setting `cap_valid = true`, `was_online`, and `prev_chg_en`. Removal uses `devm_add_action_or_reset(dev, mt6375_cleanup_work, b)` to unregister `psy_nb` and cancel `aicr_work` and `monitor_work` (minor `devm` note: `bat_psy` unregisters after `cleanup_work`, benign for built-in `CONFIG_BATTERY_MT6375=y`). | **`0%` (probe init only)** |
| **Suspend / resume (out of KUnit scope)** | `mt6375_battery_driver` (L1600–L1608, no `.pm` ops); `jiffies` timebase | `jiffies` freezes during system suspend, so neither `cap_hold_until` nor `cap_last_jiffies` can advance or expire prematurely across suspend/resume. If unplugged while suspended, `was_online` (`true`) vs post-wake `online` (`false`) arms the `60 s` hold on the first wake sample (`aicr_work`/`monitor_work`/`get_property`). *(Static inspection only — not exercised by KUnit.)* | **`0%` (holds `>= 60 s` awake time)** |
| **I2C / ADC read failure during unplug** | L879–L912; `mt6375_adc_raw()` (L424–L449) | On negative I2C/ADC return, `b->vbat_mv`, `b->vbus_mv`, `b->ibat_ma`, `b->chg_en`, and `b->ic_stat` keep their previous valid values rather than corrupting state. (Note: `mt6375_adc_raw()` reads `res_reg` after 50 poll iterations without returning `-ETIMEDOUT`, though on silicon one-shot ADC clears within `~1 ms`.) | **`0%`** |

- **Bounded Read-Only Unplug Logger & Synthetic Tests (`Documentation/kingkong-11/tests/`, `2026-12-16`, `#69` OPEN — NO physical unplug run):**
  - Added [battery_unplug_logger.py](tests/battery_unplug_logger.py) (Python stdlib only, reads only `/sys/class/power_supply/battery/{capacity,status,voltage_now,current_now}` with `O_RDONLY`, records monotonic and UTC wall-clock timestamps, bounded by `--duration` default `90 s`, `--interval` default `1 s`, and `--timeout` default `duration + 15 s`). Identifies the pre-unplug baseline, first transition to `Discharging`, capacity at `30 s` and `60 s` post-transition, and largest downward step within those windows; exits non-zero (`1`) with an explicit message if no transition occurs, and prints a concise summary plus a `JSON_SUMMARY=` line. Updated [OWNER-VERIFICATION-RUNBOOK.md §5](OWNER-VERIFICATION-RUNBOOK.md#5-69--cable-unplug-capacity-hold-2-min-optional-confirmation) with the logger command and exact pass/fail criteria.
  - Added synthetic unit tests in [test_battery_unplug_logger.py](tests/test_battery_unplug_logger.py) (no live hardware touched; validates analysis and CLI/timeout logic only): `python3 -B -m py_compile Documentation/kingkong-11/tests/battery_unplug_logger.py Documentation/kingkong-11/tests/test_battery_unplug_logger.py` (`rc=0`) and `python3 -B -m unittest discover -s Documentation/kingkong-11/tests -p 'test_*.py' -v` passed `30/30` tests (`8/8` new tests covering stable `100/Full` unplug with `0%` drop for `60 s`, `1%` step after the hold, `>1%` drop inside `30 s`, no unplug transition, premature replug/short window, temp-dir `O_RDONLY` parsing, and bounded timeout/CLI exit codes, plus `22/22` existing tests).
  - **Bounded tethered smoke test (`1.002 s`, `<= 2 s`, NOT acceptance evidence):** `timeout 5 python3 -B Documentation/kingkong-11/tests/battery_unplug_logger.py --duration 1.5 --interval 0.5 --timeout 2.0 --progress` read `3` tethered samples (`Full 100% -> Full 100%`, `4451.0 mV`, `2.0 mA`, `stop_reason=duration_elapsed`), observed **no unplug** (`Transition to Discharging: NONE (no_discharging_transition)`), and exited `1` (`physical_unplug_proof=false`, `passed=false`). This smoke run confirms read-only sysfs polling only and is **not** acceptance evidence.
- **Remaining acceptance gate (`#69` stays OPEN):** `mt6375-battery-test.c` has been compiled for `arm64` (`out/kunit/.config`), all `9` KUnit scenarios passed via the host userspace KUnit harness (`NOT` hardware proof), and the bounded unplug logger + synthetic tests are ready; native in-kernel KUnit execution requires an `x86_64` UML or QEMU-equipped host, and the physical timed USB-C cable-unplug measurement (`>= 30 s`, `status=Discharging`, `capacity` within `±1%`) over WLAN SSH per [OWNER-VERIFICATION-RUNBOOK.md §5](OWNER-VERIFICATION-RUNBOOK.md#5-69--cable-unplug-capacity-hold-2-min-optional-confirmation) remains outstanding and requires the owner.
