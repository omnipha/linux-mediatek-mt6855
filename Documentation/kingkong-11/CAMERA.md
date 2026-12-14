# Cubot KingKong 11 · Camera Subsystem Audit (`#30`)

> **Status:** Stock camera hardware audit complete (`#30` closed) and **all four physical sensors verified live on I2C (`2026-12-14`, `7.3.8-g2ef2115ca73d`)**: `s5khm2sp` (`0x1ad2`, `#50`), `s5kgd1sp` (`0x0841`, `#51`), `imx350` (`0x0350`, `#52`), and `imx355` (`0x0355`, `#53`). Raw Bayer capture pipeline tracked in **`#55`** (blocked upstream on MT6855 SENINF/CAMSV/ISP6s). **Flash/torch (`sgm3140` → `white:flash`) and NV IR LED (`GPIO4` → `ir:torch`) PROVEN LIVE & CLOSED (`#33`)** on `7.3.8-g2ef2115ca73d` (2026-12-14, `#48` overlay): default OFF at boot and safe 100 ms GPIO toggles verified on hardware.

## Audited Stock Artifacts (Extracted to `/tmp`, Not Committed)

| Artifact | Size | Offset / Origin | SHA-256 |
|---|---|---|---|
| `vendor_boot_a.bin` | 67,108,864 B | Unit stock backup (`2026-12-12-readall`) | `0eb766a5bb6481dc3ca674fdee34ea61dfab8a19cfdc96c99cd061cb3d0b8c65` |
| `vendor_boot_a_fdt0.dtb` | 233,283 B | Extracted from `vendor_boot_a.bin` @ `0x1596040` | `157cd93a8dabed6cec2b8b0a34686b6e89a4252aa719b79774595b9e12496b88` |
| `dtbo_a.bin` | 8,388,608 B | Unit stock backup (`2026-12-12-readall`) | `e9fe521b35e6c500e8f45cc73834198786b71dd464a911e41543de693680a976` |
| `dtbo_a_entry0.dtb` | 32,064 B | Extracted from `dtbo_a.bin` @ `0x40` (`id=0`, `rev=0`) | `85f6605a76af67976a794be0bad28861568adc624692ce0c00ed0f8dcbeeaea8` |
| `vendor_dlkm.img` | 36,962,416 B | Stock ROM `CUBOT_F041_KINGKONG_11_V1.0_20250724` | `7fa7649bbeb51bba1ebadc3e9933a8c8f527758eb5c22b02eac9ddcf53aba63f` |

---

## Camera Sensor Inventory & Mainline Verdict (`v7.3.8`)

Stock `kd_camera_hw1@1a004000` (`vendor_boot_a_fdt0.dtb`), `ProjectConfig.mk`, and `imgsensor_isp6s.ko` (`gimgsensor_sensor_list`) confirm **four physical MIPI-RAW image sensors** (matching `ro.teksun.camera_interpolation = 108_32_8_20`), controlled over four standard MediaTek SoC I2C controllers (MT6855 uses `mediatek,mt6983-i2c` buses rather than a dedicated CCI block):

