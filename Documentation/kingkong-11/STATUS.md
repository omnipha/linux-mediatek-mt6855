<div align="center">

# 📱 Cubot KingKong 11 · `kingkong-11`

![Model](https://img.shields.io/badge/model-KINGKONG__11-1F4E79)
![SoC](https://img.shields.io/badge/SoC-Dimensity%207025%20(MT6855)-F47920)
![State](https://img.shields.io/badge/state-debian%20session%20live-brightgreen)
![Units](https://img.shields.io/badge/measured%20on-1%20unit-lightgrey)

[⬅ Back to overview](../../README.md) · [🔬 Full measurements](status-details.md) · [💿 Debian rootfs](ROOTFS.md) · [🖥️ Display](DISPLAY.md) · [🎮 GPU](GPU-STATUS.md) · [🤖 Agent runtime](AGENT-RUNTIME.md)

</div>

✅ works · 🟡 partial · ⚪ not measured · 🔴 blocked

Measured on one unit, kernel `7.3.8-ge50e1a9d50a8` (`665fe5fbe` + `e50e1a9d5`) and earlier. Results do not transfer to other units or models.

state: 2026-12-14 Debian `deck` session live on clean 1080×2400 panel (`NRestarts=0`, Wi-Fi, touch, backlight/DPMS); `7.3.8-ge50e1a9d50a8` (`boot.img` SHA-256 `98e1bb2bb7ab...`, uptime `>= 186.6 s`, zero `[STP] <ASSERT>` / SError / panic, CONNSYS RF cal pass, `93fd2c380` deferral intact, `ufshcd-mtk` `rc=0`, rootfs `rw`, `systemd running` 0 failed units, WLAN + USB gadget SSH, PVR `HWR=0`, `watchdog0` `60 s`); **#27 audio speaker playback PROVEN & CLOSED** (`0 [mt6855mt6369]`, `aw88395 6-0035: start success`, `aplay -D hw:0,0` 48 kHz 2-ch `S16_LE` `rc=0`, `hw_ptr 0→95964/96000`, `asys-isr` `0→16`, zero `-EIO`; remaining MT6369 PMIC codec/ACCDET tracked in `#46`); #45 Stage A `mt6369-regulator` 8 safe rails live (`vbuck1`/`vaux18`/`vusb`/`vio28`/`vaud28`/`vibr`/`vmch`/`vmc`), Stage B/C CONNSYS handoff hard-blocked (`wmt_drv` lacks `mediatek,mt6369-consys`); post-soak read-only sweep completed: `#38` notification LED (`AW2013` `-ENXIO` unfitted, `GPIO115` `red` live) & `#39` HWRNG (`🔴` TF-A lacks DEN 0098) closed; `#32`/`#33`/`#35`/`#36`/`#40` reopened on stock `vendor_boot_a` FDT binding gap (`#48`); `#47` opened for Bluetooth `hci0`; `#25`/`#42` USB host partial (untethered OTG peripheral & 5 V boost); `#24`/`#26`/`#29`/`#43` closed.

**Breakthrough (2026-12-13, ~19:00):** owner confirmed the native Debian session works end-to-end on the panel — crisp lockscreen, touch unlock, correct clock. Screenshots: `images/screen-lockscreen-time-correct-2026-12-13.png`, `images/screen-unlocked-session-2026-12-13.png` (grim, unlocked app grid). Lock/PIN disabled by owner request (dconf `require-unlock`/`lock-screen` = false, see ROOTFS.md).

## 🧱 Core

| | Area | State | Open |
|---|---|---|---|
| ✅ | Boot | Mainline boots from `boot_a` (stock `vendor_boot_a` + `dtbo_a` FDT), returns to Preloader for recovery | Mainline DTB / stock-FDT binding path (#48) |
| ✅ | Storage | UFS 3.1, 256 GB, 6 LUNs, `ufshcd-mtk` `rc=0`, rootfs `ext4 rw`, logs persist in `expdb` | |
| 🟡 | Storage (microSD) | Live probe (`7.3.8-gff47de154272`): `mt6369_vmch` (`3000 mV`) & `mt6369_vmc` (`1800 mV`) live in `regulator_summary`; `GPIO82..87` muxed `MSDC1`, `GPIO14` CD input HIGH; `11240000.mmc` (`mediatek,common-mmc-v2`) UNBOUND on stock FDT (no card inserted); mainline DTS wired ([details](STORAGE.md)) | Bind `11240000.mmc` + `/dev/mmcblk0p1` R/W & hot-plug (#35, #48) |
| ✅ | PMIC | `spmi-mtk` (`1c804000.spmi`) + `mtk-spmi-pmic` (`0-04` MT6363 `CID=0x6340` 33 live rails, `0-05` MT6369 `CID=0x6921`, `0-09` MT6685 `CID=0x2800`) + `mt6363-auxadc` + `mt6363-keys` + `mt6685-rtc` (#26 closed); **`mt6369-regulator` Stage A live on `0-05`** (`7.3.8-ge50e1a9d50a8`, `rc=0`, 8 safe rails: `vbuck1` `1062 mV`, `vaux18` `1800 mV`, `vusb` `3000 mV`, `vio28` `2800 mV`, `vaud28` `2800 mV` enabled/always-on; `vibr` `1800 mV`, `vmch` `3000 mV`, `vmc` `1800 mV` disabled); Stage B/C CONNSYS handoff hard-blocked (`wmt_drv` lacks `mediatek,mt6369-consys`; `93fd2c380` deferral intact) ([PMIC.md](PMIC.md), [details](status-details.md)) | Stage B/C CONNSYS PMIC handoff hard-blocked (#45) |
| ✅ | RTC | `mt6685-rtc` (`/dev/rtc0`, `CONFIG_RTC_DRV_MT6685=y`, SPMI USID `0-09` `CID=0x2800`) live, ticking cleanly ([PMIC.md](PMIC.md)) | |
| 🔴 | Entropy (hwrng) | Measured live (`7.3.8-gff47de154272`, #39 closed): `CONFIG_HW_RANDOM=y` + `CONFIG_HW_RANDOM_ARM_SMCCC_TRNG=y` active, no `smccc_trng` device registered (MT6855 TF-A lacks DEN 0098 SMCCC TRNG); stock `/hwrng` (`arm,sec-rng`, legacy SMC `[02 6a]`) & `1020f000.trng` unbound; `rng_available=none`, `/dev/hwrng` read `-ENODEV`, `entropy_avail=256` ([details](HWRNG.md)) | Blocked on TF-A firmware (no DEN 0098; #39 closed) |
| ✅ | Persistent rootfs | Debian `forky` ext4, 208 GiB, `deck` boots cleanly (`NRestarts=0`, VT7 auto-recovery, [proof](images/deck-restart-vt7-recovery-2026-12-13.png)) | |
| ✅ | Agent runtime | `node v24.22.2`, `git 2.53.0`, `curl 8.24.0-rc2`, 8 GiB swap, `Linger=yes`, cold-boot WLAN SSH + `apt` + deliberate AP drop/reconnect (`assoc 3.28 s`, `DHCP 5.41 s`, same lease) + 12 h unattended soak (`12/12` samples healthy, `13.4–51.4 Mbps`, 0 unexpected AP drops, 4 seamless AP roams, post-soak WLAN SSH live) ([details](AGENT-RUNTIME.md), [soak log](logs/kingkong11-soak-2026-12-14.log)) | Owner installs agent |
| ✅ | Thermal | MT6855 LVTS 21 AP+MCU `thermal_zone*` (`33.7–35.9 °C` idle, LK `113.5 °C` HW trip preserved) + `mtk-cpufreq-hw` (`policy0` A55 `500–2000 MHz` 30 OPPs, `policy6` A78 `550–2500 MHz` 24 OPPs, `schedutil`, Energy Model) + 3 cooling devices: `cpufreq-cpu0` (`0..29`, `cpu_little1..8` `70/85/105 °C`), `cpufreq-cpu6` (`0..23`, `cpu_big1..4` `70/85/105 °C`), `mt6855-gpu` (`0..3`, `gpu1`/`gpu2` `65/75/85/105 °C`); live closed-loop clamp + recovery verified on all 3 (`HWR=0`, [details](status-details.md)) | |
| ✅ | Watchdog | `mtk_wdt` (`/dev/watchdog0`) armed by `kingkong-11-watchdog.service` (`60 s` timeout, `15 s` ping, `SCHED_RR`); live `SIGSTOP` bite → TOPRGU reset → clean Debian cold boot (`0` data loss, `NRestarts=0`), `kingkong-11-kernel-update` auto-disarm/re-arm flash guard, and 12 h armed soak (`12/12` samples healthy, `12 h 03 m` uptime, `0` watchdog bites, `deck NRestarts=0`) verified ([policy](ROOTFS.md#hardware-watchdog-keepalive-kingkong-11-watchdogservice-issue-22), [soak log](logs/kingkong11-soak-2026-12-14.log)) | |

## 🖥️ Display and input

| | Area | State | Open |
|---|---|---|---|
| ✅ | Display (front) | Native DRM/KMS/DSI/DSC 1080×2400 @ 60 Hz, PWM backlight (`0..1023`), DPMS ([dim](images/panel-backlight-dim-64-2026-12-13.jpg), [max](images/panel-backlight-max-1023-2026-12-13.jpg), [DPMS](images/panel-dpms-resume-2026-12-13.jpg)) | |
| ⚪ | Display (rear tiny LCD) | Repo-audited (#41 closed): no `spi0` in `mt6855.dtsi`, no `tiny_lcd` node in board DTS; stock `dtbo_a` fragment@1 has `tiny_lcd@0` (`hxytech,spi_tiny_lcd`, GC9C01 360×360, SPI0 24 MHz, GPIOs 109/64/37/102) but `HardwareConfig.txt` `LCD:`/`TP:` empty and `spi_tiny_lcd_gc9c01.ko` not in stock live module snapshot; no upstream driver ([details](DISPLAY.md#rear-tiny-lcd-spi0--ir-blaster-irtx_pwm-repo-side-audit-41)) | Owner physical presence check (#41 closed) |
| 🟡 | GPU | IMG BXM-8-256 (`35.3.408.101`); KM `pvrsrvkm_mt6855` (GEM PRIME, `ondemand` DVFS, `APM=1`) + GPUEB IPI (`390–950 MHz`) + META FW `1.15@6133110` + **GPU-composited `keel` (`WLR_RENDERER=gles2`) + zero-copy `zwp_linux_dmabuf_v1` v5 + Vulkan 1.1.170 Wayland WSI LIVE (soak, `s2idle` 7/7, LVTS thermal clamp & cold-boot `NRestarts=0`)**: `glmark2-es2-wayland` @ `1080×2306` **60 FPS vsync**, **276–277 FPS** / `terrain` **49 FPS** / Score **212–213** @ `950 MHz`; `vkcube` **59.6 FIFO / 1,263.5 FPS IMM**; `APM=1` gates `VBUCK5`/`MFG1`/`MFG2` at idle (**−90..121 mW**); reproducible read-only DDK 1.15 + FW extractor ([`tools/mt6855-extract-pvr-ddk.sh`](../../tools/mt6855-extract-pvr-ddk.sh), `13/13` SHA-256 verified, `0` sectors written to `super`, #20); `HWR=0` ([`desktop`](images/gpu-keel-gles2-desktop-2026-12-14.png), [`phong`](images/gpu-glmark2-zerocopy-dmabuf-phong-2026-12-14.png), [`vkcube`](images/gpu-vkcube-wayland-zerocopy-2026-12-14.png)); Mesa `main` (`dbfb907`) Track L1 blocked upstream ([details](GPU-STATUS.md), [power](GPU_MT6855_POWER.md)) | Upstream Mesa Volcanic & OSDDK v3 FW (#17 closed) |
| ✅ | Touch | ICNL9922C (`event1`, 1080×2400, 10 slots), drives deck/rudder | Corner coords, 2-finger MT |
| 🟡 | Keys (PMIC & rugged) | Live probe (`7.3.8-gff47de154272`): `mt6363-keys` (`/dev/input/event0`, `rc=0`) `evtest`-verified (`PWRKEY` → `KEY_POWER` `116`, `HOMEKEY` → `KEY_VOLUMEDOWN` `114`); `GPIO60` rugged key (`yft_customkey_f1`, `mediatek,yft_customkey`) & AP `kp@1c00e000` (`KEY_VOLUMEUP`) UNBOUND on stock FDT (`GPIO60` unclaimed input HIGH; `gpio-keys` wired in mainline DTS) ([details](PMIC.md)) | Bind `GPIO60` `KEY_F1` & `KEY_VOLUMEUP` + `evtest` press proof (#40, #48) |
| 🔴 | Fingerprint | Repo-audited (#37 closed): Goodix G3S optical on `spi1` (`0x11011000`, GIC SPI 460, GPIO65..68 func 2; `fpreset` GPIO157, `fpint` GPIO15, `fppower` GPIO12, `mt6369_vfp`); `spi1.0` (`finger-spi`) unbound; **blocked on vendor TEE/TA** (`dtbo_a` `tee-only`, TrustKernel `tkcore` + closed `goodix_tee` TA, no upstream driver) ([details](FINGERPRINT.md)) | Blocked on vendor TA (#37 closed) |

## 📡 Connectivity

| | Area | State | Open |
|---|---|---|---|
| ✅ | Wi-Fi | MT6631, 5 GHz/2.4 GHz auto-reconnect, DHCP, internet; verified live on `7.3.8-ge50e1a9d50a8` (RF calibration pass, zero `[STP] <ASSERT>` / SError, `>= 186 s` + `>1200 s` on `ff47de154`, [analysis](BOOT-RESET-ANALYSIS.md)) | Stage B/C CONNSYS PMIC handoff hard-blocked (#45) |
| ✅ | USB (device/gadget) | CDC-ECM and CDC-ACM gadget, key-only SSH | |
| 🟡 | USB (host) | Verified partial on `7.3.8-gb76e7b369464` / `7.3.8-ge50e1a9d50a8`: stock-DT `mt6375-tcpc/connector` swnode linked to `/soc/usb0@11210000` (`supplier:platform:11210000.usb0`, `waiting_for_supplier=0`) + `tcpci_mt6375` vendor-alert IRQ wedge fixed (`TCPC_ALERT=0x0000`, `MTMASK1..7=0x00`); `tcpm` reaches `SNK_READY`, registers `port0-partner` (`orientation=normal`, `1.5A`), brings `tcpm-source-psy-5-004e` live (`online=1`, `5.0 V/1.5 A`), and auto-drives `11210000.usb0-role-switch` (`none→device`); built-in `USB_UAS`/`HIDRAW`/`NLS_CP437`/`ISO8859_1`/`UTF8` live; manual `device→host→device` (`b_peripheral→a_wait_vrise→b_peripheral`, `usb1 1d6b:0002` 480 Mbps) + clean `usb0` gadget SSH recovery verified; no physical untethered OTG adapter/peripheral available on bench ([details](USB-OTG.md), [measurements](status-details.md)) | Untethered OTG peripheral enumeration & 5 V VBUS boost (#25, #42) |
| ⚪ | Bluetooth | Stack-audited & repo-prepped (#34 closed): MT6631 CONNAC 1.x shares `btif@1100c000` + `wmt_drv` STP (`BT_TASK_INDX=0`, `mtk_wcn_wmt_func_on/off` + `mtk_wcn_stp_*` live-exported; `soc2_2_ram_bt_1b_1_hdr.bin` `690,460 B` loaded to EMI `0x7b170000` on boot); `CONFIG_BT=m` + `CONFIG_BT_HCIUART=m` wired; `btmtkuart`/serdev not reusable ([details](BLUETOOTH.md)) | `WMTDRV_TYPE_BT` power-on + `hci_mtk_stp` bridge → `hci0` (#47) |
| 🔴 | FM radio | Audited (#44 closed): stock `ro.vendor.fm.platform = mt6631_6635`, `MTK_FM_50KHZ_SUPPORT = no`, `MTK_FM_SHORT_ANTENNA_SUPPORT = no`, no `radio_md_cfg` consumer in mainline, no 3.5 mm jack antenna path on SKU (USB-C `hl1280@42` only); no mainline MT6631 FM driver ([details](MODEM-GPS-NFC.md#4-fm-radio-mt6631_6635-44)) | Deferred upstream (#44 closed) |
| 🔴 | Modem, cellular | Gen97 5G modem present (`MOLY.NR15.R3.MP.V207`, DSDS SIM1/2 GPIOs `51/52/88..93`), no mainline CCCI/DPMAIF/CCMNI or RIL ([details](MODEM-GPS-NFC.md)) | deferred upstream |
| 🔴 | GPS/GNSS | MT6631 CONNSYS GNSS present (`gps@18c00000`, L1 eLNA `GPIO133`), needs vendor WMT/STP + closed `mnld` stack ([details](MODEM-GPS-NFC.md)) | deferred upstream |
| 🟡 | NFC | Live silicon probe on `7.3.8-gf63f3fcd3fd8` (#29 closed): `i2c-3` (`11db0000.i2c`, `GPIO143/144` func 1) scans `0x42`/`0x61`; `3-0028` (`slm,slmnfc`) present & unbound; `GPIO0` VEN is active-HIGH in HW (`VEN=1`, `FW_DWNLD=0` → `0x28` ACKs writes, `GPIO2` IRQ asserts `0→1`); NCI 2.0 **`CORE_RESET_CMD`** (`40000100` + `600009 020120040441125002`: NCI `2.0`, Mfr `0x04`, Info `41125002`) & **`CORE_INIT_CMD`** (`40011e 00...`, 8 RF interfaces, 255 B payload) both `STATUS_OK` ([details](MODEM-GPS-NFC.md), [measurements](status-details.md)) | Mainline `slm,slmnfc` NCI-over-I2C driver + tag read |
| ⚪ | IR blaster | Repo-audited (#41 closed): no `irtx_pwm` node in our tree; base stock `vendor_boot_a` defines `irtx_pwm` (`mediatek,irtx-pwm`, `pwm_ch = 0`, `mt6369_vio28`), but **no DTBO fragment** consumes or configures pins for it (`irtx_pwm` unused), no IR app in stock vendor manifest, no upstream `mediatek,irtx-pwm` driver ([details](DISPLAY.md#rear-tiny-lcd-spi0--ir-blaster-irtx_pwm-repo-side-audit-41)) | Owner physical presence check (#41 closed) |

## 🔊 Media and sensors

| | Area | State | Open |
|---|---|---|---|
| 🟡 | Audio | **Speaker playback PROVEN on `7.3.8-ge50e1a9d50a8` (`#27` CLOSED):** card `0 [mt6855mt6369]` (`pcmC0D0p..D4c`, 14 controls), `aw88395` (`6-0035`, `CHIP_ID=0x2049`, `rc=0`) + `mt6855-afe` (`7 DAIs`, `IRQ 197`, `rc=0`) + `mt6855-mt6369` (`7 links`, `rc=0`) + `fsa4480` (`3-0042`, `rc=0`); `aplay -D hw:0,0` (48 kHz 2-ch `S16_LE`, 96,000 frames) **exited `0`** with `aw88395 6-0035: start success`, `hw_ptr 0→95964/96000`, `asys-isr` `0→16`, zero `-EIO`, zero regressions; earpiece, analog mics & USB-C analog headset await `mt6369` codec/ACCDET ([details](AUDIO.md), [measurements](status-details.md)) | `mt6369` PMIC codec/ACCDET + ADDA/MTKAIF (#46) |
| ⚪ | Camera rear main | `s5khm2sp` 108 MP (`i2c2 @ 0x1a`, `CMMCLK3`, AF VCM on bus, EEPROM `0x50`); no in-tree sensor driver, capture blocked upstream on ISP6s/SENINF ([details](CAMERA.md)) | #30 closed; capture blocked upstream |
| ⚪ | Camera front | `s5kgd1sp` 32 MP (`i2c4 @ 0x12`, `CMMCLK0`, fixed focus, EEPROM `0x51`); no in-tree driver, capture blocked upstream on ISP6s/SENINF ([details](CAMERA.md)) | #30 closed; capture blocked upstream |
| ⚪ | Camera night vision | `imx350` 20 MP B/W (`i2c8 @ 0x10`, `CMMCLK2`, AF VCM, EEPROM `0x50`) + IR illuminator LED (`GPIO4`, #33); no in-tree driver, capture blocked upstream ([details](CAMERA.md)) | #30 closed; capture blocked upstream |
| ⚪ | Camera ultrawide | `imx355` 8 MP (`i2c7 @ 0x1a`, `CMMCLK1`, AF VCM, EEPROM `0x50`); **only sensor with in-tree driver** (`CONFIG_VIDEO_IMX355`), still needs MT6855 SENINF/CSI receiver before frames ([details](CAMERA.md)) | #30 closed; capture blocked upstream |
| 🟡 | Flash, torch, IR LED | Live probe (`7.3.8-gff47de154272`): hardware `GPIO4`/`GPIO20`/`GPIO21` verified output LOW (default OFF); `/sys/class/leds/` lacks `white:flash` & `ir:torch` because stock `6-0063` (`mediatek,sgm3140`) is UNBOUND (`sgmicro,sgm3140` & `ir:torch` wired in mainline DTS, `CONFIG_LEDS_SGM3140=y`/`LEDS_GPIO=y`) ([details](CAMERA.md)) | Instantiate `white:flash` & `ir:torch` + toggle proof (#33, #48) |
| 🔴 | Sensors | Live probe (`7.3.8-gff47de154272`): stock FDT keeps `GPIO139/140` on `SCP_I2C0` (mode 2) & `GPIO69..72` on `SCP_SPI2` (mode 1) with no AP sensor children; AP `i2c-1` `0x30`/`0x46` returned `-ETIMEDOUT`, `spi2` has no `spi2.0`, `mmc5633` unbound (AP remux & `CONFIG_MMC5633=m` wired in mainline DTS) ([details](SENSORS.md)) | AP remux `i2c1`/`spi2` + chip ID probe (`0x30`/`0x46`/`sh5001` `0xA1`) (#32, #48) |
| ✅ | Battery, charger | Measured live on `7.3.8-gb76e7b369464` (`#24` & `#43` closed; `mt6375-battery` `5-0034`, `DEV_INFO=0x72`): `/sys/class/power_supply/battery` (`capacity=93%` KK11 4.45 V/9998 mAh OCV, `VBAT=4.361–4.362 V`, `IBAT=+32..35 mA`, `temp=33.0 °C`, `status=Charging`, `charge_type=Fast`, `ICHG=2.0 A`, `CV=4.35 V`), `mt6375-usb` (`online=1`, `VBUS=5.006–5.037 V`, `IBUS=395–472 mA`, `AICR=2.0 A`), `tcpm-source-psy-5-004e` (`online=1`, `5.0 V/1.5 A`, `port0` `power_operation_mode=1.5A`); live `charge_enable` `1→0→1` transition (`Charging/Fast/32 mA → Not charging/N/A/2 mA → Charging/Fast/35 mA`) tracked by `/sys/class/leds/red` (`battery-charging` trigger `1→0→1`) while Southchip `SC853x` (`3-0061` unbound, `DEV_ID=0x03`, `0x0b=0x87`, full `0x00..0x2f` dump) stayed idle ([details](BATTERY.md), [measurements](status-details.md)) | Optional future `SC853x` 9 V PPS direct-charge driver & unplugged discharge readout |
| 🟡 | Vibrator | Live probe (`7.3.8-gff47de154272`): `mt6369_vibr` rail LIVE in `regulator_summary` (`1800 mV`, disabled); stock `/soc/regulator_vibrator` (`compatible = "regulator-vibrator"`) UNBOUND by `regulator-haptic.ko` (`CONFIG_INPUT_REGULATOR_HAPTIC=m`, no FF-memless input device) | Bind `regulator-haptic` + `fftest` rumble proof (#36, #48) |
| ✅ | Notification LED | Measured live (`7.3.8-gff47de154272` & `b76e7b369`, `#38` closed): `AW2013` (`3-0045`) NACK `-ENXIO` (confirmed unfitted on this SKU); discrete `GPIO115` `/sys/class/leds/red` (`leds-gpio`, `rc=0`) live, default-OFF (`brightness=0`), `battery-charging` trigger toggle (`1→0→1`) proven ([details](BATTERY.md), [measurements](status-details.md)) | |

## 🚫 Not present / not fitted on this SKU

Verified against the stock `vendor_boot_a` FDT, `dtbo_a` overlay and stock ROM manifest of this unit:

- No barometer, no hall sensor, no SAR/proximity sensor node in the stock DT (the `stk3a5x` on `i2c1` covers ALS/proximity roles only).
- No IR blaster consumer in the stock DTBO (only the unused `irtx_pwm` node, see #41).
- No second front display in `HardwareConfig.txt` (`LCD:`/`TP:` empty); the rear `tiny_lcd` node is a SKU option, presence check in #41.
- No 3.5 mm jack (USB-C analog switch `hl1280@42` only).
- No eSIM node in the stock DT.
- No SPI NOR / eMMC boot partition for the SD slot; SD is the only removable storage.

## 🔗 Evidence

[Full measurements](status-details.md) · [Boot-reset analysis](BOOT-RESET-ANALYSIS.md) · [Debian rootfs](ROOTFS.md) · [Storage](STORAGE.md) · [Display bring-up](DISPLAY.md) · [GPU bring-up](GPU-STATUS.md) · [Agent runtime](AGENT-RUNTIME.md) · [Audio](AUDIO.md) · [Cameras](CAMERA.md) · [Sensors](SENSORS.md) · [Battery](BATTERY.md) · [Bluetooth](BLUETOOTH.md) · [Modem / GPS / NFC](MODEM-GPS-NFC.md) · [Fingerprint](FINGERPRINT.md) · [HWRNG](HWRNG.md) · [PMIC](PMIC.md) · [USB OTG](USB-OTG.md) · [Open issues](https://github.com/omnipha/linux-mediatek-mt6855/issues)

Firmware and calibration come from the device's own partitions and stay out of this repository. Not an installer: flashing can brick the phone or erase data.
