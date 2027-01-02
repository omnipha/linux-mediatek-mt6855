<div align="center">

# 📱 Cubot KingKong 11 · `kingkong-11`

![Model](https://img.shields.io/badge/model-KINGKONG__11-1F4E79)
![SoC](https://img.shields.io/badge/SoC-Dimensity%207025%20(MT6855)-F47920)
![State](https://img.shields.io/badge/state-debian%20session%20live-brightgreen)

</div>

✅ works · 🟡 partial · ⚪ not fitted / no driver · 🔴 blocked

One unit, kernel `7.3.8-g7422c739310e` live (clean reboot `c0ec119f`, booted 2026-12-30 08:16 CET; earlier `314ebb27` / `255ae19e` / `7.3.8-g207d2909935a` / `5baab1cd` / `a48c1d91` / `7.3.8-ge66c25f6df57` / `7.3.8-g0bf195b54792` / `7.3.8-00053-g726a153aa19a`). Details in the linked docs.

[⬅ Overview](../../README.md) · [Measurements](status-details.md) · [Issues](https://github.com/omnipha/linux-mediatek-mt6855/issues)

## 🧱 Core

| | Area | State | Open |
|---|---|---|---|
| ✅ | Boot | Mainline boots from `boot_a`; stock `vendor_boot_a`/`dtbo_a` untouched; built-in DTBO overlay binds board nodes (#48); `build-kingkong11.sh` requires `--root` and `kingkong-11-kernel-update` unconditionally enforces real `root=` (rejects missing/`/dev/ram*`, `97c993403`), `BLKFLSBUF`+`O_DIRECT` byte-identical readback + embedded release (#111, #112) | |
| ✅ | Storage | UFS 3.1 256 GB, `ufshcd-mtk` `rc=0`, rootfs `ext4 rw`, logs in `expdb` | |
| 🟡 | Storage (microSD) | UHS-I SDR104 200 MHz, `/dev/mmcblk0p1` 14.4 GiB present on current boot, `mkfs.vfat`+`mkfs.ext4`+R/W pass (`#35` closed) | Tray hot-plug at next natural removal (#82) |
| ✅ | PMIC | MT6363/MT6369/MT6685 on `spmi-mtk`; Stage B/C CONNSYS handoff live, `0` raw-SPMI calls (#45) | |
| ✅ | RTC | `mt6685-rtc` `/dev/rtc0`, ticking | |
| 🟡 | Time sync | `chrony` `4.9-3` enabled + active, `NTPSynchronized=yes` (stratum 3); `systemd-timesyncd` removed; `kingkong-11-rootfs-sync` updated + installed ([status-details.md](status-details.md)) | #120: reboot persistence after next owner-approved reboot |
| 🟡 | Entropy | `mtk-sec-rng` live via module smoke test (`arm,sec-rng` SMC `0x8200026a`, `rng_current=mtk-sec-rng`, `quality=900`): 1 MiB `/dev/hwrng` read passed (`50.75 KiB/s`, `65536/65536` unique 16 B blocks, `entropy=7.99981`, [HWRNG.md](HWRNG.md)) | #83: enable in defconfig & verify across-reboot bind on next kernel build |
| ✅ | Rootfs | Debian `forky` ext4 208 GiB, `deck` `NRestarts=0`; hostname `mb017` (`KK11_HOSTNAME` default in `build-kingkong11.sh` + `kingkong-11-rootfs-sync`, [ROOTFS.md](ROOTFS.md)) | #121: next build/sync confirms persistence |
| 🟡 | Journald | Persistent `SystemMaxUse=512M` + `SystemKeepFree=4G` ([journald-persistent.conf](journald-persistent.conf)), verified on `7.3.8-g207d2909935a` / `a48c1d91`: `190.6M / 512M` (`321.3M` free, `38` files, `155G` `/` free), `22` boots kept (`-21` oldest, `2026-12-20 21:28`), boot `0` early kernel+daemon intact (`6423` / `4708` lines; [status-details.md](status-details.md)) | Pre-fix `2026-12-20 18:12` logs unrecoverable (old `128M` cap); reset cause unproven |
| ✅ | Agent runtime | `node v24.24.0`, cold-boot WLAN SSH, `apt`, 12 h soak healthy | |
| 🟡 | Boot stability | `#119` fix `7.3.8-g7422c739310e` (`7422c7393`) live on `c0ec119f` (`2026-12-30 08:16 CET`): **`>= 48 h` soak milestone PASSED** (`2027-01-01T07:16:32Z` reached; `190` samples, `parse_errors=0`, `out_of_order=0`, `1` boot id `c0ec119f`, `max_uptime_s=172869` / `48.02h`, `reset_detected=0`, `alert_samples=0`, `wdt_nonzero=0`, `pstore_fs=0`, `pstore_systemd=3` unchanged, `0` failed units, `wwan0` `rx_errors=0`); explicit §8.0 hand-off `PASS` (`8/8`, `ready=True`); Stage 13 warns on stale default `out/dist` bundle (`--preflight-dist-dir` omitted → `FAIL boot_img`); live journal `crit` (`517.8MiB/512M`, `101.1%`, `unclean=5`, `2G` drop-in not installed; [runbook](ISSUE-119-NEXT-CYCLE-RUNBOOK.md), [status-details.md](status-details.md)) | `#119` **OPEN**: separate owner approvals §8 `(a)` journald `2G`+restart → `(b)` optional Wi-Fi swap/reload → `(c)` `boot_a` flash → `(d)` reboot; `#113` cold boots; MT6363 datasheet / LK `bootreason` |
| ✅ | Thermal | 21 LVTS zones, 3 cooling devices, closed-loop clamp verified | |
| ✅ | Watchdog | `mtk_wdt` 60 s (`31 s` HW, 15 s RR kicker), `WDT_STA`/`WDT_NONRST_REG` debugfs + `bootstatus`, `ddr_rsv=1` (`WDT_NONRST_REG2[3:0]=0x6` DDR-reserve handshake + initramfs `expdb` consumption) retains `ramoops`/`pstore` (`console-ramoops-0` `262,132 B` + `pmsg-ramoops-0` `80 B`, archived by `systemd-pstore`), panic (`0x40002000`) & 31 s bite (`0x48002000`) → clean boot, 12 h soak + `190 s`/`240 s` captures `0` reboots (`#71`, `#72`, `#75` closed; [WATCHDOG.md](WATCHDOG.md)) | |

## 🖥️ Display and input

| | Area | State | Open |
|---|---|---|---|
| ✅ | Display (front) | DRM/KMS/DSI/DSC 1080×2400 @60 Hz, PWM `0..1023`, DPMS, no `flip_done` timeouts (#60); `lcd-backlight` parented to `card0-DSI-1`, `deck` slider drives front (`805→14→799`), rear held `12/16` (#68); `kingkong11-screen-idle` versioned, `300 s` blank / `5.9 ms` wake, `event3` rebind safe, `99.99%→0.1%` CPU (#78 closed; [DISPLAY.md](DISPLAY.md)) | Optional owner visual slider check |
| 🟡 | Display (rear tiny LCD) | ST77916 360×360 on `spi0.0` (`hxytech-spi-lcd`), `/dev/fb1` present, backlight `12/16`, `card2-SPI-1` `connected`/`enabled` (#54 closed) | Software capture + short visual OK at next look (#84) |
| 🟡 | GPU | IMG BXM-8-256, `pvrsrvkm_mt6855` DDK `1.15@6133110`, Vulkan 1.1.170 WSI, `keel` GLES2 on `renderD128`, `zwp_linux_dmabuf_v1` v5, live `/proc/pvr/status` OK `HWR=0`; module now built + staged by every kernel install, vermagic-verified by OTA and `gpu-init` fails loudly without it (#98 closed; #17, #77 closed); `llama.cpp` `b10809` Vulkan patched (`0001`+`0002`, `BK=8` `Q8_0`/`F32`/`F16`, `mmv<=1`, `f32acc`, `no-async`, `no-subgroups`): `20/20` cos `0.999843–0.999948` vs CPU `fa=off`, `dHWR=0`, `1.61–5.73×` faster than `f581a8947`, still `1.38–1.47×` slower than `-t 4` CPU at `302–492` tok (`3.27×` med on short strings; opt-in, CPU default, #122) | Open-source path (#85); opt-in GPU embeddings still slower than CPU (#122). Desktop GPU works |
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
| 🟡 | USB (host) | `7.3.8-g207d2909935a` live (boot `36fba012`, `207d2909935a` `#114` `role_lock` + `usb_lock_device` fixes, `0` panics); `0bf195b54792` previously passed `05e3:0756` → `sdd` (`2×` `host↔device`); `85-kingkong11-usb1-power.rules` keeps `usb1` + `musb-hdrc.2.auto` `power/control=on`, `runtime_status=active` (overrides `60-autosuspend.rules`, `usb1` `wakeup=disabled`, `musb-hdrc.2.auto` `wakeup=enabled`); boot `0bda:b812` `-71` (`0xc4`/`0x4e0`, `probe=0`, `0` `Babble`) traced to `rtw88_usb` `switch_usb_mode=Y` writing `REG_PAD_CTRL2` (`0x00c4`) to switch to USB3 ([status-details.md](status-details.md)) | `#114` owner OTG retest (try `rtw88_usb.switch_usb_mode=0` on USB2-only port + babble/SD-reader); `#111`/`#88` owner physical media read + unplug + passive-OTG (`Rd`) UI check |
| ✅ | Bluetooth | `hci0` `UP RUNNING`, BT 5.4, BLE scan 9+ peers (#47) | |
| 🔴 | FM radio | MT6631 block, no antenna path, no driver (#44) | #89: Step 1 `mtk_fm_stp_probe` implemented (host-only, not run; live test deferred until mobile data works) |
| 🟡 | Modem, cellular | Gen97 5G (`7.3.8-g207d2909935a` live, cold boot `255ae19e` `#97` first gate PASS — `121/121` `.ko` unanimous vermagic, `wwan0` `UP`, `204` `0.31 s`, `rx_bytes` `2513203→2519730` `+6527 B`, `0` errs/drops, `mmcli` `connected` `lte`/`attached`/`40%`, NM `kingkong11-mobile-data` `activated` `autoconnect=yes`, `wlan0` metric `600` < `wwan0` metric `700`, `0` failed units, `/sys/fs/pstore` empty, cold-boot `mtk_md1_boot` probes `= 1`; prior boot `5baab1cd` `phase-c-112` `12/12` `206` `+2,506,275 B`, `a48c1d91` `#107` closed, `0x8→0x0` `#109` closed); persistent `kingkong-11-modem.service` (`mtk-at-bridge.ko` `ttyMTMD0/1`, `aid=0` EN-DC + `aid=1` EDGE, `AcT=13→7`), Chatty SMS loopback `1/1` (`#108`), MM call dial/hangup OK, `callaudiod` active; `#103(1)-(3)` cold-boot verified with `#104` daemon (`6ac6bbc4c`, `3/3` recycle `201→300`/`401→500`/`601→700`, `#104` closed); Slot 2 major protocol 1 **LTE/5G EN-DC (`act=13`) live on `wwan0`** ([MODEM-GPS-NFC.md §50](MODEM-GPS-NFC.md#50-ateapnact-deactivatereactivate-dl-stall-root-cause--fix-2026-12-26-104), [status-details.md](status-details.md)) | #103(4): Wi-Fi-off post-KPOC + inbound Telegram (owner); #100: MD1 speech real-call check |
| 🔴 | GPS/GNSS | MT6631 CONNSYS, needs vendor WMT/STP + `mnld`, no `/sys/class/gnss` | #91: Step 1 `mtk_gnss_stp_probe` hardened + design reviewed (host-only, not run; live test deferred until mobile data works; [MODEM-GPS-NFC.md](MODEM-GPS-NFC.md#6-host-only-review-of-wmtstp-gnss-design--probe-hardening-2026-12-18-91)) |
| 🟡 | NFC | `slmnfc` `3-0028`, NCI 2.0 `CORE_RESET`/`CORE_INIT`/`RF_DISCOVER` `status=0x00` (#58) | Tag read when a tag is available (#92) |
| ⚪ | IR blaster | `irtx_pwm` unused, no driver (#41) | Hardware presence unconfirmed |

## 🔊 Media and sensors

| | Area | State | Open |
|---|---|---|---|
| 🟡 | Audio | Card `mt6855-mt6369` (`7.3.8-g207d2909935a` cold boot `255ae19e` PASS — full `#105`/`#116`/`#117`/`#100` stack unattended, `121/121` `.ko` unanimous vermagic, `0 [mt6855mt6369]`, `11 links`, `Playback_1..3`+`Capture_1..2`+`Hostless_Speech`+`Capture_Mono_1` `hw:0,10`, `DL1` first in `dais`, `Headset Jack`, `aw88395 6-0035` first-try probe `0` `reg update failed`/`-6`, `5× start success`, `kingkong-11-speech` `active`, `/dev/ccci_aud`+`/dev/ccci_raw_audio` present, `0xafa0→0x2fa0→0xaf70` ready, Deck/`keel` `active`, `0` audio Oops/BUG/WARNING; fresh-boot smoke: `Capture_Mono_1` `hw:0,10` & `UL2` `hw:0,4` `16 kHz` `S16_LE`/`S32_LE` `1000 Hz` (`low8_nz=0`, `dup16=0`), `DL1` `hw:0,0` `S32_LE` `48 kHz` `RUNNING` (`asys_isr +8`), `313/313` host tests OK; `#118` non-call full-duplex `Capture_Mono_1`+`DL2` (`16/8 kHz`, `xruns=0/0`, `m1k=14127.9` vs `m1.5k=8.1`, `md_rx_rms=13407.9`), MM D-Bus helper, OpenClaw `runuser` (`5585 ms`), and `EX_CONFIG=78` verified ([PHONE-AGENT.md](PHONE-AGENT.md)); `#105`/`#116`/`#117` closed; earlier `5baab1cd` full matrix + `a48c1d91` `2×` recovery + `7.3.8-g0bf195b54792` `10/10` speech ctls/UCM2/`P2W` WB+NB; 8× CSFB calls still `0` `+ESPEECH:`/`0xaf90`/`0xaf75`/`UL1`, [MODEM-GPS-NFC.md §47](MODEM-GPS-NFC.md#47-owner-free-voicemail-ef_mbdn1-connected-call-speech-probe-2026-12-21-100), [status-details.md](status-details.md)) | #100: live-speech call (`+ESPEECH:`/`0xaf90`/`0xaf75`, owner); #118: owner `GEMINI_API_KEY` + allowlist + 30 s live MT call; `callaudiod 0.1.99` `EnableSpeaker` vs PipeWire 1.6; `Playback_2` warning; USB-C headset plug |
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

[Measurements](status-details.md) · [DT binding](DT-BINDING.md) · [Boot reset](BOOT-RESET-ANALYSIS.md) · [Watchdog](WATCHDOG.md) · [Rootfs](ROOTFS.md) · [Apps](APPS.md) · [Storage](STORAGE.md) · [Display](DISPLAY.md) · [Rear touch](REAR-TOUCH.md) · [GPU](GPU-STATUS.md) · [Agent runtime](AGENT-RUNTIME.md) · [Phone agent](PHONE-AGENT.md) · [Audio](AUDIO.md) · [Cameras](CAMERA.md) · [Sensors](SENSORS.md) · [Battery](BATTERY.md) · [Bluetooth](BLUETOOTH.md) · [Modem/GPS/NFC](MODEM-GPS-NFC.md) · [Modem live-probe pre-flight](MODEM-LIVE-PROBE-PREFLIGHT.md) · [Fingerprint](FINGERPRINT.md) · [HWRNG](HWRNG.md) · [PMIC](PMIC.md) · [USB OTG](USB-OTG.md) · [Owner verification](OWNER-VERIFICATION-RUNBOOK.md) · [Issues](https://github.com/omnipha/linux-mediatek-mt6855/issues)

Firmware and calibration stay on the device. Not an installer: flashing can brick the phone.