| Slot / Role | Part Number & Sensor ID | I2C Bus (MMIO / GIC SPI) | DT `reg` & Probe Addrs (7-bit) | MCLK Pin & Freq | GPIOs (RST / PDN / LDOs) | EEPROM / AF VCM on Bus | Mainline `v7.3.8` Driver Verdict |
|---|---|---|---|---|---|---|---|
| **`cam0` (`camera_main`)** Rear 108 MP main | **Samsung `s5khm2sp`** (`s5khm2sp_mipi_raw`, ID `0x1ad2`) | **`i2c2`** (`0x11ed2000`, SPI 402, 400 kHz) | DT `camera_main@1a`; probe table `0x3d`, `0x10`, `0x2d` (8-bit `0x7a`/`0x20`/`0x5a`) | `GPIO100` (`CMMCLK3`, func 1), 24 MHz | RST `GPIO32`, PDN `GPIO26`; `VCAMIO` `GPIO182`, `VCAMA` `GPIO121`, `VCAMA1` `GPIO120`, `VCAMD` `GPIO119`, `VCAMAFVDD` `GPIO116` | `camera_eeprom0@50` (`0x50`, `g_camCalList` `0x1ad2`); `camera_main_af@72` (`0x72`, AF pwr `GPIO80`) | **No in-tree sensor driver** (only `s5k3m5`/`s5k5baf`/`s5k6a3`/`s5kjn1` in `drivers/media/i2c/`); capture also blocked on ISP6s/SENINF |
| **`cam1` (`camera_sub`)** Front 32 MP selfie | **Samsung `s5kgd1sp`** (`s5kgd1sp_mipi_raw`, ID `0x0841`) | **`i2c4`** (`0x11ed3000`, SPI 404, 400 kHz; driver 1 MHz) | DT `camera_sub@12`; probe table `0x10`, `0x36`, `0x2d` (8-bit `0x20`/`0x6c`/`0x5a`) | `GPIO97` (`CMMCLK0`, func 1), 24 MHz | RST `GPIO29`, PDN `GPIO23`; `VCAMIO` `GPIO182`, `VCAMA` `GPIO5`, `VCAMD` `GPIO113`; MIPI switch `GPIO12` | `camera_eeprom1@51` (`0x51`); fixed-focus (no `sub_af` DTBO node) | **No in-tree sensor driver**; capture also blocked on ISP6s/SENINF |
| **`cam2` (`camera_main_two`)** Rear 20 MP night-vision | **Sony `imx350`** (`imx350_mipi_raw`, ID `0x0350`, 4-lane MIPI) | **`i2c8`** (`0x11db3000`, SPI 408, 400 kHz) | DT `camera_main_two@10` (`0x10`, 8-bit `0x20`) | `GPIO99` (`CMMCLK2`, func 1), 24 MHz | RST `GPIO31`, PDN `GPIO25`; `VCAMIO` `GPIO182`, `VCAMA` `GPIO117`, `VCAMD` `GPIO9`, `VCAMAFVDD` `GPIO116`; pairs with IR LED `GPIO4` | `camera_eeprom2@50` (`0x50`, `imx350_mtk_eeprom`); `camera_main_two_af@0c` (`0x0c`) | **No in-tree sensor driver**; capture also blocked on ISP6s/SENINF |
| **`cam3` (`camera_sub_two`)** Rear 8 MP ultrawide | **Sony `imx355`** (`imx355_mipi_raw`, ID `0x0355`, 4-lane MIPI) | **`i2c7`** (`0x11db2000`, SPI 407, 400 kHz) | DT `camera_sub_two@1a`; probe table `0x10`, `0x1a` (8-bit `0x20`/`0x34`) | `GPIO98` (`CMMCLK1`, func 1), 24 MHz | RST `GPIO30`, PDN `GPIO111`; `VCAMIO` `GPIO182`, `VCAMA` `GPIO117`, `VCAMD` `GPIO9`, `VCAMAFVDD` `GPIO116` | `camera_eeprom3@50` (`0x50`); `camera_sub_two_af@1b` (`0x1b`) & `camera_main_three_af@0c` (`0x0c`) | **In-tree driver exists (`drivers/media/i2c/imx355.c`, `CONFIG_VIDEO_IMX355`)** — I2C probe possible, but **cannot stream pixels** without an MT6855 SENINF/CAMSYS CSI-2 receiver driver |

> Note: `kd_camera_hw1` also defines an unpopulated fifth slot (`cam4`, no `cam4_enable_sensor` property; MCLK aliased to `GPIO100`). All four active sensor nodes carry `#thermal-sensor-cells = <0>` wired to `thermal-zones/camera_{main,sub,main_two,sub_two}` (`polling-delay = 1000 ms`).

---

