<div align="center">

# 📱 Cubot KingKong 11 · `kingkong-11`

![Model](https://img.shields.io/badge/model-KINGKONG__11-1F4E79)
![SoC](https://img.shields.io/badge/SoC-Dimensity%207025%20(MT6855)-F47920)
![State](https://img.shields.io/badge/state-debian%20session%20live-brightgreen)
![Units](https://img.shields.io/badge/measured%20on-1%20unit-lightgrey)

[⬅ Back to overview](../../README.md) · [🔬 Full measurements](status-details.md) · [💿 Debian rootfs](ROOTFS.md) · [🖥️ Display](DISPLAY.md) · [🎮 GPU](GPU-STATUS.md) · [🤖 Agent runtime](AGENT-RUNTIME.md)

</div>

✅ works · 🟡 partial · ⚪ not measured · 🔴 blocked

Measured on one unit, kernel `7.3.8-gfaefd9f1b96e` and earlier. Results do not transfer to other units or models.

state: 2026-12-14 Debian `deck` session live on clean 1080×2400 panel (`NRestarts=0`, Wi-Fi, touch, backlight/DPMS); #17 GPU **GPU-composited `keel` (`WLR_RENDERER=gles2`) + zero-copy `zwp_linux_dmabuf_v1` + Vulkan 1.1.170 Wayland WSI + GPUEB DVFS (`390–950 MHz`) + full-rail Active PM (`APM=1`) + `s2idle` suspend/resume**; #19 **MT6855 LVTS 21-sensor AP+MCU thermal zones + `mt6855-gpu` thermal cooling device (`950→720→480→390 MHz` on `gpu1`/`gpu2` `65/75/85 °C` trips, `105 °C` critical) LIVE ON SILICON & cold-boot verified** (`7.3.8-gfaefd9f1b96e`: `21/21` LVTS zones `0/210` read errors, `35.5–38.4 °C` idle vs `37 °C` MT6375 PMU ADC; closed-loop two-stage clamp `950→720→480 MHz` + auto-unclamp verified under sustained `glmark2 terrain`, unclamped 4-scene Score **212** / `terrain` **49 FPS**, `vkcube` **975.5 FPS IMM**, `HWR=0`, `NRestarts=0`); Track L1 Mesa `main` (`dbfb907`) Volcanic blocked upstream; open: upstream Volcanic Mesa/firmware.

**Breakthrough (2026-12-13, ~19:00):** owner confirmed the native Debian session works end-to-end on the panel — crisp lockscreen, touch unlock, correct clock. Screenshots: `images/screen-lockscreen-time-correct-2026-12-13.png`, `images/screen-unlocked-session-2026-12-13.png` (grim, unlocked app grid). Lock/PIN disabled by owner request (dconf `require-unlock`/`lock-screen` = false, see ROOTFS.md).

## 🧱 Core

| | Area | State | Open |
|---|---|---|---|
| ✅ | Boot | Mainline boots from `boot_a`, returns to Preloader for recovery | |
| ✅ | Storage | UFS 3.1, 256 GB, 6 LUNs, logs persist in `expdb` | |
| ✅ | Persistent rootfs | Debian `forky` ext4, 208 GiB, `deck` boots cleanly (`NRestarts=0`, VT7 auto-recovery, [proof](images/deck-restart-vt7-recovery-2026-12-13.png)) | |
| ✅ | Agent runtime | `node v24.22.2`, `git 2.53.0`, `curl 8.24.0-rc2`, 8 GiB swap, `Linger=yes`, cold-boot WLAN SSH + `apt` verified ([details](AGENT-RUNTIME.md)) | Long Wi-Fi soak; owner installs agent |
| ✅ | Thermal | MT6855 LVTS 21 AP+MCU `thermal_zone*` (`0/210` read errors, `35.5–38.4 °C` idle vs `37 °C` MT6375 PMU ADC, LK `113.5 °C` HW trip preserved) + `mt6855-gpu` `cooling_device0` (`950→720→480→390 MHz` on `gpu1`/`gpu2` `65/75/85 °C` trips; live 2-stage clamp + recovery verified, `HWR=0`, [details](GPU-STATUS.md#74-lvts-thermal-zones--mfg-gpu-thermal-cooling-738-gfaefd9f1b96e-2026-12-14)) | CPU cpufreq cooling |
| 🟡 | Watchdog | `mtk_wdt` present, disarmed for the session | Long-term use |

## 🖥️ Display and input

| | Area | State | Open |
|---|---|---|---|
| ✅ | Display | Native DRM/KMS/DSI/DSC 1080×2400 @ 60 Hz, PWM backlight (`0..1023`), DPMS ([dim](images/panel-backlight-dim-64-2026-12-13.jpg), [max](images/panel-backlight-max-1023-2026-12-13.jpg), [DPMS](images/panel-dpms-resume-2026-12-13.jpg)) | |
| 🟡 | GPU | IMG BXM-8-256 (`35.3.408.101`); KM `pvrsrvkm_mt6855` (GEM PRIME, `ondemand` DVFS, `APM=1`) + GPUEB IPI (`390–950 MHz`) + META FW `1.15@6133110` + **GPU-composited `keel` (`WLR_RENDERER=gles2`) + zero-copy `zwp_linux_dmabuf_v1` v5 + Vulkan 1.1.170 Wayland WSI LIVE (soak, `s2idle` 7/7, LVTS thermal clamp & cold-boot `NRestarts=0`)**: `glmark2-es2-wayland` @ `1080×2306` **60 FPS vsync**, **276–277 FPS** / `terrain` **49 FPS** / Score **212–213** @ `950 MHz`; `vkcube` **59.6 FIFO / 1,263.5 FPS IMM**; `APM=1` gates `VBUCK5`/`MFG1`/`MFG2` at idle (**−90..121 mW**); reproducible read-only DDK 1.15 + FW extractor ([`tools/mt6855-extract-pvr-ddk.sh`](../../tools/mt6855-extract-pvr-ddk.sh), `13/13` SHA-256 verified, `0` sectors written to `super`, #20); `HWR=0` ([`desktop`](images/gpu-keel-gles2-desktop-2026-12-14.png), [`phong`](images/gpu-glmark2-zerocopy-dmabuf-phong-2026-12-14.png), [`vkcube`](images/gpu-vkcube-wayland-zerocopy-2026-12-14.png)); Mesa `main` (`dbfb907`) Track L1 blocked upstream ([details](GPU-STATUS.md), [power](GPU_MT6855_POWER.md)) | Upstream Mesa Volcanic & OSDDK v3 FW (#17) |
| ✅ | Touch | ICNL9922C (`event0`, 1080×2400, 10 slots), drives deck/rudder | Corner coords, 2-finger MT |

## 📡 Connectivity

| | Area | State | Open |
|---|---|---|---|
| ✅ | Wi-Fi | MT6631, 5 GHz auto-reconnect, DHCP, internet | |
| ✅ | USB | CDC-ECM and CDC-ACM gadget, key-only SSH | |
| ⚪ | Bluetooth | Deferred | |
| ⚪ | Modem, GPS, NFC | Not measured | |

## 🔊 Media and sensors

| | Area | State | Open |
|---|---|---|---|
| ⚪ | Audio | Not measured | |
| ⚪ | Cameras | Not measured | |
| ⚪ | Sensors | Not measured | |
| ⚪ | Battery, charger | Not measured | |

## 🔗 Evidence

[Full measurements](status-details.md) · [Debian rootfs](ROOTFS.md) · [Display bring-up](DISPLAY.md) · [GPU bring-up](GPU-STATUS.md) · [Agent runtime](AGENT-RUNTIME.md) · [Open issues](https://github.com/omnipha/linux-mediatek-mt6855/issues)

Firmware and calibration come from the device's own partitions and stay out of this repository. Not an installer: flashing can brick the phone or erase data.
