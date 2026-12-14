<div align="center">

# 📱 Cubot KingKong 11 · `kingkong-11`

![Model](https://img.shields.io/badge/model-KINGKONG__11-1F4E79)
![SoC](https://img.shields.io/badge/SoC-Dimensity%207025%20(MT6855)-F47920)
![State](https://img.shields.io/badge/state-debian%20session%20live-brightgreen)
![Units](https://img.shields.io/badge/measured%20on-1%20unit-lightgrey)

[⬅ Back to overview](../../README.md) · [🔬 Full measurements](status-details.md) · [💿 Debian rootfs](ROOTFS.md) · [🖥️ Display](DISPLAY.md) · [🎮 GPU](GPU-STATUS.md) · [🤖 Agent runtime](AGENT-RUNTIME.md)

</div>

✅ works · 🟡 partial · ⚪ not measured · 🔴 blocked

Measured on one unit, kernel `7.3.8-gf63f3fcd3fd8` (`f63f3fcd3`) and earlier. Results do not transfer to other units or models.

state: 2026-12-14 Debian `deck` session live on clean 1080×2400 panel (`NRestarts=0`, Wi-Fi, touch, backlight/DPMS); `f63f3fcd3` conservative MT6369 3-rail enablement (`mt6369_vibr`/`mt6369_vmch`/`mt6369_vmc`) verified live on `7.3.8-gf63f3fcd3fd8` (continuous uptime `>= 206 s`, zero `[STP] <ASSERT>` / SError / panic, CONNSYS RF cal pass, `93fd2c380` deferral intact, UFS `rw`, WLAN + USB gadget SSH, `HWR=0`, `watchdog0` `60 s`); #26 PMIC base & #24 `mt6375-battery`/`mt6375-usb` live and closed; #45 `mt6369-regulator` live on `0-05` (`rc=0`, 3 safe rails, 15 CONNSYS/active/TEE/OTP rails kept unbound pending full CONNSYS handoff); #25/#42 USB host partial (`device→host→device` verified, host modules installed, `port0` swnode gap root-caused, physical OTG peripheral pending); #43 `SC853x` `DEV_ID=0x03` confirmed on `i2c-3`; #27 `HL1280` `0x49` confirmed on `i2c-3`, `AW883xx` held in reset (`GPIO35=0`); #17 GPU **GPU-composited `keel` (`WLR_RENDERER=gles2`) + zero-copy `zwp_linux_dmabuf_v1` + Vulkan 1.1.170 Wayland WSI + GPUEB DVFS (`390–950 MHz`) + full-rail Active PM (`APM=1`) + `s2idle` suspend/resume**; #19/#21 **MT6855 LVTS 21-sensor AP+MCU thermal zones + `mtk-cpufreq-hw` dual-cluster CPU scaling + 3 thermal cooling devices** LIVE ON SILICON; Track L1 Mesa `main` (`dbfb907`) Volcanic blocked upstream; open: upstream Volcanic Mesa/firmware.

**Breakthrough (2026-12-13, ~19:00):** owner confirmed the native Debian session works end-to-end on the panel — crisp lockscreen, touch unlock, correct clock. Screenshots: `images/screen-lockscreen-time-correct-2026-12-13.png`, `images/screen-unlocked-session-2026-12-13.png` (grim, unlocked app grid). Lock/PIN disabled by owner request (dconf `require-unlock`/`lock-screen` = false, see ROOTFS.md).

## 🧱 Core

| | Area | State | Open |
|---|---|---|---|
| ✅ | Boot | Mainline boots from `boot_a`, returns to Preloader for recovery | |
| ✅ | Storage | UFS 3.1, 256 GB, 6 LUNs, logs persist in `expdb` | |
| ⚪ | Storage (microSD) | Repo-wired (#35, 0 warnings): `mmc1` (`0x11240000`/`0x11c00000`, `mt8183_compat` verified against stock `mtk-mmc.ko` `common_v2_compat` — no extra `mtk-sd.c` match needed) + `CLK_TOP_MSDC30_1_SEL` + `msdc1` `default`/`state_uhs` pinctrl (GPIO82..87) + `cd-gpios = <&pio 14 GPIO_ACTIVE_LOW>`; stock `vmmc`/`vqmmc` ride MT6369 `VMCH`/`VMC` ([details](STORAGE.md)) | Post-soak probe, CD polarity, `VMCH`/`VMC` rail check, `mmcblk0p1` + hot-plug (#35) |
| ✅ | PMIC | `spmi-mtk` (`1c804000.spmi`) + `mtk-spmi-pmic` (`0-04` MT6363 `CID=0x6340`, `0-05` MT6369 `CID=0x6921`, `0-09` MT6685 `CID=0x2800`) + 33 live `mt6363-regulator` rails (UFS `vemc`/`vufs12`/`vufs18`; `VRFIO18`/`VCN13` & `*-consys` deferred per `93fd2c380`) + `mt6363-auxadc` (`iio:device0`) + `mt6363-keys` (`event0`) + `mt6685-rtc` (#26 closed); **`mt6369-regulator` live on `0-05`** (`7.3.8-gf63f3fcd3fd8`, `rc=0`, `18.5–25.1 ms`): 3 conservative SAFE rails exposed (`mt6369_vibr` `1800 mV`, `mt6369_vmch` `3000 mV`, `mt6369_vmc` `1800 mV`, all boot-OFF, 0 late-cleanup drops; all CONNSYS/RF/boot-on/GPU/TEE/OTP rails kept unbound) ([PMIC.md](PMIC.md), [details](status-details.md)) | Full CONNSYS PMIC handoff (`VCN33_1`/`VCN33_2`, `*-consys`, `VRFIO18`, `VCN13`) + remaining MT6369 rails (#45) |
| ✅ | RTC | `mt6685-rtc` (`/dev/rtc0`, `CONFIG_RTC_DRV_MT6685=y`, SPMI USID `0-09` `CID=0x2800`) live on `7.3.8-g93fd2c380f7a-dirty`, ticking cleanly (`00:36:03 -> 00:37:19`) ([PMIC.md](PMIC.md)) | |
| ⚪ | Entropy (hwrng) | Repo-prepped (#39, 0 warnings): `CONFIG_HW_RANDOM=y` + `CONFIG_HW_RANDOM_ARM_SMCCC_TRNG=y` (auto-probes DEN 0098 via `smccc_probe_trng()` without DT, harmless if unsupported); stock `arm,sec-rng` (`method-fid = [02 6a]`, quality 900) is MTK's legacy SMC, not DEN 0098 ([details](HWRNG.md)) | Post-soak SMCCC firmware probe (DEN 0098 vs legacy SMC gate, #39) |
| ✅ | Persistent rootfs | Debian `forky` ext4, 208 GiB, `deck` boots cleanly (`NRestarts=0`, VT7 auto-recovery, [proof](images/deck-restart-vt7-recovery-2026-12-13.png)) | |
| ✅ | Agent runtime | `node v24.22.2`, `git 2.53.0`, `curl 8.24.0-rc2`, 8 GiB swap, `Linger=yes`, cold-boot WLAN SSH + `apt` + deliberate AP drop/reconnect (`assoc 3.28 s`, `DHCP 5.41 s`, same lease) + 12 h unattended soak (`12/12` samples healthy, `13.4–51.4 Mbps`, 0 unexpected AP drops, 4 seamless AP roams, post-soak WLAN SSH live) ([details](AGENT-RUNTIME.md), [soak log](logs/kingkong11-soak-2026-12-14.log)) | Owner installs agent |
| ✅ | Thermal | MT6855 LVTS 21 AP+MCU `thermal_zone*` (`33.7–35.9 °C` idle, LK `113.5 °C` HW trip preserved) + `mtk-cpufreq-hw` (`policy0` A55 `500–2000 MHz` 30 OPPs, `policy6` A78 `550–2500 MHz` 24 OPPs, `schedutil`, Energy Model) + 3 cooling devices: `cpufreq-cpu0` (`0..29`, `cpu_little1..8` `70/85/105 °C`), `cpufreq-cpu6` (`0..23`, `cpu_big1..4` `70/85/105 °C`), `mt6855-gpu` (`0..3`, `gpu1`/`gpu2` `65/75/85/105 °C`); live closed-loop clamp + recovery verified on all 3 (`HWR=0`, [details](status-details.md)) | |
| ✅ | Watchdog | `mtk_wdt` (`/dev/watchdog0`) armed by `kingkong-11-watchdog.service` (`60 s` timeout, `15 s` ping, `SCHED_RR`); live `SIGSTOP` bite → TOPRGU reset → clean Debian cold boot (`0` data loss, `NRestarts=0`), `kingkong-11-kernel-update` auto-disarm/re-arm flash guard, and 12 h armed soak (`12/12` samples healthy, `12 h 03 m` uptime, `0` watchdog bites, `deck NRestarts=0`) verified ([policy](ROOTFS.md#hardware-watchdog-keepalive-kingkong-11-watchdogservice-issue-22), [soak log](logs/kingkong11-soak-2026-12-14.log)) | |

## 🖥️ Display and input

| | Area | State | Open |
|---|---|---|---|
| ✅ | Display (front) | Native DRM/KMS/DSI/DSC 1080×2400 @ 60 Hz, PWM backlight (`0..1023`), DPMS ([dim](images/panel-backlight-dim-64-2026-12-13.jpg), [max](images/panel-backlight-max-1023-2026-12-13.jpg), [DPMS](images/panel-dpms-resume-2026-12-13.jpg)) | |
| ⚪ | Display (rear tiny LCD) | Repo-audited (#41): no `spi0` in `mt6855.dtsi`, no `tiny_lcd` node in board DTS; stock `dtbo_a` fragment@1 has `tiny_lcd@0` (`hxytech,spi_tiny_lcd`, GC9C01 360×360, SPI0 24 MHz, GPIOs 109/64/37/102) but `HardwareConfig.txt` `LCD:`/`TP:` empty and `spi_tiny_lcd_gc9c01.ko` not in stock live module snapshot; no upstream driver ([details](DISPLAY.md#rear-tiny-lcd-spi0--ir-blaster-irtx_pwm-repo-side-audit-41)) | Owner physical presence check; post-soak `lcd_id`/SPI0 probe only if fitted (#41) |
| 🟡 | GPU | IMG BXM-8-256 (`35.3.408.101`); KM `pvrsrvkm_mt6855` (GEM PRIME, `ondemand` DVFS, `APM=1`) + GPUEB IPI (`390–950 MHz`) + META FW `1.15@6133110` + **GPU-composited `keel` (`WLR_RENDERER=gles2`) + zero-copy `zwp_linux_dmabuf_v1` v5 + Vulkan 1.1.170 Wayland WSI LIVE (soak, `s2idle` 7/7, LVTS thermal clamp & cold-boot `NRestarts=0`)**: `glmark2-es2-wayland` @ `1080×2306` **60 FPS vsync**, **276–277 FPS** / `terrain` **49 FPS** / Score **212–213** @ `950 MHz`; `vkcube` **59.6 FIFO / 1,263.5 FPS IMM**; `APM=1` gates `VBUCK5`/`MFG1`/`MFG2` at idle (**−90..121 mW**); reproducible read-only DDK 1.15 + FW extractor ([`tools/mt6855-extract-pvr-ddk.sh`](../../tools/mt6855-extract-pvr-ddk.sh), `13/13` SHA-256 verified, `0` sectors written to `super`, #20); `HWR=0` ([`desktop`](images/gpu-keel-gles2-desktop-2026-12-14.png), [`phong`](images/gpu-glmark2-zerocopy-dmabuf-phong-2026-12-14.png), [`vkcube`](images/gpu-vkcube-wayland-zerocopy-2026-12-14.png)); Mesa `main` (`dbfb907`) Track L1 blocked upstream ([details](GPU-STATUS.md), [power](GPU_MT6855_POWER.md)) | Upstream Mesa Volcanic & OSDDK v3 FW (#17) |
| ✅ | Touch | ICNL9922C (`event0`, 1080×2400, 10 slots), drives deck/rudder | Corner coords, 2-finger MT |
| ✅ | Keys (PMIC) | `mt6363-keys` (`CONFIG_INPUT_MT6363_KEYS=y`): `PWRKEY` → `KEY_POWER` (wakeup), `HOMEKEY` → `KEY_VOLUMEDOWN` (KK11-specific; `beryl` uses `KEY_VOLUMEUP`); AP `mtk-kpd` owns `KEY_VOLUMEUP` (`0x400` = `32 ms` @ 32 kHz); rugged custom key on `GPIO60` repo-wired via `gpio-keys` (`CONFIG_KEYBOARD_GPIO=y`, active-low, `KEY_F1`, `10 ms` debounce per `yft_customkey_f1.ko`; `GPIO13`/`512 ms` is `mrdump_ext_rst`) ([details](PMIC.md)) | Post-soak `evtest` probe of GPIO60 `KEY_F1` + physical key check (#40) |
| 🔴 | Fingerprint | Repo-audited (#37, 0 warnings): Goodix G3S optical on `spi1` (`0x11011000`, GIC SPI 460, GPIO65..68 func 2; `fpreset` GPIO157, `fpint` GPIO15, `fppower` GPIO12, `mt6369_vfp`); `spi1` + disabled `fingerprint@0` wired; **blocked on vendor TEE/TA** (`dtbo_a` `tee-only`, TrustKernel `tkcore` + closed `goodix_tee` TA, no upstream driver) ([details](FINGERPRINT.md)) | Blocked on vendor TA; optional post-soak read-only check (#37) |

## 📡 Connectivity

| | Area | State | Open |
|---|---|---|---|
| ✅ | Wi-Fi | MT6631, 5 GHz/2.4 GHz auto-reconnect, DHCP, internet; `93fd2c380` boot-reset fix verified live on `7.3.8-g93fd2c380f7a-dirty` (RF calibration pass, zero `[STP] <ASSERT>` / SError, `>= 1087 s` continuous uptime, [analysis](BOOT-RESET-ANALYSIS.md)) | Full CONNSYS PMIC handoff after `mt6369-regulator` (#45) |
| ✅ | USB (device/gadget) | CDC-ECM and CDC-ACM gadget, key-only SSH | |
| 🟡 | USB (host) | Measured partial on `7.3.8-g93fd2c380f7a-dirty` (`uptime 990 s`): MUSB `dr_mode = "otg"` (`usb1` `1d6b:0002`, 480 Mbps root hub) + `11210000.usb0-role-switch/role` live `device→host→device` (`b_peripheral→a_wait_vrise→b_peripheral`) with clean `usb0` gadget SSH recovery; `mt6375-tcpc` (`5-004e`, irq 22, `mt6375_set_vbus()` 5.0 V/1.8 A) `/sys/class/typec/port0` (`port_type=[dual]`, `power_role=[sink]`, `data_role=[device]`, `preferred_role=sink`, Type-C 1.2/PD 3.0) live; `CONFIG_USB_OTG`/`STORAGE`/`HID`/`HIDDEV=y` + vermagic-matched `uas.ko`/`cdc-acm.ko`/USB-net modules verified ([details](USB-OTG.md), [measurements](status-details.md)) | Stock-DT `port0` swnode (`mt6375-tcpc/connector`) lacks `usb-role-switch` link to `11210000.usb0-role-switch` (stock `usb0` points to unbound `/soc/extcon_usb`); untethered OTG adapter + peripheral enumeration & 5 V VBUS boost (#25, #42) |
| ⚪ | Bluetooth | Stack-audited & repo-prepped (#34, 0 warnings): MT6631 CONNAC 1.x shares `btif@1100c000` + `wmt_drv` STP (`BT_TASK_INDX=0`, `mtk_wcn_wmt_func_on/off` + `mtk_wcn_stp_*` live-exported; `soc2_2_ram_bt_1b_1_hdr.bin` `690,460 B` already loaded to EMI `0x7b170000` on boot); `CONFIG_BT=m` + `CONFIG_BT_HCIUART=m`/`H4` wired; `btmtkuart`/serdev not reusable ([details](BLUETOOTH.md)) | Post-soak `WMTDRV_TYPE_BT` power-on + thin `hci_mtk_stp` bridge over `wmt_drv` STP → `hci0` (#34) |
| 🔴 | FM radio | Audited (#44): stock `ro.vendor.fm.platform = mt6631_6635`, `MTK_FM_50KHZ_SUPPORT = no`, `MTK_FM_SHORT_ANTENNA_SUPPORT = no`, no `radio_md_cfg` consumer in mainline, no 3.5 mm jack antenna path on SKU (USB-C `hl1280@42` only); no mainline MT6631 FM driver (vendor WMT/STP + FM char driver out of scope; no DT/Kconfig wired) ([details](MODEM-GPS-NFC.md#4-fm-radio-mt6631_6635-44)) | Deferred upstream (#44) |
| 🔴 | Modem, cellular | Gen97 5G modem present (`MOLY.NR15.R3.MP.V207`, DSDS SIM1/2 GPIOs `51/52/88..93`), no mainline CCCI/DPMAIF/CCMNI or RIL ([details](MODEM-GPS-NFC.md)) | deferred upstream |
| 🔴 | GPS/GNSS | MT6631 CONNSYS GNSS present (`gps@18c00000`, L1 eLNA `GPIO133`), needs vendor WMT/STP + closed `mnld` stack ([details](MODEM-GPS-NFC.md)) | deferred upstream |
| 🟡 | NFC | Discrete NCI `slmnfc@28` on `i2c3 @ 0x28` (GPIOs `0/1/2`, `XO_BBCK4`), most mainline-feasible of the radio block; DT prep done (#29), no upstream driver for `slm,slmnfc` ([details](MODEM-GPS-NFC.md)) | Post-soak `i2c3`/`0x28` NCI probe (#29) |
| ⚪ | IR blaster | Repo-audited (#41): no `irtx_pwm` node in our tree; base stock `vendor_boot_a` defines `irtx_pwm` (`mediatek,irtx-pwm`, `pwm_ch = 0`, `mt6369_vio28`), but **no DTBO fragment** consumes or configures pins for it (`irtx_pwm` unused), no IR app in stock vendor manifest, no upstream `mediatek,irtx-pwm` driver ([details](DISPLAY.md#rear-tiny-lcd-spi0--ir-blaster-irtx_pwm-repo-side-audit-41)) | Owner physical presence check (#41) |

## 🔊 Media and sensors

| | Area | State | Open |
|---|---|---|---|
| ⚪ | Audio | Live probe on `7.3.8-g93fd2c380f7a-dirty` (`#27`): `/proc/asound/cards` empty (`/dev/snd/timer` only); `HL1280` USB-C audio switch (`i2c-3 @ 0x42`, unbound) confirmed present (`DEV_ID reg 0x00=0x49`); `AW883xx` Smart PA (`i2c-6 @ 0x35`, unbound) NACK `-ENXIO` while `GPIO35` (`pinctrl_paris 0100001110`, output LOW) holds PA in reset; `MT6369` (`0-05`) codec/ACCDET unbound; AFE/DTS/`CONFIG_SND_*` repo-wired ([details](AUDIO.md), [measurements](status-details.md)) | Release `GPIO35` / bind `aw88395` to read chip ID + `mt6855-afe` driver & playback proof (#27) |
| ⚪ | Camera rear main | `s5khm2sp` 108 MP (`i2c2 @ 0x1a`, `CMMCLK3`, AF VCM on bus, EEPROM `0x50`); no in-tree sensor driver, capture blocked upstream on ISP6s/SENINF ([details](CAMERA.md)) | #30 closed; capture blocked upstream |
| ⚪ | Camera front | `s5kgd1sp` 32 MP (`i2c4 @ 0x12`, `CMMCLK0`, fixed focus, EEPROM `0x51`); no in-tree driver, capture blocked upstream on ISP6s/SENINF ([details](CAMERA.md)) | #30 closed; capture blocked upstream |
| ⚪ | Camera night vision | `imx350` 20 MP B/W (`i2c8 @ 0x10`, `CMMCLK2`, AF VCM, EEPROM `0x50`) + IR illuminator LED (`GPIO4`, #33); no in-tree driver, capture blocked upstream ([details](CAMERA.md)) | #30 closed; capture blocked upstream |
| ⚪ | Camera ultrawide | `imx355` 8 MP (`i2c7 @ 0x1a`, `CMMCLK1`, AF VCM, EEPROM `0x50`); **only sensor with in-tree driver** (`CONFIG_VIDEO_IMX355`), still needs MT6855 SENINF/CSI receiver before frames ([details](CAMERA.md)) | #30 closed; capture blocked upstream |
| ⚪ | Flash, torch, IR LED | `sgm3140` flash/torch (GPIO20 EN, GPIO21 STROBE, `/sys/class/leds/white:flash`) + NV IR LED (GPIO4, `/sys/class/leds/ir:torch`); DT & `CONFIG_LEDS_SGM3140`/`CONFIG_LEDS_GPIO` repo-wired (#33) ([details](CAMERA.md)) | Post-soak default-off + toggle probe (#33) |
| ⚪ | Sensors | Stock-audited & AP-remux repo-wired (#32, 0 warnings): AP `i2c1` (`GPIO139/140` remuxed from `SCP_I2C0`) + `mmc5633@30` (`memsic,mmc5603`, `CONFIG_MMC5633=m`) + `stk3a5x@46` (`GPIO17` EINT, driver TBD); AP `spi2` (`GPIO69..72` remuxed from `SCP_SPI2`) + disabled `sh5001@0` placeholder (WHO_AM_I `0x1F=0xA1`, no in-tree driver); no baro/hall/SAR; cal in `nvcfg` `/sensor/*.json` ([details](SENSORS.md)) | Post-soak `i2c1` (`0x30`/`0x46` ID) & `spi2` (`sh5001` `0xA1`) probe (#32); `sh5001` IIO SPI driver follow-up after probe |
| ✅ | Battery, charger | Measured live on `7.3.8-g93fd2c380f7a-dirty` (`mt6375-battery` `5-0034`, `DEV_INFO=0x72`, #24 closed): `/sys/class/power_supply/battery` (`capacity=93%` via KK11 4.45 V/9998 mAh OCV table, `voltage_now=4.360 V`, `current_now=+22..30 mA`, `temp=32.0–33.0 °C` `TEMPJC`, `status=Charging`, `charge_type=Fast`, `ICHG=2.0 A`, `CV=4.35 V`), `mt6375-usb` (`online=1`, `VBUS=5.012–5.087 V`, `IBUS=210–492 mA`, `AICR=2.0 A`), `tcpm-source-psy-5-004e` (`online=0` non-PD); `charge_enable` `1→0→1` verified; `#43` live I2C3 probe confirmed Southchip `SC853x` (`3-0061` unbound, `DEV_ID reg 0x03=0x03`, `reg 0x0b=0x87` idle), `/sys/class/leds/red` (GPIO115) power-supply triggers active, `AW2013` (`3-0045`) NACK `-ENXIO` ([details](BATTERY.md), [measurements](status-details.md)) | `SC853x` (`i2c3 @ 0x61`) driver & 9 V PPS direct-charge, unplugged discharge reading, LED trigger test & AW2013 rail/SKU check (#43) |
| ⚪ | Vibrator | Repo-wired (#36, 0 warnings): `mt6369_vibr` regulator node (`1.2–3.5 V`, `680 µs` ramp) under `mt6369` + `vibrator` (`regulator-haptic`, `haptic-supply = <&mt6369_vibr>`, `2.8–3.5 V`, mainline equivalent of stock `regulator-vibrator`) + `CONFIG_INPUT_REGULATOR_HAPTIC=m` | Needs `mt6369-regulator` driver + post-soak `fftest` rumble probe (#36) |
| ⚪ | Notification LED | Repo-wired (#38, 0 warnings): AW2013 3-channel RGB indicator (`i2c3 @ 0x45`, `led-max-microamp = 5000`, `red/green/blue:indicator`) + `CONFIG_LEDS_AW2013=m`, plus discrete GPIO115 red LED (`label = "red"`, default off) in `leds` alongside `ir_led` (#33) | Post-soak `i2c3`/`0x45` probe, `/sys/class/leds` visibility & toggle check (#38) |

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