## MIPI CSI-2, SENINF, and ISP6s / IMGSYS / IPE Register Map

Audited from `vendor_boot_a_fdt0.dtb`. MT6855 implements MediaTek **ISP6s** (legacy ioctl architecture via `camera_isp.ko` + `imgsensor_isp6s.ko`, not the newer MT6895/ISP7 V4L2 CAMSYS driver):

| Block | Stock DT Node(s) & Compatible | MMIO Base & Size | GIC SPI / Power Domain | Clocks / LARB / Notes |
|---|---|---|---|---|
| **MIPI CSI-2 RX PHY / Efuse** | `efuse@11c10000/csi_data0..3` (`csi_efuse0..3`); `disable-unused-pd-csi_rx` | Efuse `0x11c10000 + 0x1b4..0x1c0` (4 × 4 B) | PD `15` (`CSI_RX`) | No standalone `mipi_rx_ana_csi*` DT nodes in stock DTB; CSI-2 RX PHY is paired with `seninf_top` (`power-domains = <&scpsys 9>, <&scpsys 15>`) |
| **SENINF (Sensor Interface)** | `seninf_top@1a004000` (`mediatek,seninf_top`), `seninf1..8@1a004000..1a00b000` (`mediatek,seninf1..8`), `seninf_n3d_top@1a004000` | `0x1a004000..0x1a00bfff` (8 × 4 KiB) | N3D SPI `135` (`0x87`); PD `9` (`CAM_MAIN`) + PD `15` (`CSI_RX`) | `seninf_max_num = 8`; clocks: `CAMSYS_SENINF_CGPDN`, `TOP_MUX_SENINF[1..3]`, `TOP_MUX_CAMTG[2..6]`, `TOP_CLK26M`, `TOP_UNIVP_192M_D4/8/16/32`, `TOP_UNIVPLL_D6_D8`, `TOP_F26M_CK_D2` |
| **CAMSYS Main / RAW A, B, C** | `syscon@1a000000` (`mt6855-camsys_main`), `camisp_legacy@1a000000`, `cam1_legacy@1a030000` (+ inner `0x1a038000`, `camsys_rawa@1a04f000`), `cam2_legacy@1a050000` (+ inner `0x1a058000`, `camsys_rawb@1a06f000`), `cam3_legacy@1a070000` (+ inner `0x1a078000`, `camsys_rawc@1a08f000`) | `0x1a000000` (64 KiB); RAW A/B/C 32 KiB + 32 KiB inner each | RAW-A SPI `136` (`0x88`, PD `10` `CAM_SUBA`), RAW-B SPI `137` (`0x89`, PD `11` `CAM_SUBB`); Main PD `9` (`CAM_MAIN`) | SMI LARB13 (`0x1a001000`), LARB14 (`0x1a002000`), LARB16 (`0x1a00f000`, RAW-A), LARB17 (`0x1a010000`, RAW-B); SMI sub-commons `0x1a00c000`, `0x1a00d000` |
| **CAMSV (Sensor Virtual DMA)** | `camsv2..7_legacy@1a092000..1a097000` | `0x1a092000..0x1a097fff` (6 × 4 KiB) | SPIs `143` (`0x8f`), `144` (`0x90`), `145` (`0x91`), `146` (`0x92`), `150` (`0x96`), `151` (`0x97`) | Raw/metadata/PDAF DMA channels sharing LARB13/14 (`cam_mem` IOMMU ports `0x10120..0x10230`) |
| **PDA (Phase Detect Assist)** | `pda@1a0b0000` (`mediatek,camera-pda`) | `0x1a0b0000` (4 KiB) | SPI `163` (`0xa3`); PD `9` (`CAM_MAIN`) | LARB13 (`l13_pdai_a0/a1`, `l13_pdao_a`) |
| **IMGSYS1 / DIP (Pass-2 ISP)** | `syscon@15020000` (`mt6855-imgsys1`), `imgsys_config@15020000`, `dip_a0..a9@15021000..1502a000` | `0x15020000..0x1502afff` | PD `4` (`ISP_MAIN`) + PD `5` (`ISP_DIP1`) | SMI LARB9 (`0x1502e000`), sub-common `0x1502f000` |
| **IMGSYS2 / WPE / MFB / MSF / MSS** | `syscon@15820000` (`mt6855-imgsys2`), `msf@15810000`, `wpe_a@15811000`, `mss@15812000`, `imgsys_mfb@15820000` | `0x15810000..0x15820fff` | WPE SPI `175` (`0xaf`), MSS SPI `178` (`0xb2`); PD `4` + PD `5` | SMI LARB11 (`0x1582e000`), GCE mailbox `0x0e` |
| **IPE (FDVT / AIE & RSC)** | `syscon@1b000000` (`mt6855-ipesys`), `aie@1b001000` (`mt6855-aie`, `aie-hw2.0`), `rsc@1b003000` (`mediatek,rsc`) | `0x1b000000`, `0x1b001000`, `0x1b003000` | AIE SPI `181` (`0xb5`), RSC SPI `182` (`0xb6`); PD `6` (`ISP_IPE`) | Face detection + rolling-shutter correction; SMI LARB20 (`0x1b00f000`), sub-common `0x1b00e000` |

