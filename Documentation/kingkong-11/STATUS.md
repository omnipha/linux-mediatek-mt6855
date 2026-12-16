<div align="center">

# 📱 Cubot KingKong 11 · `kingkong-11`

![Model](https://img.shields.io/badge/model-KINGKONG__11-1F4E79)
![SoC](https://img.shields.io/badge/SoC-Dimensity%207025%20(MT6855)-F47920)
![State](https://img.shields.io/badge/state-debian%20session%20live-brightgreen)

</div>

✅ works · 🟡 partial · ⚪ not fitted / no driver · 🔴 blocked

One unit, kernel `7.3.8-gbaaaa3604772` and earlier. Details in the linked docs.

[⬅ Overview](../../README.md) · [Measurements](status-details.md) · [Issues](https://github.com/omnipha/linux-mediatek-mt6855/issues)

## 🧱 Core

| | Area | State | Open |
|---|---|---|---|
| ✅ | Boot | Mainline boots from `boot_a`; stock `vendor_boot_a`/`dtbo_a` untouched; built-in DTBO overlay binds board nodes (#48) | |
| ✅ | Storage | UFS 3.1 256 GB, `ufshcd-mtk` `rc=0`, rootfs `ext4 rw`, logs in `expdb` | |
| 🟡 | Storage (microSD) | UHS-I SDR104 200 MHz, `/dev/mmcblk0p1` 14.4 GiB, `mkfs.vfat`+`mkfs.ext4`+R/W pass (`#35` closed) | Tray hot-plug — owner (runbook §3) |
| ✅ | PMIC | MT6363/MT6369/MT6685 on `spmi-mtk`; Stage B/C CONNSYS handoff live, `0` raw-SPMI calls (#45) | |
| ✅ | RTC | `mt6685-rtc` `/dev/rtc0`, ticking | |
| 🔴 | Entropy | No TRNG in TF-A; `/dev/hwrng` `-ENODEV` (#39) | Blocked on TF-A |
| ✅ | Rootfs | Debian `forky` ext4 208 GiB, `deck` `NRestarts=0` | |
| ✅ | Agent runtime | `node v24.22.2`, cold-boot WLAN SSH, `apt`, 12 h soak healthy | |
| ✅ | Thermal | 21 LVTS zones, 3 cooling devices, closed-loop clamp verified | |
| ✅ | Watchdog | `mtk_wdt` 60 s (`31 s` HW, 15 s RR kicker), `WDT_STA`/`WDT_NONRST_REG` debugfs + `bootstatus`, `ddr_rsv=1` (`WDT_NONRST_REG2[3:0]=0x6` DDR-reserve handshake + initramfs `expdb` consumption) retains `ramoops`/`pstore` (`console-ramoops-0` `262,132 B` + `pmsg-ramoops-0` `80 B`, archived by `systemd-pstore`), panic (`0x40002000`) & 31 s bite (`0x48002000`) → clean boot, 12 h soak + `190 s`/`240 s` captures `0` reboots (`#71`, `#72`, `#75` closed; [WATCHDOG.md](WATCHDOG.md)) | |

## 🖥️ Display and input

| | Area | State | Open |
|---|---|---|---|
| ✅ | Display (front) | DRM/KMS/DSI/DSC 1080×2400 @60 Hz, PWM `0..1023`, DPMS, no `flip_done` timeouts (#60); `lcd-backlight` parented to `card0-DSI-1`, `deck` slider drives front (`805→14→799`), rear held `12/16` (#68); `kingkong11-screen-idle` versioned, `300 s` blank / `5.9 ms` wake, `event3` rebind safe, `99.99%→0.1%` CPU (#78 closed; [DISPLAY.md](DISPLAY.md)) | Optional owner visual slider check |
| 🟡 | Display (rear tiny LCD) | ST77916 360×360 on `spi0.0`, `/dev/fb1`, backlight `12/16`, `keel` scanout (#54) | Owner visual check |
| 🟡 | GPU | IMG BXM-8-256, `pvrsrvkm_mt6855`, Vulkan WSI live, 60 FPS, `HWR=0` (#17); `#77` closed: `keel` GLES2/PowerVR live on `renderD128` (`zwp_linux_dmabuf_v1` v5, `25–38%` GPU util on `wl_shm` repaint, APM `0%`, `HWR=0`) | Upstream Mesa Volcanic |
| ✅ | Desktop apps | 10 GNOME mobile apps (`gnome-console`, `gnome-text-editor`, `gnome-calculator`, `gnome-clocks`, `gnome-calendar`, `gnome-contacts`, `gnome-weather`, `nautilus`, `gnome-snapshot`, `loupe`) + `librsvg2-common` installed via `apt` (`forky`); post-reboot verified (`21:07:20` boot, `10/10` persist, `should_show=10`, `10/10` launched on `wayland-0` using `GskVulkanRenderer` under `keel` `WLR_RENDERER=gles2`, `HWR=0`, `deck` `NRestarts=0`, [APPS.md](APPS.md)) | Optional Flatpak/Flathub follow-up |
| 🟡 | Touch (front) | ICNL9922C `spi3.0` (`input3`/`event3`), 1080×2400, 10 slots; `7.3.8-gbaaaa3604772` (`baaaa3604`) cold-boot verified (`try 1`: `72,816 B` `crc32=0xdd24d47e`, `fw_id=0x9965 fw_ver=0x010a`), `5/5` DPMS Off→On reloads on try 1 (`0.859–1.050 s`, `5/5` `read_ok`, `0` `read_err`), & `20/20` synthetic `int_pin_test` pulses (`20/20` `irq_fired`/`read_ok`, `0` missed/`read_err`, `spi3.0` `0` errors; vs `15cebd2fe` `3/3` cold-boot fail, `3/5` DPMS try-1 fail, `20/20` INT `read_err`); bounded logger + `9/9` synthetic parser tests added (`front_touch_logger.py`) | ≥2,000 real physical front-touch events without a dead window (`#76`; corner coords, 2-finger MT — owner, runbook §6) |
| 🟡 | Touch (rear) | Hynitron CST816x `6-0015` (`event3`), `ABS_X/Y` `0..359`, `WL_OUTPUT=SPI-1` (`#57` closed) | Rear-glass finger touch — owner (runbook §2) |
| ✅ | Keys | `mtk-kpd` `event0` (volume up/down, power), `gpio-keys` `event1` (`KEY_F1`), `mt6363-keys` `event2`; owner confirms volume works (#40) | |
| 🔴 | Fingerprint | Goodix G3S on `spi1.0`, unbound (#37) | Blocked on vendor TEE/TA |

## 📡 Connectivity

| | Area | State | Open |
|---|---|---|---|
| ✅ | Wi-Fi | MT6631, auto-reconnect, RF cal pass, 638 s soak (#45) | |
| 🟡 | USB (device/gadget) | CDC-ECM + CDC-ACM gadget SSH; `#79` post-fix unattached reboot verified on `7.3.8-gbaaaa3604772` (`boot_id 0d2bb13a-9dd5-436a-9786-a4d766e948c0`, `uptime -s 2026-12-16 15:14:13`, `41 s` reboot): `0` `/dev/console` locks, `0` `ttyGS0` `agetty` while UDC `not attached`, `0` PID 1 deadlock | Host-attached `usb0` CDC-ECM SSH & `ttyGS0` getty when UDC `configured` (unverified; `#79`) |
| 🟡 | USB (host) | TCPC `SNK_READY`, `port0-partner` 1.5 A, `device→host→device` verified (`#42`/`#25` closed) | OTG peripheral + VBUS boost — bench hardware (runbook §4) |
| ✅ | Bluetooth | `hci0` `UP RUNNING`, BT 5.4, BLE scan 9+ peers (#47) | |
| 🔴 | FM radio | MT6631 block, no antenna path, no driver (#44) | Deferred (no antenna path) |
| 🔴 | Modem, cellular | Gen97 5G, `md1img_a/b` present, SIM1 inserted; no mainline CCCI/DPMAIF/CCMNI/RIL (#66) | Deferred upstream |
| 🔴 | GPS/GNSS | MT6631 CONNSYS, needs vendor WMT/STP + `mnld` | Deferred upstream |
| 🟡 | NFC | `slmnfc` `3-0028`, NCI 2.0 `CORE_RESET`/`CORE_INIT`/`RF_DISCOVER` `status=0x00` (#58) | Tag tap on bench |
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
| 🟡 | Battery, charger | `mt6375-battery` + HK2 pack NTC `27.9 °C` (`30.8 °C` earlier); `CHG_VCHG 0x37` (4.45 V), `CHG_AICR 0x32`/`0x6e` (1.3/2.8 A TCPM-synced, 0 OCP bounces); `7.3.8-gbaaaa3604772` `13:20` `99%`/`Charging` (`192 mA` taper > `150 mA` IEOC) → `13:25:04` `upower` `100%`/`fully-charged` (`4.452 V`), `13:51` live `Full`/`100 %` (`4.451 V`, `0–2 mA`, `charge_type=N/A`) (#24, #43, #62, #65, #69, #70); `i2c-5 @ 0x1a` BM ACKs (no mainline GM30); `charge_enable 1→0` holds `100 %` 40.7 s | Timed physical cable-unplug ±1 % / ≥30 s (`status=Discharging`) — owner (runbook §5) |
| ✅ | PMIC ADC | `MT6363` `iio:device1` 16/16 ch read cleanly (`0` timeouts/`-EIO`/stuck-ADC, `#74` closed; [PMIC.md](PMIC.md)): ✅ populated `sys_sns_v` (`4.468 V`), `tref_v` (`1.829 V`), `chip`/`vcore`/`vproc`/`vgpu_temp` (`1473–1490`), `cdt_v` (`484`), `in1_v` (`0.926 V` NTC); 🟡 unwired on board: `bat_adc`/`batt_temp` (on MT6375), `in2_v`–`in7_v` (~`13.5 mV` floor) | |
| ⚪ | Camera AF / EEPROM | All 8 stock nodes NACK — no VCM AF, no OTP calibration | |
| ⚪ | Secondary audio ICs | `aw883xx@34`, `rt5512`, `gate_ic@11`, `wl28661d`, `rt6160` NACK | |
| ✅ | Vibrator | `regulator-haptic` → `FF_RUMBLE`, `use_count 0→1→0` (#36) | |
| ✅ | Notification LED | `GPIO115` `leds/red`, default off, charging trigger (#38) | |

## 🚫 Not fitted

Barometer · hall · SAR · ALS/PS (`stk3a5x` `0x46` NACK) · camera EEPROMs + AF VCM · secondary PA · `rt5512` · `gate-ic` · `wl28661d` · `rt6160` · `cap_touch_tls` · `aw2013` · `vcp@1ec00000` driver · `irtx_pwm` consumer · 3.5 mm jack · eSIM · SPI NOR / eMMC boot for SD.

## 🔗 Docs

[Measurements](status-details.md) · [DT binding](DT-BINDING.md) · [Boot reset](BOOT-RESET-ANALYSIS.md) · [Watchdog](WATCHDOG.md) · [Rootfs](ROOTFS.md) · [Apps](APPS.md) · [Storage](STORAGE.md) · [Display](DISPLAY.md) · [Rear touch](REAR-TOUCH.md) · [GPU](GPU-STATUS.md) · [Agent runtime](AGENT-RUNTIME.md) · [Audio](AUDIO.md) · [Cameras](CAMERA.md) · [Sensors](SENSORS.md) · [Battery](BATTERY.md) · [Bluetooth](BLUETOOTH.md) · [Modem/GPS/NFC](MODEM-GPS-NFC.md) · [Fingerprint](FINGERPRINT.md) · [HWRNG](HWRNG.md) · [PMIC](PMIC.md) · [USB OTG](USB-OTG.md) · [Owner verification](OWNER-VERIFICATION-RUNBOOK.md) · [Issues](https://github.com/omnipha/linux-mediatek-mt6855/issues)

Firmware and calibration stay on the device. Not an installer: flashing can brick the phone.
