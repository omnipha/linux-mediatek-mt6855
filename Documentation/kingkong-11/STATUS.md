<div align="center">

# 📱 Cubot KingKong 11 · `kingkong-11`

![Model](https://img.shields.io/badge/model-KINGKONG__11-1F4E79)
![SoC](https://img.shields.io/badge/SoC-Dimensity%207025%20(MT6855)-F47920)
![State](https://img.shields.io/badge/state-debian%20session%20live-brightgreen)
![Units](https://img.shields.io/badge/measured%20on-1%20unit-lightgrey)

[⬅ Back to overview](../../README.md) · [🔬 Full measurements](status-details.md) · [💿 Debian rootfs](ROOTFS.md) · [🖥️ Display](DISPLAY.md) · [🎮 GPU](GPU-STATUS.md) · [🤖 Agent runtime](AGENT-RUNTIME.md)

</div>

✅ works · 🟡 partial · ⚪ not measured · 🔴 blocked

Measured on one unit, kernel `7.3.8-gb43e534ab6aa` and earlier. Results do not transfer to other units or models.

state: 2026-12-14 Debian `deck` session live on clean 1080×2400 panel (`NRestarts=0`, Wi-Fi, touch, backlight/DPMS); #17 GPU 3D + Vulkan LIVE ON SILICON (`7.3.8-gb43e534ab6aa`: `mt6855-mfg-pwr` + `pvrsrvkm_mt6855.ko` + META FW `1.15@6133110` + `tools/mt6855-pvr-shim`: `eglinfo` OpenGL ES 3.2, `vulkaninfo` Vulkan 1.1.170, 800×800 shader triangle @ `2143.1 FPS`, `HWR=0`); open: Wayland WSI / open-source Mesa `pvr` Volcanic path.

**Breakthrough (2026-12-13, ~19:00):** owner confirmed the native Debian session works end-to-end on the panel — crisp lockscreen, touch unlock, correct clock. Screenshots: `images/screen-lockscreen-time-correct-2026-12-13.png`, `images/screen-unlocked-session-2026-12-13.png` (grim, unlocked app grid). Lock/PIN disabled by owner request (dconf `require-unlock`/`lock-screen` = false, see ROOTFS.md).

## 🧱 Core

| | Area | State | Open |
|---|---|---|---|
| ✅ | Boot | Mainline boots from `boot_a`, returns to Preloader for recovery | |
| ✅ | Storage | UFS 3.1, 256 GB, 6 LUNs, logs persist in `expdb` | |
| ✅ | Persistent rootfs | Debian `forky` ext4, 208 GiB, `deck` boots cleanly (`NRestarts=0`, VT7 auto-recovery, [proof](images/deck-restart-vt7-recovery-2026-12-13.png)) | |
| ✅ | Agent runtime | `node v24.22.2`, `git 2.53.0`, `curl 8.24.0-rc2`, 8 GiB swap, `Linger=yes`, cold-boot WLAN SSH + `apt` verified ([details](AGENT-RUNTIME.md)) | Long Wi-Fi soak; owner installs agent |
| 🟡 | Watchdog | `mtk_wdt` present, disarmed for the session | Long-term use |

## 🖥️ Display and input

| | Area | State | Open |
|---|---|---|---|
| ✅ | Display | Native DRM/KMS/DSI/DSC 1080×2400 @ 60 Hz, PWM backlight (`0..1023`), DPMS ([dim](images/panel-backlight-dim-64-2026-12-13.jpg), [max](images/panel-backlight-max-1023-2026-12-13.jpg), [DPMS](images/panel-dpms-resume-2026-12-13.jpg)) | |
| 🟡 | GPU | IMG BXM-8-256 (`35.3.408.101`); KM `pvrsrvkm_mt6855` + META FW `1.15@6133110` + Bionic shim LIVE: `eglinfo` GLES 3.2, `vulkaninfo` Vulkan 1.1.170, 800×800 triangle @ `2143 FPS` (`HWR=0`, `480 MHz`, [proof](images/gpu-bxm8-256-gles32-triangle-2026-12-14.png), [details](GPU-STATUS.md), [power](GPU_MT6855_POWER.md)) | Wayland WSI / open-source Mesa `pvr` Volcanic (#17) |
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