### Calibration Storage (`cam_cal` / EEPROM)

- **No `cam_cal` GPT partition** exists on this phone (`partitions.txt` / `MT6855_Android_scatter.txt` have no `cam_cal` partition).
- Per-module OTP/calibration data (LSC, AWB, AF infinity/macro, PDAF SPC/DCC) is stored in **on-module I2C EEPROMs** (`camera_eeprom0@50` on `i2c2`, `camera_eeprom1@51` on `i2c4`, `camera_eeprom2@50` on `i2c8`, `camera_eeprom3@50` on `i2c7`), read by stock `camera_eeprom.ko` (`g_camCalList` maps `0x1ad2` S5KHM2SP → `0x50` and `0x0350` IMX350 → `0x50`; `imgsensor_isp6s.ko` also exports `s5khm2sp_selective_read_region` and `imx350_read_SPC`/`imx350_read_DCC`).

---

## Flash / Torch, Night-Vision IR LED, and AF Actuators

- **Rear Flash / Torch + Night-Vision IR LED (`dtbo_a` fragments 15, 16, 17 + `flashlight_core` + `mtk_composite_v4l2_1`):**
  - Stock DTBO declares `sgm3140@63` (`compatible = "mediatek,sgm3140"`, `reg = <0x63>`) under `i2c6` (`0x11db1000`), with dual V4L2 flash endpoints (`flash@0`, `flash@1`) linked to `mtk_composite_v4l2_1`.
  - Inspection of stock `sgm3140.ko` shows it is **GPIO-controlled** (the `0x63` I2C address is a legacy MTK binding wrapper) with three AP GPIOs from DTBO fragment 16:
    - `flashlight_en_high/low` → **GPIO 20** (`0x1400`) — SGM3140 `EN`
    - `flashlight_strobe_high/low` → **GPIO 21** (`0x1500`) — SGM3140 `FLASH/STROBE`
    - `flashlight_irled_high/low` → **GPIO 4** (`0x0400`) — Night-vision IR LED enable (`hxy_irled_fops` / `irled_proc_entry`, paired with `imx350` night-vision camera)
  - *(Note: `led-controller@45` (`awinic,aw2013`) in DTBO fragment 23 on `i2c3` is a 3-channel RGB notification indicator LED, not a camera flash.)*
