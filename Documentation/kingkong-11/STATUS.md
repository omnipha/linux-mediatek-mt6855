<div align="center">

# 📱 Cubot KingKong 11 · `kingkong-11`

![Model](https://img.shields.io/badge/model-KINGKONG__11-1F4E79)
![SoC](https://img.shields.io/badge/SoC-Dimensity%207025%20(MT6855)-F47920)
![State](https://img.shields.io/badge/state-debian%20session%20live-brightgreen)

</div>

✅ works · 🟡 partial · ⚪ not fitted / no driver · 🔴 blocked

One unit, kernel `7.3.8-g0e1256c31112` and earlier. Details in the linked docs.

[⬅ Overview](../../README.md) · [Measurements](status-details.md) · [Issues](https://github.com/omnipha/linux-mediatek-mt6855/issues)

## 🧱 Core

| | Area | State | Open |
|---|---|---|---|
| ✅ | Boot | Mainline boots from `boot_a`; stock `vendor_boot_a`/`dtbo_a` untouched; built-in DTBO overlay binds board nodes (#48) | |
| ✅ | Storage | UFS 3.1 256 GB, `ufshcd-mtk` `rc=0`, rootfs `ext4 rw`, logs in `expdb` | |
| 🟡 | Storage (microSD) | UHS-I SDR104 200 MHz, `/dev/mmcblk0p1` 14.4 GiB present on current boot, `mkfs.vfat`+`mkfs.ext4`+R/W pass (`#35` closed) | Tray hot-plug at next natural removal (#82) |
| ✅ | PMIC | MT6363/MT6369/MT6685 on `spmi-mtk`; Stage B/C CONNSYS handoff live, `0` raw-SPMI calls (#45) | |
| ✅ | RTC | `mt6685-rtc` `/dev/rtc0`, ticking | |
| 🟡 | Entropy | `mtk-sec-rng` live via module smoke test (`arm,sec-rng` SMC `0x8200026a`, `rng_current=mtk-sec-rng`, `quality=900`): 1 MiB `/dev/hwrng` read passed (`50.75 KiB/s`, `65536/65536` unique 16 B blocks, `entropy=7.99981`, [HWRNG.md](HWRNG.md)) | #83: enable in defconfig & verify across-reboot bind on next kernel build |
| ✅ | Rootfs | Debian `forky` ext4 208 GiB, `deck` `NRestarts=0` | |
| ✅ | Agent runtime | `node v24.24.0`, cold-boot WLAN SSH, `apt`, 12 h soak healthy | |
| 🟡 | Boot stability | `mtk_smi_larb_config_port_gen2_general` NULL deref on `mt6855_camsv` load, Oops+panic at boot `aa85e688` (2026-12-16 23:08:53); current boot `255a056b` (since 23:09:40) healthy, `0` failed units. Cause of the preceding 23:08:06 reset unproven. Repo-side ordering-safe `larb->mmu` pending-config fix landed in `mtk-smi.c` (replaces ineffective `-EPROBE_DEFER` resume return; `mtk-smi.o` compile-checked, `3/3` host tests pass; running kernel unpatched) | #81: boot new kernel image (20 cold boots + camera capture) |
| ✅ | Thermal | 21 LVTS zones, 3 cooling devices, closed-loop clamp verified | |
| ✅ | Watchdog | `mtk_wdt` 60 s (`31 s` HW, 15 s RR kicker), `WDT_STA`/`WDT_NONRST_REG` debugfs + `bootstatus`, `ddr_rsv=1` (`WDT_NONRST_REG2[3:0]=0x6` DDR-reserve handshake + initramfs `expdb` consumption) retains `ramoops`/`pstore` (`console-ramoops-0` `262,132 B` + `pmsg-ramoops-0` `80 B`, archived by `systemd-pstore`), panic (`0x40002000`) & 31 s bite (`0x48002000`) → clean boot, 12 h soak + `190 s`/`240 s` captures `0` reboots (`#71`, `#72`, `#75` closed; [WATCHDOG.md](WATCHDOG.md)) | |

## 🖥️ Display and input

| | Area | State | Open |
|---|---|---|---|
| ✅ | Display (front) | DRM/KMS/DSI/DSC 1080×2400 @60 Hz, PWM `0..1023`, DPMS, no `flip_done` timeouts (#60); `lcd-backlight` parented to `card0-DSI-1`, `deck` slider drives front (`805→14→799`), rear held `12/16` (#68); `kingkong11-screen-idle` versioned, `300 s` blank / `5.9 ms` wake, `event3` rebind safe, `99.99%→0.1%` CPU (#78 closed; [DISPLAY.md](DISPLAY.md)) | Optional owner visual slider check |
| 🟡 | Display (rear tiny LCD) | ST77916 360×360 on `spi0.0` (`hxytech-spi-lcd`), `/dev/fb1` present, backlight `12/16`, `card2-SPI-1` `connected`/`enabled` (#54 closed) | Software capture + short visual OK at next look (#84) |
| 🟡 | GPU | IMG BXM-8-256, `pvrsrvkm_mt6855` DDK `1.15@6133110`, Vulkan 1.1.170 WSI, `keel` GLES2 on `renderD128`, `zwp_linux_dmabuf_v1` v5, live `/proc/pvr/status` OK `HWR=0` (#17, #77 closed) | Open-source path only; tracked upstream (#85). Desktop GPU works |
| ✅ | Desktop apps | 10 GNOME mobile apps + `librsvg2-common` via `apt`; post-reboot verified (`10/10` launched on `wayland-0`, [APPS.md](APPS.md)). Chromium 156 shared-profile CDP setup installed and verified before the 23:08 reset ([APPS.md](APPS.md)); no browser running on the current boot until the desktop icon is tapped | Optional Flatpak/Flathub follow-up |
| ✅ | Touch (front) | ICNL9922C `spi3.0` (currently `event4`), 1080×2400, 10 slots; cold boot try 1 `fw_id=0x9965 fw_ver=0x010a`, `5/5` DPMS reloads on try 1, `20/20` synthetic INT pulses, logger fails on any `SYN_DROPPED` (39/39 unit tests). Owner confirms it works in use (#76). Idle blank on boot `255a056b` explains `irq_count=0` | Optional logger stress test only |
| 🟡 | Touch (rear) | Hynitron CST816x `6-0015` (`event3`), `ABS_X/Y` `0..359`, `WL_OUTPUT=SPI-1`, IRQ 138 = 0 (untouched) (#57 closed) | One real rear touch/release at next use (#86) |
| ✅ | Keys | `mtk-kpd` `event0` (volume up/down, power), `gpio-keys` `event1` (`KEY_F1`), `mt6363-keys` `event2`; owner confirms volume works (#40) | |
| 🔴 | Fingerprint | Goodix G3S on `spi1.0`, unbound, driven by vendor TEE/TA (#37 closed) | #87: TEE/TA transport and protocol research — own engineering |

## 📡 Connectivity

| | Area | State | Open |
|---|---|---|---|
| ✅ | Wi-Fi | MT6631, auto-reconnect, RF cal pass, 638 s soak (#45) | |
| 🟡 | USB (device/gadget) | CDC-ECM + CDC-ACM gadget SSH; `#79` post-fix unattached reboot verified on `7.3.8-gbaaaa3604772` (`boot_id 0d2bb13a-9dd5-436a-9786-a4d766e948c0`, `uptime -s 2026-12-16 15:14:13`, `41 s` reboot): `0` `/dev/console` locks, `0` `ttyGS0` `agetty` while UDC `not attached`, `0` PID 1 deadlock | Host-attached `usb0` SSH/getty capture at next PC connection (#79) |
| 🟡 | USB (host) | TCPC `SNK_READY`, `port0-partner` 1.5 A, `device→host→device` verified (`#42`/`#25` closed) | Real OTG peripheral capture at next use (#88) |
| ✅ | Bluetooth | `hci0` `UP RUNNING`, BT 5.4, BLE scan 9+ peers (#47) | |
| 🔴 | FM radio | MT6631 block, no antenna path, no driver (#44) | #89: Step 1 `mtk_fm_stp_probe` implemented (host-only, not run; live test deferred until mobile data works) |
| 🔴 | Modem, cellular | Gen97 5G, `md1img_a/b` present, SIM1 inserted; `#90` Steps 1–2 RO OK (`MT6855_S00`, `MOLY.NR15.R3.MP.V207`); `#94` power/release OK; **`#96` HS3 goal reached (`2026-12-18`, `7.3.8-g0e1256c31112`)** (`hs3=1`, `fsm=4 READY`, `0` HS3 exceptions, `Q0` UP; `#96` acceptance AT `OK` still pending); `#97` `DPMAIF` v3 + `wwan0` live (`coda=0x20171111`, `l2_err=0`, `tx_err=0`), `/dev/wwan0at0` (`10/12`, `84 B` / `2` pkts pre-open RX) + `/dev/wwan0mipc0` (`214/215`, `0 B`); **`17:20Z` (`18:20 CET`) live `c99240199` cycle:** `hs3=True`, `fsm=READY`, `rpc=33` (`Q1 ch=200` dropped), `Q4` `1..900` served, same post-HS3 `nvram_io.c:2107` (`code=-9, 0x0a81`, `sys=(9,0)`, `rchnum=0x00018073`) fired after op `900`, `AT\r` x2 `0 B` RX (`AP_BUSY=0x30`); **static root cause + `1e0141ed2` fix:** stock `/vendor/bin/ccci_fsd` maps `Q:` (`0x51`) to writable `/data/vendor_de/md` (and `R:` `0x52` to RO `/vendor/etc/md`), whereas `Z:` `-9` ops already match stock `ENOENT -> -9`; `1e0141ed2` serves `Q:` as volatile RAM scratch (`"scratch:q"`) alongside real `Z:/X:/Y:/V:`; **`17:53Z` (`18:53 CET`) `1e0141ed2` live probe** blocked pre-MD1-release (`failed to parse LK SMEM layout (-2)` at `[1380.959980]`) because post-power-off `boot_id f7c0f2ba-512e-43bb-9ed4-7def0e404e65` (`18:29:32 CET`) is in `atag,boot` `bootmode=0x8` (`KPOC`), where LK skips populating `nc_smem_layout` in `ccci_tag_mem` ([MODEM-GPS-NFC.md](MODEM-GPS-NFC.md#33-static-root-cause-analysis-of-post-hs3-nvram_ioc2107--q-0x51-scratch-fix-97-2026-12-18), [status-details.md](status-details.md#2026-12-18--97-static-root-cause-nvram_ioc2107--q-0x51-volatile-scratch-fix)) | `#94`: standalone/post-HS3 soak; `#97`: normal reboot (`bootmode=0`) so LK populates `ccci_tag_mem`, then run single live probe on `out/modem-modules/` (`1e0141ed2`) |
| 🔴 | GPS/GNSS | MT6631 CONNSYS, needs vendor WMT/STP + `mnld`, no `/sys/class/gnss` | #91: Step 1 `mtk_gnss_stp_probe` hardened + design reviewed (host-only, not run; live test deferred until mobile data works; [MODEM-GPS-NFC.md](MODEM-GPS-NFC.md#6-host-only-review-of-wmtstp-gnss-design--probe-hardening-2026-12-18-91)) |
| 🟡 | NFC | `slmnfc` `3-0028`, NCI 2.0 `CORE_RESET`/`CORE_INIT`/`RF_DISCOVER` `status=0x00` (#58) | Tag read when a tag is available (#92) |
| ⚪ | IR blaster | `irtx_pwm` unused, no driver (#41) | Hardware presence unconfirmed |

## 🔊 Media and sensors

| | Area | State | Open |
|---|---|---|---|
| ✅ | Audio | Speaker + earpiece + AMIC (`rms 13.6–17.8`, 11× on haptic), `mt6369-accdet`+`fsa4480` (#27, #46) | USB-C analog headset plug |
| ✅ | Camera rear main | `s5khm2sp` 108 MP `0x1ad2`, `4000×3000 BA10` `bits [9:0]`, `rotation=270`; `libcamera 0.7.2` SoftISP (`DebayerCpu` & PowerVR `DebayerEGL`) + 3A + PipeWire/portal live; `95 s` full-res `374` fr, `0` IMU SPI timeouts (`#50`, `#59`, `#67`, `#72` closed) | Optional owner viewfinder / colour check |
| ✅ | Camera front | `s5kgd1sp` 32 MP `0x0841`, `3280×2464 BA10`, `rotation=90`; `libcamera 0.7.2` SoftISP `DebayerCpu` + 3A + PipeWire `15/15` live (`#51`, `#59`, `#67` closed) | Optional owner viewfinder / colour check |
| ✅ | Camera night vision | `imx350` 20 MP `0x0350`, `2592×1936 Y10`/`R10` raw mono (no debayer), IR LED response, `rotation=270`; `libcamera` + PipeWire exposed (`#52`, `#59`, `#67` closed) | Optional owner viewfinder check |
| ✅ | Camera ultrawide | `imx355` 8 MP `0x0355`, `3280×2464 RG10`, `rotation=270`; `libcamera 0.7.2` SoftISP `DebayerCpu` `3276×2464` + 3A + PipeWire live; `95 s` full-res `556` fr, `0` IMU SPI timeouts (`#53`, `#55`, `#59`, `#67`, `#72` closed) | Optional owner viewfinder / colour check |
| ✅ | Flash, torch, IR LED | `sgm3140` `white:flash`, `leds-gpio` `ir:torch`, default off (#33) | |
| ✅ | Sensors | `sh5001` IMU + `mmc5603` mag live with mount matrices, `AUTO_SR` polarity, `-524288` offset; `0` `spi2` timeouts during `190 s` full-res camera capture; `#73` compiled-in convergent-read fix verified (`44/2700 → 0/4000` sysfs + `0/2000` 200 Hz buffer across `1394` `0x0000`/`0xFFFF` crossings) (#49, #61, #63, #64, #72, #73 closed; [SENSORS.md](SENSORS.md)) | 4-pose rotation — owner (runbook §1) |
| 🟡 | Battery, charger | `mt6375-battery` + HK2 pack NTC `27.9 °C` (`30.8 °C` earlier); `CHG_VCHG 0x37` (4.45 V), `CHG_AICR 0x32`/`0x6e` (1.3/2.8 A TCPM-synced, 0 OCP bounces); `7.3.8-gbaaaa3604772` `13:20` `99%`/`Charging` (`192 mA` taper > `150 mA` IEOC) → `13:25:04` `upower` `100%`/`fully-charged` (`4.452 V`), `13:51` live `Full`/`100 %` (`4.451 V`, `0–2 mA`, `charge_type=N/A`) (#24, #43, #62, #65, #69, #70); `i2c-5 @ 0x1a` BM ACKs (no mainline GM30); `charge_enable 1→0` holds `100 %` 40.7 s | One timed unplug capture at next cable disconnect (#69) |
| ✅ | PMIC ADC | `MT6363` `iio:device1` 16/16 ch read cleanly (`0` timeouts/`-EIO`/stuck-ADC, `#74` closed; [PMIC.md](PMIC.md)): ✅ populated `sys_sns_v` (`4.468 V`), `tref_v` (`1.829 V`), `chip`/`vcore`/`vproc`/`vgpu_temp` (`1473–1490`), `cdt_v` (`484`), `in1_v` (`0.926 V` NTC); 🟡 unwired on board: `bat_adc`/`batt_temp` (on MT6375), `in2_v`–`in7_v` (~`13.5 mV` floor) | |
| ⚪ | Camera AF / EEPROM | Idle: all NACK (rails off). `VCAMIO` only: `i2c-2 @ 0x50` ACK with data, `i2c-8 @ 0x50` ACK all `0xff`, `i2c-4 @ 0x51` / `i2c-7 @ 0x50` NACK ([CAMERA.md](CAMERA.md)). VCM AF not probed with powered rails | |
| ⚪ | Secondary audio ICs | `aw883xx@34`, `rt5512`, `gate_ic@11`, `wl28661d`, `rt6160` NACK | |
| ✅ | Vibrator | `regulator-haptic` → `FF_RUMBLE`, `use_count 0→1→0` (#36) | |
| ✅ | Notification LED | `GPIO115` `leds/red`, default off, charging trigger (#38) | |

## 🚫 Not fitted

Barometer · hall · SAR · ALS/PS (`stk3a5x` `0x46` NACK) · camera EEPROMs + AF VCM · secondary PA · `rt5512` · `gate-ic` · `wl28661d` · `rt6160` · `cap_touch_tls` · `aw2013` · `vcp@1ec00000` driver · `irtx_pwm` consumer · 3.5 mm jack · eSIM · SPI NOR / eMMC boot for SD.

## 🔗 Docs

[Measurements](status-details.md) · [DT binding](DT-BINDING.md) · [Boot reset](BOOT-RESET-ANALYSIS.md) · [Watchdog](WATCHDOG.md) · [Rootfs](ROOTFS.md) · [Apps](APPS.md) · [Storage](STORAGE.md) · [Display](DISPLAY.md) · [Rear touch](REAR-TOUCH.md) · [GPU](GPU-STATUS.md) · [Agent runtime](AGENT-RUNTIME.md) · [Audio](AUDIO.md) · [Cameras](CAMERA.md) · [Sensors](SENSORS.md) · [Battery](BATTERY.md) · [Bluetooth](BLUETOOTH.md) · [Modem/GPS/NFC](MODEM-GPS-NFC.md) · [Modem live-probe pre-flight](MODEM-LIVE-PROBE-PREFLIGHT.md) · [Fingerprint](FINGERPRINT.md) · [HWRNG](HWRNG.md) · [PMIC](PMIC.md) · [USB OTG](USB-OTG.md) · [Owner verification](OWNER-VERIFICATION-RUNBOOK.md) · [Issues](https://github.com/omnipha/linux-mediatek-mt6855/issues)

Firmware and calibration stay on the device. Not an installer: flashing can brick the phone.