- **AF VCM Actuators (`dtbo_a` fragments 18–22):**
  - `camera_main_af@72` (`i2c2 @ 0x72`, `mainaf.ko`), `camera_main_two_af@0c` (`i2c8 @ 0x0c`, `main2af.ko`), `camera_sub_two_af@1b` & `camera_main_three_af@0c` (`i2c7 @ 0x1b`/`0x0c`, `sub2af.ko`/`main3af.ko`).
  - `camera_af_hw_node` (`mediatek,camera_af_lens`) controls AF rail enable via **GPIO 80** (`0x5000`, `camaf_m1_gpio_off/on`). Stock `mainaf.ko`/`main2af.ko`/`main3af.ko`/`sub2af.ko` bundle generic MTK multi-IC VCM tables (DW9714/9718/9763/9800, GT9764/9768/9772, AK7371/7374, BU6424/6429, LC898xxx); exact fitted VCM IC requires post-soak I2C probe.

---

## Stock Android Camera HAL & Kernel Module Stack

- **Vendor camera properties** (from this unit's `full-properties.txt` and stock `vendor.prop`):
  - `init.svc.camerahalserver = running`, `init.svc.cameraserver = running`
  - `ro.teksun.camera_interpolation = 108_32_8_20`, `ro.hxy.limit_extra_cameras = true`, `ro.water.camera = true`, `ro.lowbattery.flash = true`
  - `ro.vendor.mtk_camera_app_version = 3`, `ro.vendor.mtk_cam_security_support = 0`, `vendor.mtk.camera.app.fd.video = 1`, `camera.disable_zsl_mode = 1`
  - `vendor.camera.mdp.dre.enable = 1`, `vendor.camera.mdp.cz.enable = 1`, `ro.vendor.camera.directfdyuv.support = 1`, `ro.vendor.camera3.zsl.default = 260`, `ro.vendor.camera.isp.support.colorspace = 0`
- **HAL server & provider binaries** (`installed-files-vendor.txt`, `mt6855` target):
  - `/vendor/bin/hw/mt6855/camerahalserver` (`/vendor/etc/init/camerahalserver.rc`)
  - `/vendor/lib64/hw/mt6855/android.hardware.camera.provider@2.6-impl-mediatek.so`
  - `/vendor/lib64/hw/mt6855/vendor.mediatek.hardware.camera.isphal@1.0-impl.so` & `@1.1-impl.so`
  - Core MTK ISP6s userspace pipeline: `libcam.halsensor.so`, `libcamdrv_isp.so`, `libcamdrv_twin.so`, `libcam.iopipe.so`, `libcam.halisp.so`, `libcam.isptuning.so`, `libcam.hal3a.v3.so`, `libmtkcam_hwnode.so`, `libmtkcam.featurepipe.{streaming,capture,depthmap}.so`, `libmtkcam_fdvt.so`, `libmtkcam_calibration_provider.so`
  - Per-sensor `mt6855` tuning blobs: `{s5khm2sp,s5kgd1sp,imx350,imx355}_mipi_raw_tuning.so` and `*_IdxMgr.so`
- **Stock kernel modules** (verified loaded on this unit in `kernel-modules-list.txt`):
  - `imgsensor_isp6s.ko`, `camera_isp.ko`, `camera_dip_isp6s.ko`, `camera_wpe_isp6s.ko`, `camera_mfb_isp6s.ko`, `camera_fdvt_isp51.ko`, `camera_rsc_isp60.ko`, `pda_drv_mt6855.ko`, `camera_mem.ko`, `cam_qos.ko`, `camera_eeprom.ko`, `mainaf.ko`, `main2af.ko`, `main3af.ko`, `subaf.ko`, `sub2af.ko`, `flashlight.ko`, `sgm3140.ko`.

---

## Mainline Feasibility & Smallest Realistic Scope

1. **Image capture (`SENINF` + `CAMSYS` + `IMGSYS` — ISP6s): Out of mainline reach for now (🔴 blocked upstream).**
   - Checked `drivers/media/platform/mediatek/` and `drivers/staging/media/` in mainline `v7.3.8` (and `beryl-mainline-linux`): upstream has **no** MediaTek `seninf`, `camsys`, or `isp6s` driver (only `jpeg`, `mdp`/`mdp3`, `vcodec`, `vpu`).
   - Three of the four sensors (`s5khm2sp`, `s5kgd1sp`, `imx350`) also have **no** in-tree `drivers/media/i2c/` drivers. Only **`imx355`** (`drivers/media/i2c/imx355.c`, `CONFIG_VIDEO_IMX355`) is in-tree, and without an MT6855 MIPI CSI-2 PHY + SENINF + CAMSYS/CAMSV DMA driver (plus `CAM_MAIN`/`CAM_SUBA`/`CAM_SUBB`/`CSI_RX` power domains, CAMSYS clocks, and SMI LARB13/14/16/17 IOMMU wiring), even `imx355` cannot capture frames.
   - Furthermore, stock ISP6s 3A/demosaic/tuning lives in closed-source userspace libraries (`libcam.hal3a.v3.so`, `*_tuning.so`). Full camera capture would require writing a new V4L2/Media-Controller SENINF+CAMSV raw capture driver from scratch and pairing it with `libcamera` software ISP.
2. **Smallest realistic mainline scope (independent of ISP6s):**
   - **Flash / Torch & Night-Vision IR LED (`#33`, repo-side wired; on-device probe gated post-soak):** Wired in `arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts` and `arch/arm64/configs/omnipha_mt6855_defconfig` using upstream `drivers/leds/flash/leds-sgm3140.c` (`CONFIG_LEDS_SGM3140=y`) and `drivers/leds/leds-gpio.c` (`CONFIG_LEDS_GPIO=y`).
   - **Optional diagnostic step:** Enabling `i2c7` (`0x11db2000`) + `imx355` + `at24` (`camera_eeprom3@50`) + `CMMCLK1` (`GPIO98`) can verify I2C bus/ID/EEPROM liveness on silicon, but will not produce frames until an MT6855 SENINF/CAMSV receiver exists.

---

## Mainline DT & Kernel Wiring (`#33`, Repo-Side Prep)

| Function | DT Node (`mt6855-cubot-kingkong-11.dts`) | Compatible & Driver | GPIOs & Pinctrl (`&pio`) | Default State & Sysfs Target | Kernel Config (`omnipha_mt6855_defconfig`) |
|---|---|---|---|---|---|
| **Rear Flash / Torch** | `/flash-led-controller` (`flash_led: led`) | `sgmicro,sgm3140` (`drivers/leds/flash/leds-sgm3140.c`) | `enable-gpios = <&pio 20 GPIO_ACTIVE_HIGH>`, `flash-gpios = <&pio 21 GPIO_ACTIVE_HIGH>` (`flash_led_pins`: GPIO20/21 func 0, schmitt, pull-down, output-low) | OFF (`GPIOD_OUT_LOW`); `/sys/class/leds/white:flash` (`brightness` torch, `flash_strobe`/`flash_timeout` max `250000 us`) | `CONFIG_NEW_LEDS=y`, `CONFIG_LEDS_CLASS=y`, `CONFIG_LEDS_CLASS_FLASH=y`, `CONFIG_LEDS_SGM3140=y` |
| **Night-Vision IR LED** | `/leds` (`ir_led: led-0`) | `gpio-leds` (`drivers/leds/leds-gpio.c`) | `gpios = <&pio 4 GPIO_ACTIVE_HIGH>` (`ir_led_pins`: GPIO4 func 0, schmitt, pull-down, output-low) | OFF (`default-state = "off"`); `/sys/class/leds/ir:torch` | `CONFIG_LEDS_GPIO=y` |

## Live Flash / IR LED Verification (`2026-12-14`, `7.3.8-g2ef2115ca73d`, `#33` Closed)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g2ef2115ca73d` (`0be2afa6f` + `2ef2115ca`, `#48` boot-time DTBO overlay active):

- **Driver binding:** `sgm3140` probed `flash-led-controller` (`rc=0`, `175 µs`) → `/sys/class/leds/white:flash`; `leds-gpio` bound `ir-led` → `/sys/class/leds/ir:torch` alongside `/sys/class/leds/red` (`GPIO115`).
- **Default state at boot (all OFF):**
  - `/sys/class/leds/white:flash`: `brightness=0`, `max_brightness=1`, `flash_timeout=250000`, `max_flash_timeout=250000`, `trigger=[none]`; `GPIO20` (EN) & `GPIO21` (FLASH) = `0100001110` (mode 0 output LOW).
  - `/sys/class/leds/ir:torch`: `brightness=0`, `max_brightness=1`, `trigger=[none]`; `GPIO4` = `0100001110` (mode 0 output LOW).
- **Safe 100 ms toggle proof (`pinctrl_paris`):**
  - `ir:torch`: `brightness 0 → 1 → 0` drove `GPIO4` `0100001110 → 0111001110 → 0100001110`.
  - `white:flash` (torch mode): `brightness 0 → 1 → 0` drove `GPIO20` (EN) `0100001110 → 0111001110 → 0100001110` while `GPIO21` (FLASH/STROBE) remained `0100001110` (LOW).

---

## Live I2C Sensor Silicon Probe (`2026-12-14`, `7.3.8-g2ef2115ca73d`)

Measured directly on Cubot KingKong 11 (`KINGKONG_11`) via `/dev/gpiochip0` + `/dev/i2c-{2,4,7,8}` (all camera power/reset GPIOs restored LOW immediately after each probe):

- **Idle state (all camera LDO & RST/PDN GPIOs LOW):** `i2c-2`, `i2c-4`, `i2c-7`, `i2c-8` all return `-ENXIO` (`errno=6`) across every sensor/EEPROM/AF address, confirming controllers are healthy and rails are off at idle. `GPIO97..100` are muxed func `1` (`CMMCLK0..3`), with zero `camtg`/`seninf`/`camsys` clocks currently registered in `/sys/kernel/debug/clk/clk_summary`.
- **On-module EEPROM scan under `VCAMIO` (`GPIO182=1`) alone:**
  - `i2c-2 @ 0x50` (`cam0`): **ACK**, first 16 B (`0x0000`): `016900770000190a050a016300620098`.
  - `i2c-8 @ 0x50` (`cam2`): **ACK**, first 16 B (`0x0000`): `ffffffffffffffffffffffffffffffff`.
  - `i2c-4 @ 0x51` (`cam1`) & `i2c-7 @ 0x50` (`cam3`): no discrete EEPROM ACK.
- **Per-sensor chip ID verification (rail GPIOs + RST pulsed HIGH, even without external MCLK):**

| Slot | Role | Bus | Rails + RST pulsed | ACKed 7-bit addr | ID reg | Measured ID | Expected ID | Verdict |
|---|---|---|---|---|---|---|---|---|
| `cam0` | Rear 108 MP main | `i2c-2` | `GPIO182,121,120,119,32` | **`0x10`** *(DT `0x1a`)* | `0x0000` (16-bit) | **`0x1ad2`** | `0x1ad2` (`s5khm2sp`) | **Present & live** |
| `cam1` | Front 32 MP selfie | `i2c-4` | `GPIO182,5,113,29` | **`0x10`** *(DT `0x12`)* | `0x0000` (16-bit) | **`0x0841`** | `0x0841` (`s5kgd1sp`) | **Present & live** |
| `cam2` | Rear 20 MP night vision | `i2c-8` | `GPIO182,117,9,31` | **`0x10`** | `0x0016` (16-bit) | **`0x0350`** | `0x0350` (`imx350`) | **Present & live** |
| `cam3` | Rear 8 MP ultrawide | `i2c-7` | `GPIO182,117,9,30` | **`0x1a`** | `0x0016` (16-bit) | **`0x0355`** | `0x0355` (`imx355`) | **Present & live** |

---

## Mainline Capture Gap Analysis & Milestone Plan (`#50`–`#53`, `#55`)

### Exact Missing Kernel Pieces for Raw Capture on MT6855

| Component | Upstream `v7.3.8` Status | MT6855 Hardware / Requirement |
|---|---|---|
| Sensor driver (`imx355`) | **Exists in-tree** (`drivers/media/i2c/imx355.c`, `CONFIG_VIDEO_IMX355`) | Requires 19.2/24 MHz extclk (`CMMCLK1` on `GPIO98`), `avdd`/`dvdd`/`dovdd` regulators (`GPIO117`/`9`/`182`), `reset-gpios` (`GPIO30`), and V4L2 fwnode endpoint |
| Sensor drivers (`s5khm2sp`, `s5kgd1sp`, `imx350`) | **Missing upstream** | No in-tree drivers in `drivers/media/i2c/` |
| Sensor MCLK clocks (`TOP_MUX_CAMTG[0..6]`) | **Missing in `clk-mt6855`** | Must expose 24 MHz clock output on `GPIO97..100` (`CMMCLK0..3`) |
| Power domains (`CAM_MAIN`, `CAM_SUBA`, `CAM_SUBB`, `CSI_RX`) | **Missing in `mt6855-scpsys`** | SCPSYS PDs `9`, `10`, `11`, `15` (only `UFS0`/`DISP` wired today) |
| CAMSYS & SENINF clocks | **Missing in `clk-mt6855`** | `CAMSYS_SENINF_CGPDN`, `TOP_MUX_SENINF[1..3]`, CAMSYS/CAMSV CG gates |
| SMI LARB13/14/16/17 + M4U IOMMU | **Missing for MT6855 CAMSYS** | `LARB13` (`0x1a001000`), `LARB14` (`0x1a002000`), `LARB16` (`0x1a00f000`), `LARB17` (`0x1a010000`) DMA translation |
| MIPI CSI-2 PHY + SENINF (`seninf1..8`) | **Missing upstream** | New V4L2 Media Controller subdev driver for `0x1a004000..0x1a00bfff` + `csi_efuse0..3` |
| CAMSYS / CAMSV DMA (`camsv2..7`) | **Missing upstream** | New V4L2 raw video-device DMA driver (`0x1a092000..0x1a097fff`, SPIs `143..146,150,151`) |
| ISP6s 3A / demosaic / tuning | **Closed vendor userspace** | Lives in `libcam.hal3a.v3.so`, `libcam.halisp.so`, `*_tuning.so`; mainline path uses raw Bayer + `libcamera` software ISP |

### Two-Stage Milestone Plan (`#53` + `#55`)

1. **Stage A — Sensor-only `imx355` milestone (Recommended first step, measurable without SENINF):**
   - **Verdict: YES, worth doing.** Binding upstream `CONFIG_VIDEO_IMX355=m` to the live `i2c-7 @ 0x1a` node via our `#48` overlay (after adding `CMMCLK1` to `clk-mt6855` and GPIO-backed fixed regulators for `GPIO182`/`117`/`9`) is self-contained, testable today, verifies real V4L2 subdev probing + chip ID `0x0355` + register/control access (`v4l2-ctl --list-ctrls`) + clean idle power-down, and establishes the exact sensor-side fwnode graph that Stage B connects to.
2. **Stage B — Smallest useful frame-capture milestone (raw Bayer, no ISP):**
   - Capture raw Bayer frames from **`imx355`** via a new minimal MT6855 **SENINF + CAMSV** V4L2 Media Controller raw driver (`imx355 -> mt6855-seninf -> mt6855-camsv`, no ISP6s Pass-1/Pass-2), verified by `v4l2-ctl --stream-mmap --stream-count=5 --stream-to=/tmp/imx355.raw` producing non-zero Bayer frames with zero kernel faults/SErrors. Post-processing (demosaic/AWB/AE) is deferred to userspace (`libcamera` SoftISP).
