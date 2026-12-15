# Cubot KingKong 11 · Camera Subsystem Audit (`#30`)

> **Status:** All 4 cameras have in-tree V4L2 drivers with proven live raw capture (#50, #51, #52, #53, #55 closed): `s5khm2sp` 108 MP, `s5kgd1sp` 32 MP, `imx350` 20 MP mono, `imx355` 8 MP → SENINF → CAMSV, 100 % non-zero frames, bit-exact SMPTE bars. Offline raw→PNG converter + V4L2 exposure/gain verified (#59). Flash/torch/IR LED verified (#33). **`#67` Stages 1–3 CLOSED on `7.3.8-g279f568273c6` (`2026-12-15`):** `libcamera 0.7.2` `simple` pipeline (`mtk-seninf`) with `SoftwareIsp` (`DebayerCpu` & PowerVR BXM-8-256 `DebayerEGL`) + active 3A (AE/AG/AWB/BlackLevel) live across all 3 Bayer sensors plus raw monochrome `R10` on `imx350`; PipeWire `1.6.12` + WirePlumber `0.5.19` + `libspa-0.2-libcamera` + `xdg-desktop-portal 1.22.1` (`org.freedesktop.portal.Camera`) streaming live via `gst-launch-1.0` (`libcamerasrc` & `pipewiresrc`) with `0` IOMMU/kernel faults. Hardware ISP6s out of scope.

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
| **`cam0` (`camera_main`)** Rear 108 MP main | **Samsung `s5khm2sp`** (`s5khm2sp_mipi_raw`, ID `0x1ad2`, 3-trio C-PHY, CSI1 / `seninf3`) | **`i2c2`** (`0x11ed2000`, SPI 402, 400 kHz) | DT `s5khm2sp@10` (`0x10`, 8-bit `0x20`; stock `camera_main@1a` disabled) | `GPIO100` (`CMMCLK3`, func 1), 24 MHz | RST `GPIO32`, PDN `GPIO26`; `VCAMIO` `GPIO182`, `VCAMA` `GPIO121`, `VCAMA1` `GPIO120`, `VCAMD` `GPIO119`, `VCAMAFVDD` `GPIO116` | `camera_eeprom0@50` (`0x50`, `g_camCalList` `0x1ad2`); `camera_main_af@72` (`0x72`, AF pwr `GPIO80`) | **Live raw Bayer capture (`#50` CLOSED)** via `drivers/media/i2c/s5khm2sp.c` (`CONFIG_VIDEO_S5KHM2SP=y`) → `mt6855-seninf` (`seninf3`, `csi1`, 3-trio C-PHY, 4-pix) → `mt6855-camsv` (`/dev/video0`, `4000×3000 BA10`) |
| **`cam1` (`camera_sub`)** Front 32 MP selfie | **Samsung `s5kgd1sp`** (`s5kgd1sp_mipi_raw`, ID `0x0841`, 4-lane D-PHY, CSI0 / `seninf1`) | **`i2c4`** (`0x11ed3000`, SPI 404, 400 kHz; driver 1 MHz) | DT `s5kgd1sp@10` (`0x10`, 8-bit `0x20`; stock `camera_sub@12` disabled) | `GPIO97` (`CMMCLK0`, func 1), 24 MHz | RST `GPIO29`, PDN `GPIO23`; `VCAMIO` `GPIO182`, `VCAMA` `GPIO5`, `VCAMD` `GPIO113` | No discrete EEPROM at `0x51`; fixed-focus (no `sub_af` DTBO node) | **Live raw Bayer capture (`#51` CLOSED)** via `drivers/media/i2c/s5kgd1sp.c` (`CONFIG_VIDEO_S5KGD1SP=y`) → `mt6855-seninf` (`seninf1`, `csi0`, 4-lane D-PHY) → `mt6855-camsv` (`/dev/video0`, `3280×2464 BA10`) |
| **`cam2` (`camera_main_two`)** Rear 20 MP night-vision | **Sony `imx350`** (`imx350_mipi_raw`, ID `0x0350`, 4-lane MIPI, CSI3 / `seninf7`) | **`i2c8`** (`0x11db3000`, SPI 408, 400 kHz) | DT `camera_main_two@10` (`0x10`, 8-bit `0x20`) | `GPIO99` (`CMMCLK2`, func 1), 24 MHz | RST `GPIO31`, PDN `GPIO25`; `VCAMIO` `GPIO182`, `VCAMA` `GPIO117`, `VCAMD` `GPIO9`, `VCAMAFVDD` `GPIO116`; pairs with IR LED `GPIO4` | `camera_eeprom2@50` (`0x50`, `imx350_mtk_eeprom`); `camera_main_two_af@0c` (`0x0c`) | **Live monochrome capture (`#52` CLOSED)** via `drivers/media/i2c/imx350.c` (`CONFIG_VIDEO_IMX350=y`) → `mt6855-seninf` (`seninf7`, `csi3`, 4 lanes) → `mt6855-camsv` (`/dev/video0`, `2592×1936 Y10` + IR LED `GPIO4` response) |
| **`cam3` (`camera_sub_two`)** Rear 8 MP ultrawide | **Sony `imx355`** (`imx355_mipi_raw`, ID `0x0355`, 4-lane MIPI) | **`i2c7`** (`0x11db2000`, SPI 407, 400 kHz) | DT `camera_sub_two@1a`; probe table `0x10`, `0x1a` (8-bit `0x20`/`0x34`) | `GPIO98` (`CMMCLK1`, func 1), 24 MHz | RST `GPIO30`, PDN `GPIO111`; `VCAMIO` `GPIO182`, `VCAMA` `GPIO117`, `VCAMD` `GPIO9`, `VCAMAFVDD` `GPIO116` | `camera_eeprom3@50` (`0x50`); `camera_sub_two_af@1b` (`0x1b`) & `camera_main_three_af@0c` (`0x0c`) | **Live raw Bayer capture (`#53` + `#55` CLOSED)** via `drivers/media/i2c/imx355.c` → `mt6855-seninf` (`seninf5`, `csi2`, 4 lanes) → `mt6855-camsv` (`/dev/video0`, `3280×2464 RG10`) |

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

1. **Raw Bayer capture (`SENINF` + `CAMSV` DMA): LIVE in mainline (`#55` CLOSED, `7.3.8-g9edd723686ac`). Hardware ISP6s (`CAMSYS` RAW-A/B/C + `IMGSYS` + `IPE`): out of scope.**
   - Checked `drivers/media/platform/mediatek/` and `drivers/staging/media/` in mainline `v7.3.8` (and `beryl-mainline-linux`): upstream has no MediaTek `seninf`, `camsys`, or `isp6s` driver. This tree implements a clean V4L2/Media-Controller raw Bayer capture pipeline (`mt6855-seninf` + `mt6855-camsv` + MT6855 SMI `LARB13`/`LARB14` + GenieZone `hyp-mmu type2` `mtk_iommu`) verified live on `imx355` (`3280×2464 RG10`).
   - **All four physical sensors (`s5khm2sp` `#50`, `s5kgd1sp` `#51`, `imx350` `#52`, `imx355` `#53`)** now have in-tree `drivers/media/i2c/` V4L2 drivers and live SENINF+CAMSV raw capture selectable via `media-ctl` on `/dev/media0` → `/dev/video0`.
   - Stock ISP6s 3A/demosaic/tuning lives in closed-source userspace libraries (`libcam.hal3a.v3.so`, `*_tuning.so`); mainline userspace post-processing pairs CAMSV raw Bayer output with `libcamera` software ISP.
2. **Flash / Torch & Night-Vision IR LED (`#33`, CLOSED):** Wired in `arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts` and `arch/arm64/configs/omnipha_mt6855_defconfig` using upstream `drivers/leds/flash/leds-sgm3140.c` (`CONFIG_LEDS_SGM3140=y`) and `drivers/leds/leds-gpio.c` (`CONFIG_LEDS_GPIO=y`), verified live on `7.3.8-g2ef2115ca73d`.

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
| Sensor driver (`imx355`) | **Bound live (`#53` CLOSED, `7.3.8-g0d3d0f62c843`)** (`CONFIG_VIDEO_IMX355=y`) | Wired on `i2c-7 @ 0x1a` with `CLK_TOP_CAMTG2_SEL` (`CMMCLK1` 24 MHz, `GPIO98`), GPIO-backed `avdd`/`dvdd`/`dovdd` (`GPIO117`/`9`/`182`), active-low `reset-gpios` (`GPIO30`), and Stage A `mt6855-seninf` media graph (`/dev/media0`, `/dev/v4l-subdev1`) |
| Sensor driver (`imx350`) | **Live monochrome capture (`#52` CLOSED, `7.3.8-g16696497c795`)** (`CONFIG_VIDEO_IMX350=y`) | Wired on `i2c-8 @ 0x10` with `CLK_TOP_CAMTG3_SEL` (`CMMCLK2` 24 MHz, `GPIO99`), shared GPIO-backed `avdd`/`dvdd`/`dovdd` (`GPIO117`/`9`/`182`), active-low `reset-gpios` (`GPIO31`), `seninf7` (`csi3`, 4 lanes), `MEDIA_BUS_FMT_Y10_1X10` / `V4L2_PIX_FMT_Y10` |
| Sensor drivers (`s5khm2sp`, `s5kgd1sp`) | **Missing upstream** | No in-tree drivers in `drivers/media/i2c/` (`#50` `cam0` CSI1/`seninf3`, `#51` `cam1` CSI0/`seninf1`) |
| Sensor MCLK clocks (`TOP_MUX_CAMTG[0..3]`) | **Wired in `clk-mt6855-peri.c` (`#53`)** | `CLK_TOP_CAMTG_SEL` (`8`), `CLK_TOP_CAMTG2_SEL` (`9`, `CMMCLK1` live-verified @ 24 MHz), `CLK_TOP_CAMTG3_SEL` (`10`), `CLK_TOP_CAMTG4_SEL` (`11`) + `univpll_192m_d4/8/10/16/32` |
| Power domains (`CAM_MAIN`, `CAM_SUBA`, `CAM_SUBB`, `CSI_RX`) | **Live (`#55` Stage B1, `7.3.8-ge3e58dfc4d8d`)** | SCPSYS PDs `9`, `10`, `11`, `15` + `MM_INFRA` (`13`) wired in `mt6855-scpsys-ufs.c` (`CAM_MAIN`→`CAM_SUBA`/`CAM_SUBB`, SPM MTCMOS + SRAM + INFRA_AO bus-prot) |
| CAMSYS & SENINF clocks | **Live (`#55` Stage B1, `7.3.8-ge3e58dfc4d8d`)** | `CAMSYS_SENINF_CGPDN` (624 MHz), `TOP_MUX_SENINF[0..3]` (499.2 MHz), `TOP_MUX_CAM_SEL` (624 MHz), `TOP_MUX_CAMTM_SEL`, `TOP_MUX_CAMTG5/6`, `camsys_main/rawa/rawb` (24 CG gates) |
| SMI LARB13/14 + M4U IOMMU | **Live (`#55` Stage B2 CLOSED, `7.3.8-g9edd723686ac`)** | `smi_disp_comm` (`0x1e801000`), `smi_cam_sub_comm0/2`, `LARB13` (`0x1a001000`), `LARB14` (`0x1a002000`), `disp_iommu` (`0x1e802000`) with GenieZone EL2 `hyp-mmu type2` (`SMC 0xbb00ffa4`/`0xbb00ffa7`, `coherent_walk`, `0x1000..0xfbffffff`), `CLK_IS_CRITICAL` on `mminfra_{gce_d,gce_m,smi,gce_26m}` |
| MIPI CSI-2 PHY + SENINF (`seninf5`) | **Live (`#55` Stage B2 CLOSED, `7.3.8-g9edd723686ac`)** | `mt6855-seninf` maps `0x1a004000` (32 KiB) + `mipi_rx` `0x11c80000` (64 KiB), attaches `CAM_MAIN`+`CSI_RX`, programs 4-lane D-PHY on `csi2` (`seninf5`) with `csi_efuse0..3`, routes `seninf5 → mux0 → cam_mux2` (`DT=0x2b`) |
| CAMSYS / CAMSV DMA (`camsv2`) | **Live (`#55` Stage B2 CLOSED, `7.3.8-g9edd723686ac`)** | `mt6855-camsv` (`0x1a092000`, IRQ 201, `iommu_group 0`, `vb2_dma_contig`, `/dev/video0`) captures contiguous `3280×2464 RG10` Bayer frames with zero IOMMU faults |
| ISP6s 3A / demosaic / tuning | **Closed vendor userspace** | Lives in `libcam.hal3a.v3.so`, `libcam.halisp.so`, `*_tuning.so`; mainline path uses raw Bayer + `libcamera` software ISP |

### Two-Stage Milestone Plan (`#53` + `#55`)

1. **Stage A — Sensor-only `imx355` milestone (`#53` — VERIFIED LIVE & CLOSED on `7.3.8-g0d3d0f62c843`, `2026-12-14`):**
   - **Clock wiring (`25b72a010`):** Added `CLK_TOP_CAMTG_SEL` (`8`, `CMMCLK0`), `CLK_TOP_CAMTG2_SEL` (`9`, `CMMCLK1` on `GPIO98`), `CLK_TOP_CAMTG3_SEL` (`10`, `CMMCLK2`), `CLK_TOP_CAMTG4_SEL` (`11`, `CMMCLK3`) and the `UNIVPLL` 192 MHz divider chain (`CLK_TOP_UNIVP_192M_D8` = `116`, 24 MHz) in `drivers/clk/mediatek/clk-mt6855-peri.c` (`CLK_CFG_3` `0x0030`/`0x0034`/`0x0038`, `CLK_CFG_UPDATE` `0x0004` bits `8..11`; offsets, shifts, and 8-entry `camtg_parents[]` verified directly against stock `clk-mt6855.ko` from `vendor_boot_a` ramdisk and `clk-mt8192.c`).
   - **Stage A Media Controller host (`6fb830c32`):** Added `drivers/media/platform/mediatek/seninf/mt6855-seninf.c` (`CONFIG_VIDEO_MEDIATEK_MT6855_SENINF=y`) exposing `/dev/media0` (`MT6855 SENINF`) and `/dev/v4l-subdev*` for attached sensors without touching unpowered SENINF/CAMSYS MMIO (CAM_MAIN PD 9 / CSI_RX PD 15 deferred to Stage B `#55`). Added chip-ID probe log in `drivers/media/i2c/imx355.c`.
   - **DTS, stock-FDT overlay, and defconfig (`0d3d0f62c`):** Added `i2c7` (`0x11db2000`, SPI 407) + `seninf@1a004000` to `mt6855.dtsi`; wired GPIO-backed `regulator-fixed` rails (`cam_vcamio` `GPIO182` 1.8 V, `cam3_vcama` `GPIO117` 2.8 V, `cam3_vcamd` `GPIO9` 1.2 V), `imx355@1a` (`sony,imx355`, `CLK_TOP_CAMTG2_SEL` @ 24 MHz, `reset-gpios` `GPIO30` `GPIO_ACTIVE_LOW`, 4-lane `360 MHz` CSI-2 endpoint), and `mt6855-seninf` in both `mt6855-cubot-kingkong-11.dts` and `drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.dtso` (disabling stock `camera_sub_two@1a`); enabled `CONFIG_VIDEO_IMX355=y` and `CONFIG_VIDEO_MEDIATEK_MT6855_SENINF=y` in `omnipha_mt6855_defconfig`.
   - **Live measured results (`7.3.8-g0d3d0f62c843`, Cubot KingKong 11 `KINGKONG_11`):**
     - Kernel probe: `imx355 7-001a: detected imx355 sensor (chip id 0x0355)` (`rc=0`, `39,162 µs`); `mt6855-seninf: bound sensor subdev imx355 7-001a`, `Stage A media graph ready`.
     - Media graph (`media-ctl -p -d /dev/media0`): `entity 3: imx355 7-001a` (`/dev/v4l-subdev1`, `SRGGB10_1X10/3280x2464`) -> `entity 1: mt6855-seninf` (`/dev/v4l-subdev0`) `[ENABLED,IMMUTABLE]`.
     - V4L2 subdev formats & controls (`v4l2-ctl -d /dev/v4l-subdev1`): `MEDIA_BUS_FMT_SRGGB10_1X10` (`0x300f`), 14 Bayer frame sizes (`3280x2464` down to `820x616`), 11 controls (`exposure`, `horizontal_flip`, `vertical_flip`, `camera_orientation=1 (Back)`, `vertical_blanking`, `horizontal_blanking=392`, `analogue_gain`, `link_frequency=360000000`, `pixel_rate=288000000`, `test_pattern`, `digital_gain`).
     - Hardware register R/W round-trip (runtime-PM resumed `7-001a`, `camtg2_sel` 24 MHz `hw enable N -> Y`, all 3 regulators `use 0 -> 1`): direct `/dev/i2c-7 @ 0x1a` readback verified `0x0016 = 0x0355`; `v4l2-ctl --set-ctrl=test_pattern=2` drove reg `0x0600` `0x0000 -> 0x0002 -> 0x0000` on restore; `v4l2-ctl --set-ctrl=analogue_gain=256` drove reg `0x0204` `0x0000 -> 0x0100 -> 0x0000` on restore.
     - Clean idle power-down (autosuspend): `runtime_status=suspended`, `camtg2_sel` `enable=0` (`hw enable N`), `cam_vcamio`/`cam3_vcama`/`cam3_vcamd` `use=0`, `GPIO9`/`30`/`117`/`182` all `out lo`.
2. **Stage B1 — Camera power domains, CAMSYS/SENINF clocks, and live `SENINF_TOP` MMIO (`#55` Stage B1 — VERIFIED LIVE on `7.3.8-ge3e58dfc4d8d`, `2026-12-15`, commit `f3925cd18`):**
   - **SCPSYS power domains (`drivers/pmdomain/mediatek/mt6855-scpsys-ufs.c`, `include/dt-bindings/power/mediatek,mt6855-power.h`):**
     - Verified register offsets, status masks, SRAM PDN/ACK bits, and INFRA_AO bus protection directly from stock `mtk-scpsys-mt6855.ko`, `mtk-scpsys.ko`, and live `/dev/mem` reads on SPM (`0x1c001000`) and INFRA_AO (`0x10001000`).
     - Added always-on `MM_INFRA` (`id=13`, parent of `CAM_MAIN`) plus HW-controlled MTCMOS domains:
       - `CAM_MAIN` (`id=9`): `ctl=0xe44`, `SPM_PWR_STATUS` (`0xf34`/`0xf38`) `BIT(17)`, SRAM `BIT(8)`/`BIT(12)`, lazy-prepared basic clock `cam` (`CLK_TOP_CAM_SEL` 624 MHz), subsys CG_CLR `0x000c0005` @ `0x1a000008`, INFRA_AO bus-prot `MMSYS0` (`0xc14`/`0xc18`/`0xc1c`, `BIT(16)|BIT(26)`) + `MMSYS1` (`0xc24`/`0xc28`/`0xc2c`, `BIT(9)|BIT(10)`).
       - `CAM_SUBA` (`id=10`, child of `CAM_MAIN`): `ctl=0xe4c`, `BIT(19)`, SRAM `BIT(8)`/`BIT(12)`.
       - `CAM_SUBB` (`id=11`, child of `CAM_MAIN`): `ctl=0xe50`, `BIT(20)`, SRAM `BIT(8)`/`BIT(12)`.
       - `CSI_RX` (`id=15`): `ctl=0xf48`, `IS_PWR_CON_ON` (`BIT(30)|BIT(31)`), no SRAM/bus-prot.
   - **CAMSYS & SENINF clocks (`drivers/clk/mediatek/clk-mt6855-peri.c`, `include/dt-bindings/clock/mediatek,mt6855-clk.h`):**
     - Added TOPCKGEN muxes & parents: `CLK_TOP_CAMTG5_SEL` (12), `CLK_TOP_CAMTG6_SEL` (13), `CLK_TOP_SENINF_SEL` (48), `CLK_TOP_SENINF1_SEL` (49), `CLK_TOP_SENINF2_SEL` (50), `CLK_TOP_SENINF3_SEL` (51), `CLK_TOP_CAM_SEL` (77), `CLK_TOP_CAMTM_SEL` (78), `CLK_TOP_CAM_CK` (183), and `TOP_UNIVPLL_D6_D8` / `MAINPLL`/`MMPLL` parent factors.
     - Added `clk_mt6855_cam_drv` (`mediatek,mt6855-camsys_main` @ `0x1a000000` 18 gates including `CLK_CAM_M_SENINF` = `CAMSYS_SENINF_CGPDN`, `camsys_rawa` @ `0x1a04f000` 3 gates, `camsys_rawb` @ `0x1a06f000` 3 gates) with `.shared_io = true` and `.need_runtime_pm = true`.
   - **SENINF Stage B1 MMIO & debugfs (`drivers/media/platform/mediatek/seninf/mt6855-seninf.c`):**
     - Maps `seninf_top` (`0x1a004000`, size `0x4000`), attaches `cam_main` + `csi_rx` via `devm_pm_domain_attach_list()`, binds `CAMSYS_SENINF_CGPDN` + `TOP_MUX_SENINF[0..3]`, parses per-instance `seninf@0` (`seninf1`) child nodes, logs live `SENINF_TOP` registers on probe, and exposes read-only `/sys/kernel/debug/mt6855-seninf/regs` (powered on demand via runtime PM + clock enable, then cleanly powered off).
   - **Live measured results (`7.3.8-ge3e58dfc4d8d`, Cubot KingKong 11 `KINGKONG_11`, `2026-12-15`):**
     - SCPSYS MTCMOS transitions (`dmesg` + `/sys/kernel/debug/pm_genpd/pm_genpd_summary`): `CAM_MAIN` (`0xc000000d` ON / `0x00001112` OFF), `CAM_SUBA` (`0xc000000d` / `0x00001112`), `CAM_SUBB` (`0xc000000d` / `0x00001112`), `CSI_RX` (`0xc000010d` / `0x00000112`); all 4 camera PDs rest cleanly in `off-0` (`suspended`) when idle under `mt6855-mm_infra (on)`.
     - Live `SENINF_TOP` hardware register readout (identical across probe and two consecutive `/sys/kernel/debug/mt6855-seninf/regs` reads; zero SError/bus fault):

| Register | Offset | Live Measured Value (`7.3.8-ge3e58dfc4d8d`) | Meaning |
|---|---|---|---|
| `SENINF_TOP_CTRL` | `0x0000` | `0x00000000` | Idle reset state |
| `SENINF_TOP_CMODEL_PAR` | `0x0004` | `0x00000000` | Idle reset state |
| `SENINF_TOP_MUX_CTRL_0` | `0x0010` | **`0x03020100`** | Identity byte map for SENINF0..3 |
| `SENINF_TOP_MUX_CTRL_1` | `0x0014` | **`0x00000004`** | Identity map for SENINF4 |
| `SENINF_TOP_CAM_MUX` | `0x0400` | **`0x03020100`** | CAM_MUX0..3 reset routing |
| `SENINF_CAM_MUX_CTRL1` | `0x0404` | **`0x07060504`** | CAM_MUX4..7 reset routing |
| `SENINF_CAM_MUX_CTRL2` | `0x0408` | **`0x0b0a0908`** | CAM_MUX8..11 reset routing |
| `SENINF_CAM_MUX_IRQ_EN` / `STA` | `0x04a0` / `0x04a8` | `0x00000000` / `0x00000000` | No pending IRQs |
| `seninf1` (`SENINF_CTRL`..`MUX_IRQ_STA`) | `0x0200..0x0d18` | `0x00000000` | Unconfigured receiver idle |

     - Clocks verified in `/sys/kernel/debug/clk/clk_summary`: `CAMSYS_SENINF_CGPDN` = `624,000,000 Hz`, `TOP_MUX_SENINF[0..3]` = `499,200,000 Hz`, `cam_sel` = `624,000,000 Hz`, all 24 `cam_m_*` / `cam_ra_*` / `cam_rb_*` gates registered with zero deadlocks.
     - Media graph & sensor non-regression: `imx355 7-001a: detected imx355 sensor (chip id 0x0355)`; `media-ctl -p -d /dev/media0` shows `imx355 7-001a` (`/dev/v4l-subdev1`, `SRGGB10_1X10/3280x2464`) → `mt6855-seninf` (`/dev/v4l-subdev0`) `[ENABLED,IMMUTABLE]`; zero deferred camera devices.
     - Camera power/reset GPIOs verified via `imx355` runtime-PM `auto → on → auto` (`1000 ms` autosuspend): `GPIO9` (`VCAMD`), `GPIO30` (`RST`, `ACTIVE LOW`), `GPIO117` (`VCAMA`), `GPIO182` (`VCAMIO`) transitioned cleanly `out lo` → `out hi` → `out lo` with no stuck rail.
3. **Stage B2 — Raw Bayer frame capture via SENINF + CAMSV DMA (`#55` — VERIFIED LIVE & CLOSED on `7.3.8-g9edd723686ac`, `2026-12-15`, commits `f5b05ae6c` + `5ec54b7a0` + `9edd72368`):**
   - **Live Pipeline Architecture & Key Silicon Findings:**
     1. **CSI-2 D-PHY RX & SENINF5 → MUX0 → CAM_MUX2 (`drivers/media/platform/mediatek/seninf/mt6855-seninf.c`, `mt6855-seninf-regs.h`):**
        - Maps `seninf_top` (`0x1a004000..0x1a00bfff`, 32 KiB) and `mipi_rx` (`0x11c80000..0x11c8ffff`, 64 KiB, `csi2` PHY bank for `seninf5` at offset `+0x4000`), reads `csi_efuse0..3` (`0x11c101b4..0x1c0`: `0x8ca318c4`, `0x8ca318c4`, `0x8c631880`, `0x8ca31880`), parses the 4-lane `imx355` CSI-2 fwnode endpoint, and routes `seninf5 (csi2, 4 lanes) -> mux0 -> cam_mux2` (`3280×2464`, `DT=0x2b` RAW10) on `s_stream(1)`.
        - Attaches SCPSYS PDs `cam_main` (`id=9`) + `csi_rx` (`id=15`) and enables `CAMSYS_SENINF_CGPDN` (`624 MHz`), `TOP_MUX_SENINF[0..3]` (`499.2 MHz`), and `TOP_UNIVPLL_D6_D8` (`52 MHz`) strictly during active streaming, powering all camera PDs back to `off-0` cleanly when idle.
     2. **MMINFRA Critical Clocks (`drivers/clk/mediatek/clk-mt6855-peri.c`, `9edd72368`):**
        - Enabling `smi_disp_comm` (`0x1e801000`) + `disp_iommu` (`0x1e802000`) exposed a display regression on the first Stage B2 boot (`7.3.8-g319ef6308cae-dirty`): when `smi_disp_comm` runtime-suspended at idle, CCF hardware-gated `mminfra_gce_d`, `mminfra_gce_m`, `mminfra_smi`, and `mminfra_gce_26m`, stalling `mediatek-drm`/`cmdq` (whose `LARB0` stays in physical bypass) with recurring `flip_done timed out` / `[CRTC:61:crtc-0] vblank wait timed out` every ~32 s. Marking all four MMINFRA clocks `CLK_IS_CRITICAL` eliminated the timeouts completely (`0` timeouts, `deck NRestarts=0`).
     3. **GenieZone EL2 `hyp-mmu type2` on `disp_iommu` (`drivers/iommu/mtk_iommu.c`, `9edd72368`):**
        - KingKong 11 runs MediaTek GenieZone EL2 (`mblock-4-gz` + `mblock-15-platform_mtksmmu_protpgd` @ `0x7d000000..0x7f1fffff`), which hardware-locks `disp_iommu` (`0x1e802000`) `REG_MMU_PT_BASE_ADDR` to `0x7d100000` (protected EL2 memory).
        - Matching stock `mtk_iommu.ko`, MT6855 `disp_iommu` probes `SMC 0xbb00ffa4` (`res.a0 == 1` → `HAS_HYPMMU_TYPE2`), enables `coherent_walk = true`, allocates 32-bit `< 4 GiB` shadow ARMv7s page tables (no `PGTABLE_PA_35_EN`), uses IOVA window `0x1000..0xfbffffff` (`mt6855_disp_domain`), fixes `larbid_remap` for `LARB13`/`LARB14`, and mirrors shadow PTEs into EL2 on map/unmap via `SMC 0xbb00ffa7(MTK_IOMMU_TLB_ADDR(start), MTK_IOMMU_TLB_ADDR(end), 0)`. Result: **zero IOMMU faults** during DMA.
     4. **CAMSV2 Raw DMA V4L2/vb2 Driver (`drivers/media/platform/mediatek/seninf/mt6855-camsv.c`, `9edd72368`):**
        - Defers probe (`-EPROBE_DEFER`) until `device_iommu_mapped(dev)` binds `iommu_group 0` (`LARB13`/`LARB14`), preventing boot probe-order races.
        - Programs plain `CAMSV_IMGO_STRIDE = stride` (`0x19a0` = `6560 B/line`, without `CAMSV_IMGO_STRIDE_BUS_EN` `0x080f0000` which padded pixels to 16-byte beats) for contiguous 10-bit Bayer rows (`3280 × 16-bit container`, 10-bit pixels left-aligned by 4 bits).
        - Disables FBC (`CAMSV_FBC_IMGO_CTL1 = 0`) and double-buffer gating (`DB_EN = 0`, `CAMSV_MODULE_EN = 0x19`) so `CAMSV_IMGO_BASE_ADDR` rotates cleanly on every `PASS1_DON` IRQ across all queued `vb2_dma_contig` buffers.
   - **Live Measured Media Graph & Capture Proof (`7.3.8-g9edd723686ac`, Cubot KingKong 11 `KINGKONG_11`, `2026-12-15`):**
     - **Probes (`dmesg`):** `imx355 7-001a: detected imx355 sensor (chip id 0x0355)` (`22,476 µs`); `mt6855-seninf 1a004000.seninf: Stage B2 media graph ready (1 seninf instance)` (`149,000 µs`); `mtk-iommu 1e802000.iommu: hyp-mmu type2 enabled, turning on coherent_walk`; `mt6855-seninf 1a004000.seninf: linked mt6855-seninf:1 -> mt6855-camsv:0`; `mt6855-camsv 1a092000.camsv2_legacy: MT6855 CAMSV raw capture DMA registered (video0, IRQ 201, 6 clocks)` (`21,381 µs`, attached to `iommu_groups/0`).
     - **Media topology (`media-ctl -p -d /dev/media0`):** `entity 4: imx355 7-001a` (`/dev/v4l-subdev1`, `SRGGB10_1X10/3280x2464`) → `entity 1: mt6855-seninf` (`/dev/v4l-subdev0`) → `entity 12: mt6855-camsv` (`/dev/video0`), both links `[ENABLED,IMMUTABLE]`.
     - **Live 5-frame optical Bayer capture (`v4l2-ctl -d /dev/video0 --set-fmt-video=width=3280,height=2464,pixelformat=RG10 --stream-mmap=4 --stream-count=5 --stream-to=/tmp/imx355.raw`, `exposure=2000`, `analogue_gain=480`):**
       - Saved `/tmp/imx355.raw`: **`80,819,200 B`** (`5 × 16,163,840 B`, SHA-256 `797a22483696e897fe5d326288e03277db953576ad477f6d8ae4b25d10a8d4dc`).
       - Per-frame pixel statistics (10-bit RGGB values left-aligned `<< 4` in 16-bit LE container):
         - `frame 0`: `nz_bytes=5,066,726/16,163,840 (31.35%)`, `nz_rows=2464/2464`, `head_u16_mean=419.25`, `mid_u16_mean=395.33`, `mid_10bit_mean=24.69` (`min=0, max=68`)
         - `frame 1`: `nz_bytes=5,060,885/16,163,840 (31.31%)`, `nz_rows=2464/2464`, `head_u16_mean=419.68`, `mid_u16_mean=419.67`, `mid_10bit_mean=26.22` (`min=0, max=83`)
         - `frame 2`: `nz_bytes=5,066,951/16,163,840 (31.35%)`, `nz_rows=2464/2464`, `head_u16_mean=419.48`, `mid_u16_mean=395.04`, `mid_10bit_mean=24.69` (`min=0, max=69`)
         - `frame 3`: `nz_bytes=5,064,256/16,163,840 (31.33%)`, `nz_rows=2464/2464`, `head_u16_mean=419.31`, `mid_u16_mean=419.41`, `mid_10bit_mean=26.22` (`min=0, max=82`)
         - `frame 4`: `nz_bytes=5,069,436/16,163,840 (31.36%)`, `nz_rows=2464/2464`, `head_u16_mean=419.43`, `mid_u16_mean=395.08`, `mid_10bit_mean=24.68` (`min=0, max=76`)
     - **Supporting IMX355 hardware color-bar capture (`test_pattern=2`, `3280×2464 RG10`):** `frame 0/2/4` all `nz_bytes=3,233,508/16,163,840 (20.00%)`, `mid_u16_mean=3244.14`, `mid_max=16368` (`1023 << 4`), exact RGGB 10-bit color-bar sequence `[1023, 1023, 0, 0, 1023, 0, 0, 0]` on row 100. *(Note: internal SENINF TG `test_pattern=1` timed out `rc=124` without separate TG clock/mux plumbing; live CSI-2 sensor streaming + IMX355 hardware color bars pass cleanly.)*
     - **Live Active Register Reference (captured mid-stream on `7.3.8-g9edd723686ac`, 15-frame run `irq=30 vs1=15 pass1=15 err=0 seq=15`):**

| Block | Register | Live Active Value | Meaning |
|---|---|---|---|
| `SENINF_TOP` | `MUX_CTRL_0` (`0x0010`) | `0x03020104` | `mux0` ← `seninf5` (`4`) |
| `SENINF_TOP` | `CAM_MUX0` (`0x0400`) / `CAM_MUX_EN` | `0x03000100` / `0x0000ffff` | `cam_mux2` ← `mux0`, enabled |
| `SENINF_TOP` | `CAM_MUX2_CHK` / `OPT` | `0x09a019a0` / `0x002b0003` | `2464 × 6560 B`, `DT=0x2b` (RAW10) |
| `SENINF_TOP` | `PHY_CTL` / `SENINF5_CTRL` | `0x00000001` / `0x00000001` | CSI-2 PHY + `seninf5` enabled |
| `SENINF5_CSI2` | `CSI2_CTRL` / `CSI2_EN` | `0x00000001` / `0x0000000f` | 4-lane D-PHY active (`0xf`) |
| `MIPI_RX_CSI2` | `ANA00` / `ANA20` / `DPHY_EN` / `SEL` | `0x00674713` / `0x203f613f` / `0x00000f01` / `0x80403102` | 4-lane RX analog + digital PHY active |
| `CAMSV2` | `MODULE_EN` / `FMT_SEL` / `CLK_EN` | `0x00000019` / `0x00000001` / `0x00008005` | TG+IMGO+PAK enabled (`DB_EN=0`), RAW10 |
| `CAMSV2` | `INT_EN` / `TG_SEN_MODE` / `TG_VF_CON` | `0x00031c71` / `0x00000001` / `0x00000001` | VS1 + PASS1_DON + err IRQs, viewfinder ON |
| `CAMSV2` | `TG_GRAB_PXL` / `TG_GRAB_LIN` / `TG_FRMSIZE` | `0x0cd00000` / `0x09a00000` / `0x0cd009a1` | `3280 × 2464` grab window |
| `CAMSV2` | `IMGO_BASE` / `XSIZE` / `YSIZE` / `STRIDE` | `0xfa000000` / `0x0000199f` / `0x0000099f` / `0x000019a0` | 32-bit IOVA, `6560 B/line × 2464 lines` |

     - **Power domains & clocks measured ON mid-stream (and cleanly OFF at idle):**
       - Active during stream: `mt6855-mm_infra=on`, `mt6855-cam_main=on`, `mt6855-csi_rx=on`; `CAMSYS_SENINF_CGPDN=624 MHz (Y)`, `TOP_MUX_SENINF[0..3]=499.2 MHz (Y)`, `TOP_UNIVPLL_D6_D8=52 MHz (Y)`, `camtg2_sel=24 MHz (Y)`, `cam_sel=624 MHz (Y)`, `mminfra_{gce_d,gce_m,smi,gce_26m}=26 MHz (Y)`.
       - Idle after stream stop: `cam_main`/`cam_suba`/`cam_subb`/`csi_rx` all `off-0`, `imx355 7-001a` `suspended`, all camera GPIOs (`5, 9, 29, 30, 31, 32, 113, 117, 119, 120, 121, 182`) `out lo`.
       - **Zero faults:** `0` IOMMU faults, `0` SErrors/Oops/BUG/panic, `0` `[STP] <ASSERT>`, `0` `flip_done`/`vblank` timeouts.
     - **Userspace note:** Raw Bayer/monochrome demosaic/AWB/AE remains out-of-kernel (`libcamera` SoftISP). Remaining two sensors (`#50` `s5khm2sp`, `#51` `s5kgd1sp`) stay OPEN for in-tree sensor drivers.
4. **Night-Vision `imx350` Stage A Driver + Live Monochrome Capture (`#52` — VERIFIED LIVE & CLOSED on `7.3.8-g16696497c795`, `2026-12-15`, commit `16696497c`):**
   - **Stock `CUSTOM_CFG` CSI/SENINF Mapping (verified from `libcameracustom.so` + `libcam.halsensor.so`):**
     - `cam0` (`s5khm2sp`): `CMMCLK3` (`GPIO100`) → `CSI1` → `seninf3` (`reg = <2>`, offset `0x2000`, PHY `0x11c84000`)
     - `cam1` (`s5kgd1sp`): `CMMCLK0` (`GPIO97`) → `CSI0` → `seninf1` (`reg = <0>`, offset `0x0000`, PHY `0x11c80000`)
     - **`cam2` (`imx350`): `CMMCLK2` (`GPIO99`, `CLK_TOP_CAMTG3_SEL`) → `CSI3` → `seninf7` (`reg = <6>`, offset `0x6000`, PHY `0x11c8c000`)**
     - `cam3` (`imx355`): `CMMCLK1` (`GPIO98`, `CLK_TOP_CAMTG2_SEL`) → `CSI2` → `seninf5` (`reg = <4>`, offset `0x4000`, PHY `0x11c88000`)
   - **Driver Design & Documented Register Reference (`drivers/media/i2c/imx350.c`, `CONFIG_VIDEO_IMX350=y`):**
     - Modeled on `drivers/media/i2c/imx355.c` using `v4l2-cci` (16-bit big-endian I2C register map), `pm_runtime` (`1000 ms` autosuspend), shared GPIO-backed `avdd`/`dvdd`/`dovdd` (`GPIO117`/`9`/`182`), active-low `reset-gpios` (`GPIO31`), and `CLK_TOP_CAMTG3_SEL` (`24 MHz`, `CMMCLK2` `GPIO99`).
     - Advertises monochrome `MEDIA_BUS_FMT_Y10_1X10` (`0x200a`) with two 4-lane D-PHY modes: `2592×1936` (2×2 binned default, `LLP=6648`, `FLL=2104`, `399 MHz` link freq / `798 Mbps/lane`, `319.2 MPix/s`) and `5184×3880` (full 20 MP, `LLP=6720`, `FLL=4080`, `842.4 MHz` link freq / `1684.8 Mbps/lane`, `673.92 MPix/s`).
     - Documented SMIA/CCS control registers touched by the driver:

| Register | Width | Symbol | Function |
|---|---|---|---|
| `0x0016` | 16-bit BE | `IMX350_REG_CHIP_ID` | Sensor chip ID (`0x0350`) |
| `0x0100` | 8-bit | `IMX350_REG_MODE_SELECT` | `0x00` standby, `0x01` MIPI CSI-2 streaming |
| `0x0101` | 8-bit | `IMX350_REG_ORIENTATION` | Bit 0 H-flip, bit 1 V-flip |
| `0x0104` | 8-bit | `IMX350_REG_GROUP_HOLD` | Grouped parameter hold (`0x01` hold, `0x00` release) |
| `0x0136` | 16-bit BE | `EXCK_FREQ` | External clock in 8.8 MHz fixed-point (`0x1800` = 24 MHz) |
| `0x0138` | 8-bit | `IMX350_REG_TEMP_SENS_CTL` | On-die temperature sensor enable (`0x01`) |
| `0x0202` | 16-bit BE | `IMX350_REG_EXPOSURE` | Coarse integration time in lines (`1..FLL-20`) |
| `0x0204` | 16-bit BE | `IMX350_REG_ANALOG_GAIN` | Global analog gain (`0..960`, `1024 / (1024 - val)`) |
| `0x020e` | 16-bit BE | `IMX350_REG_DIG_GAIN_GLOBAL` | Global digital gain in 8.8 fixed-point (`256..4095`, `0x0100 = 1.0×`) |
| `0x0340` / `0x0342` | 16-bit BE | `FLL` / `LLP` | Frame length lines / line length pixel clocks |
| `0x0600` | 16-bit BE | `IMX350_REG_TEST_PATTERN` | Test pattern mode (`0` off, `1` solid, `2` bars, `3` fade bars, `4` PN9) |

   - **Multi-Sensor SENINF & Monochrome CAMSV Support (`mt6855-seninf.c`, `mt6855-camsv.c`):**
     - Extended `mt6855-seninf` to allocate one sink pad per configured `seninf@N` child (`pad 0`: `seninf7` CSI3 `imx350 8-0010`; `pad 1`: `seninf5` CSI2 `imx355 7-001a`; `pad 2`: immutable source → `mt6855-camsv:0`) with mutually exclusive `.link_setup` and per-instance streaming routing.
     - Added `V4L2_PIX_FMT_Y10` (`'Y10 '`, 16-bit unpacked container, `DT=0x2b`) and `V4L2_PIX_FMT_Y10P` (`'Y10P'`, MIPI RAW10 packed) to `mt6855-camsv`.
   - **Live Measured Proof (`7.3.8-g16696497c795`, Cubot KingKong 11 `KINGKONG_11`, `2026-12-15`):**
     - **Bind & I2C round-trip:** `imx350 8-0010: detected imx350 sensor (chip id 0x0350)` (`rc=0`, `21,055 µs`). Direct `/dev/i2c-8 @ 0x10` readback confirmed `0x0016 = 0x0350`; V4L2 control writes verified `test_pattern` reg `0x0600` (`0x0000 → 0x0002 → 0x0000`) and `analogue_gain` reg `0x0204` (`0x0000 → 0x0100 → 0x0000`).
     - **Media graph (`media-ctl -p -d /dev/media0`):** `entity 5: imx350 8-0010` (`/dev/v4l-subdev1`, `Y10_1X10/2592x1936`, `crop.bounds:(0,0)/5184x3880`) → `entity 1: mt6855-seninf:0 [ENABLED]`; `entity 9: imx355 7-001a` (`/dev/v4l-subdev2`, `SRGGB10_1X10/3280x2464`) → `entity 1: mt6855-seninf:1 []`; `mt6855-seninf:2` → `entity 19: mt6855-camsv:0` (`/dev/video0`, `[ENABLED,IMMUTABLE]`).
     - **Mid-stream hardware proof (`2592×1936 Y10`):** `SENINF_TOP_MUX_CTRL_0 = 0x03020106` (`mux0 ← seninf7`), `SENINF_CAM_MUX2_CHK = 0x07901440` (`1936 × 5184 B`, `opt = 0x002b0003`), `SENINF_TOP_PHY_CTL(3) = 0x1`, `SENINF7 CTRL=0x1 CSI2_CTRL=0x1 CSI2_EN=0xf`, `MIPI_RX_CSI3 ANA00=0x00674713 ANA20=0x203f613f DPHY_EN=0x00000f01 SEL=0x80403102`, `CAMSV_TG_FRMSIZE = 0x0a200791` (`2592 × 1936`), `IMGO_XSIZE=0x143f`, `YSIZE=0x078f`, `STRIDE=0x1440`, `err=0`.
     - **Live 5-frame monochrome captures (`v4l2-ctl -d /dev/video0 --set-fmt-video=width=2592,height=1936,pixelformat="Y10 " --stream-mmap=4 --stream-count=5`, `exposure=2000`, `analogue_gain=480`, `10,036,224 B/frame`, `50,181,120 B` per kept file):**

| Capture & Kept File | SHA-256 | Non-Zero Bytes / Frame | Full `u16` Mean | Mid-Row `10-bit` Max | Notes |
|---|---|---|---|---|---|
| **IR LED OFF** (`/root/imx350-ir-off.raw`) | `13e66d40a233…` | `2,512,087–2,514,633` (**`25.03–25.06%`**) | `406.54–413.29` | `65` | Ambient dark-bench baseline |
| **IR LED `GPIO4` ON** (`/root/imx350-ir-on.raw`) | `7f645a43d667…` | `3,949,439–3,950,519` (**`39.35–39.36%`**, **+57%**) | `598.96–604.89` (**+47%**) | `308–311` (**4.8×**) | `/sys/class/leds/ir:torch` ON (`GPIO4` `0111001110 → 0100001110`) |
| **Hardware Bars** (`test_pattern=2`, `/root/imx350-bars.raw`) | `bf3cc367a50b…` | `3,010,512–3,014,096` (**`30.00–30.03%`**) | `4,869.82–4,957.08` | `1023` (`0x3ff0`) | Row 0 8-bar values `[1023, 1023, 1023, 1023, 0, 0, 0, 0]` |

       *(Note: In the `2592×1936` 2×2-binned mode, 192 interleaved even rows per frame read zero across both optical and bar captures — consistent with IMX350's PDAF/metadata blank-line cadence in the preview table — while `1,744/1,936` active rows carry live 10-bit monochrome pixel data.)*
     - **Multi-sensor non-regression & clean idle:** Live `media-ctl` switch to `imx355 7-001a` captured 5/5 `3280×2464 RG10` frames (`80,819,200 B`, `err=0`), then switched cleanly back to `imx350 8-0010`. At idle, both sensors are `suspended`, `cam_main`/`cam_suba`/`cam_subb`/`csi_rx` are `off-0`, `camtg2_sel`/`camtg3_sel` are disabled (`N`), and all camera/IR GPIOs (`4, 5, 9, 29, 30, 31, 32, 113, 117, 119, 120, 121, 182`) rest `out lo`. Zero IOMMU faults, zero SErrors, zero `[STP] <ASSERT>`, zero `flip_done` timeouts.
5. **Rear Main 108 MP `s5khm2sp` Driver + SENINF C-PHY / 4-Pixel Mode + CAMSV2 FIFO Fix (`#50` — VERIFIED LIVE & CLOSED on `7.3.8-g61a78019bff6`, `2026-12-15`, commit `363457c0d`):**
   - **Driver Design (`drivers/media/i2c/s5khm2sp.c`, `CONFIG_VIDEO_S5KHM2SP=y`):**
     - Mainline V4L2/CCI subdev driver (`samsung,s5khm2sp`, 16-bit big-endian I2C register map on `i2c-2 @ 0x10`), `pm_runtime` (`1000 ms` autosuspend), GPIO-backed regulators `avdd` (`GPIO121`), `avdd1` (`GPIO120`), `dvdd` (`GPIO119`), shared `dovdd` (`GPIO182`), active-low `reset-gpios` (`GPIO32`), active-high `powerdown-gpios` (`GPIO26`), and `CMMCLK3` (`GPIO100`, `CLK_TOP_CAMTG4_SEL` 24 MHz).
     - Advertises `MEDIA_BUS_FMT_SGRBG10_1X10` (`BA10`) with two 3-trio MIPI CSI-2 C-PHY (`1.496 Gsps/trio`, `pixel_rate = 1,009,800,000 Hz`) modes: `4000×3000` (3×3 Nonacell-binned default @ 30 fps, `LLP=11088`, `FLL=4810`) and `2000×1500` (6×6 binned @ 120 fps, `LLP=11088`, `FLL=1532`), with 11 V4L2 controls (`exposure`, `analogue_gain`, `digital_gain`, `vertical_blanking`, `horizontal_blanking`, `hflip`, `vflip`, `test_pattern`, `link_frequency`, `pixel_rate`, `camera_orientation`).
   - **SENINF MIPI C-PHY RX, 4-Pixel Mode & CAMSV2 FIFO Threshold Fix (`mt6855-seninf.c`, `mt6855-seninf-regs.h`, `mt6855-camsv.c`):**
     - **3-Trio C-PHY RX:** Parsed from `bus-type = <MEDIA_BUS_TYPE_CSI2_CPHY>` DT endpoint: programs `MIPI_RX_ANA00_CSI` (`BIT(20)` `CPHY_EN`), `MIPI_RX_ANA14_CSI = 0x0357`, `ANA08`/`0C`/`10`/`18`/`1C`/`F0` C-PHY trims, `MIPI_RX_CPHY_OFF` (`+0x3000`, `T0_CTRL BIT(4)`, `TRIO_EN = 0x7`), `SENINF_TOP_PHY_SENINF_CTL(1) = 0x2`, `SENINF_CSI2_OPT BIT(0) = 1`, and `SENINF_CSI2_HDR_MODE_0 = 0x402` (3 trios).
     - **4-Pixel Datapath (`pix_mode = 2`):** At `1009.8 MPix/s` (`4000 px / 6.93 µs`), 1-pixel mode (`499.2 MHz` = `8.01 µs/line`) overflowed `SENINF_MUX0` FIFO (`IRQ = 0x0d`) and dropped ~28 lines/frame (`CAMSV_INT_TG_ERR`). Exporting `mt6855_seninf_get_pix_mode()` enables 4-pixel mode for C-PHY across `SENINF_MUX_CTRL_1[9:8] = 2`, `SENINF_CAM_MUX_CHK_CTL[1:0] = 2`, `CAMSV_PAK[6:5] = 2` (`0x40`), and `CAMSV_TG_SEN_MODE BIT(13) = 1` (`0x2001`), yielding `1996.8 MPix/s` drain capacity (`2.00 µs/line`, `SENINF_CAM_MUX2_CHK = 0x0bb80fa0`, `err = 0`). D-PHY sensors stay in 1-pixel mode (`pix_mode = 0`).
     - **CAMSV2 IMGO DMA FIFO Threshold Fix:** Stock `DMAO_CAMSV_B::_config()` uses `0x80000080` (`CON`) / `0x00400030` (`CON2`) / `0x00200010` (`CON3`) for `camsv2..7` (`128`-word physical FIFO). The previous `0x80000280` / `0x01800120` values (from `camsv1`'s larger FIFO) caused `camsv2` IMGO to write `0x1000` B every `0x2800` B (dropping 60% of every frame across all sensors). Fixing `CAMSV_IMGO_CON`/`CON2` to `0x80000080`/`0x00400030` lifted all four cameras (`s5khm2sp`, `s5kgd1sp`, `imx355`, `imx350`) to **`100.00%` non-zero optical pixels** and bit-exact 8-bar SMPTE color bars.
   - **Documented Samsung SMIA/CCS Register Reference (shared by `s5khm2sp` and `s5kgd1sp`):**

| Register | Width | Symbol | Function |
|---|---|---|---|
| `0x0000` | 16-bit BE | `REG_CHIP_ID` | Model ID (`0x1ad2` S5KHM2SP, `0x0841` S5KGD1SP) |
| `0x0002` | 16-bit BE | `REG_REVISION` | Silicon revision (`0xa000` S5KHM2SP, `0xb000` S5KGD1SP) |
| `0x0100` | 8-bit | `REG_MODE_SELECT` | `0x00` standby, `0x01` MIPI CSI-2 streaming |
| `0x0101` | 8-bit | `REG_ORIENTATION` | Bit 0 H-flip, bit 1 V-flip (updates GRBG Bayer phase) |
| `0x0104` | 8-bit | `REG_GROUP_HOLD` | Grouped parameter hold (`0x01` hold, `0x00` release) |
| `0x0202` | 16-bit BE | `REG_EXPOSURE` | Coarse integration time in lines |
| `0x0204` | 16-bit BE | `REG_ANALOG_GAIN` | Analog gain (`value / 32×`: `32..1280` HM2, `32..512` GD1) |
| `0x020e` | 16-bit BE | `REG_DIG_GAIN` | Digital gain in 8.8 fixed-point (`256..4095`, `0x0100 = 1.0×`) |
| `0x0340` / `0x0342` | 16-bit BE | `FLL` / `LLP` | Frame length lines / line length pixel clocks |
| `0x0600` | 16-bit BE | `REG_TEST_PATTERN` | Test pattern (`0` off, `1` solid, `2` color bars, `3` fade bars, `4` PN9) |
| `0x6028` / `0x602a` / `0x6f12` | 16-bit BE | `TNP_PAGE` / `ADDR` / `DATA` | Samsung paged indirect SRAM/register access for init/mode tables |

   - **Live Measured Proof (`7.3.8-g61a78019bff6`, Cubot KingKong 11 `KINGKONG_11`, `2026-12-15`):**
     - **Bind & I2C round-trip:** `s5khm2sp 2-0010: detected s5khm2sp sensor (chip id 0x1ad2)` (`rc=0`, `19,650 µs`). Direct `/dev/i2c-2 @ 0x10` round-trip: `0x0000 = 0x1ad2`, `0x0002 = 0xa000`, `0x0600` (`0x0000 → 0x0002 → 0x0000`), `0x0204` (`0x0040 → 0x0100 → 0x0040`).
     - **Media graph:** `entity 19: s5khm2sp 2-0010` (`/dev/v4l-subdev4`, `SGRBG10_1X10/4000x3000`, `crop.bounds:(0,0)/12000x9000`) → `mt6855-seninf:2` → `mt6855-seninf:4` → `mt6855-camsv:0` (`/dev/video0`).
     - **Mid-stream hardware proof (`4000×3000 BA10`, `irq=64 vs1=32 pass1=32 err=0 seq=32`):** `SENINF_TOP_MUX_CTRL_0=0x03020102` (`mux0 ← seninf3`), `SENINF_CAM_MUX2_CHK=0x0bb80fa0` (`3000 × 4000`, `err=0x00000000`, `opt=0x002b0003`), `SENINF_TOP_PHY_CTL(1)=0x2`, `SENINF3 CTRL=0x1 CSI2_CTRL=0x1 CSI2_EN=0x7 CSI2_OPT=0x001f0037`, `SENINF_MUX0_CTRL1=0x001f0208` (`4-pix`), `MIPI_RX_CSI1 ANA00=0x00170013 ANA14=0x00000357 ANA20=0x203f623f CPHY_EN=0x7`, `CAMSV_PAK=0x40`, `CAMSV_TG_SEN_MODE=0x2001`, `CAMSV_TG_FRMSIZE=0x0fa00bb9`, `IMGO_XSIZE=0x1f3f`, `YSIZE=0x0bb7`, `STRIDE=0x1f40`.
     - **Live 5-frame captures (`4000×3000 BA10`, `24,000,000 B/frame`, `120,000,000 B` per kept file, `exposure=2000`, `analogue_gain=256`, `err=0`):**
       - Optical (`/root/s5khm2sp-optical.raw`, SHA-256 `89f5de0f9fb26c56da118028fc1f97861f38038a6fd6b88ee0b6cfcb87fbb143`): all 5 frames **`100.00%`** non-zero pixels, `mean_u16 = 1026.34–1026.45` (`min = 880–896`, `max = 1808–1968`).
       - Hardware color bars (`test_pattern=2`, `/root/s5khm2sp-bars.raw`, SHA-256 `6efce0ae5f410028e9315ffd3156a8ebf272ee91207b58726e9f3525dc5c9df3`): all 5 frames bit-exact **`50.00%`** non-zero, `mean_u16 = 8184.00`, 8-bar GRBG pattern `row 0 = [16368, 16368, 8184, 8184, 8184, 8184, 0, 0]`, `row 1 = [16368, 8184, 16368, 8184, 8184, 0, 8184, 0]`.
6. **Front Selfie 32 MP `s5kgd1sp` Driver + Live Capture (`#51` — VERIFIED LIVE & CLOSED on `7.3.8-g61a78019bff6`, `2026-12-15`, commit `61a78019b`):**
   - **Driver Design (`drivers/media/i2c/s5kgd1sp.c`, `CONFIG_VIDEO_S5KGD1SP=y`):**
     - Mainline V4L2/CCI subdev driver (`samsung,s5kgd1sp`, 16-bit big-endian I2C register map on `i2c-4 @ 0x10`), `pm_runtime` (`1000 ms` autosuspend), GPIO-backed regulators `avdd` (`GPIO5`), `dvdd` (`GPIO113`), shared `dovdd` (`GPIO182`), active-low `reset-gpios` (`GPIO29`), and `CMMCLK0` (`GPIO97`, `CLK_TOP_CAMTG_SEL` 24 MHz).
     - Advertises `MEDIA_BUS_FMT_SGRBG10_1X10` (`BA10`), `3280×2464` (2×2 Tetracell-binned @ 30 fps over 4-lane MIPI CSI-2 D-PHY @ `432 MHz` / `864 Mbps/lane`, `pixel_rate = 345,600,000 Hz`, `LLP=14528`, `FLL=2624`), with 11 V4L2 controls (same SMIA/CCS register set as `s5khm2sp`).
   - **Live Measured Proof (`7.3.8-g61a78019bff6`, Cubot KingKong 11 `KINGKONG_11`, `2026-12-15`):**
     - **Bind & I2C round-trip:** `s5kgd1sp 4-0010: detected s5kgd1sp sensor (chip id 0x0841)` (`rc=0`, `17,780 µs`). Direct `/dev/i2c-4 @ 0x10` round-trip: `0x0000 = 0x0841`, `0x0002 = 0xb000`, `0x0600` (`0x0000 → 0x0002 → 0x0000`), `0x0204` (`0x0040 → 0x0100 → 0x0040`).
     - **Media graph:** `entity 15: s5kgd1sp 4-0010` (`/dev/v4l-subdev3`, `SGRBG10_1X10/3280x2464`, `crop.bounds:(0,0)/6560x4928`) → `mt6855-seninf:3` → `mt6855-seninf:4` → `mt6855-camsv:0` (`/dev/video0`).
     - **Mid-stream hardware proof (`3280×2464 BA10`, `irq=65 vs1=33 pass1=32 err=0 seq=32`):** `SENINF_TOP_PHY_CTL(0)=0x1`, `SENINF1 CTRL=0x1 CSI2_CTRL=0x1 CSI2_EN=0xf CSI2_OPT=0x001f0036`, `SENINF_MUX0_CTRL1=0x001f0008` (`1-pix`), `MIPI_RX_CSI0 ANA00=0x00674713 ANA14=0x00000077 ANA20=0x203f413f DPHY_EN=0x00000f01 SEL=0x80403102`, `CAMSV_PAK=0x0`, `CAMSV_TG_SEN_MODE=0x1`, `CAMSV_TG_FRMSIZE=0x0cd009a1`, `IMGO_XSIZE=0x199f`, `YSIZE=0x099f`, `STRIDE=0x19a0`.
     - **Live 5-frame captures (`3280×2464 BA10`, `16,163,840 B/frame`, `80,819,200 B` per kept file, `exposure=2000`, `analogue_gain=256`, `err=0`):**
       - Optical (`/root/s5kgd1sp-optical.raw`, SHA-256 `384de1a13417a7df6e0562b8422e76dd808ec4172873d8e108409866ab302cb7`): all 5 frames **`100.00%`** non-zero pixels, `mean_u16 = 1090.85–1094.51` (`min = 624–768`, `max = 3408–3792`).
       - Hardware color bars (`test_pattern=2`, `/root/s5kgd1sp-bars.raw`, SHA-256 `8fe1b45a129edeee43cf690580d8448312288d236b0fb48b4f081885b16dc8d3`): all 5 frames bit-exact **`50.00%`** non-zero, `mean_u16 = 8184.00`, 8-bar GRBG pattern `row 0 = [16368, 16368, 8184, 8184, 8184, 8184, 0, 0]`, `row 1 = [16368, 8184, 16368, 8184, 8184, 0, 8184, 0]`.
   - **4-Sensor `media-ctl` Switching, Non-Regression & Idle Verification (`7.3.8-g61a78019bff6`):**
     - Sequential captures on the same boot verified all four sensors (`s5khm2sp` `4000×3000 BA10`, `s5kgd1sp` `3280×2464 BA10`, `imx355` `3280×2464 RG10` `100.00%` nz `mean=1024.39`, `imx350` `2592×1936 Y10 ` `100.00%` nz `mean=1029.15`) with `err=0`, `0` IOMMU faults, `0` SErrors, `0` `[STP] <ASSERT>`, `0` `flip_done` timeouts. At idle: `mt6855-cam_main` & `mt6855-csi_rx` both `off-0`, all 13 camera GPIOs (`5, 9, 26, 29, 30, 31, 32, 113, 117, 119, 120, 121, 182`) rest `out lo`.

---

## Userspace Raw-to-PNG Converter & V4L2 AE/Gain Verification (`2026-12-15`, `7.3.8-gfee959d3d8f1`, `#59` Closed)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gfee959d3d8f1` (userspace-only package; no kernel change and no flash performed).

### Offline Converter (`tools/mt6855-softisp/mt6855-raw2png`)

- **Tooling:** Standalone C99 converter ([`tools/mt6855-softisp/mt6855-raw2png.c`](../../tools/mt6855-softisp/mt6855-raw2png.c), [`README.md`](../../tools/mt6855-softisp/README.md)) built directly on the device with `gcc -O2 -Wall -Wextra -Werror -std=c99 -lz -lm` (0 warnings; zero external Python/imaging dependencies beyond `libc`, `libm`, and `zlib`).
- **Algorithm (honest scope):** Unpacks 10-bit raw frames (`BA10`, `RG10`, `GB10`, `BG10`, `Y10 `, plus packed `pRAA`/`pGAA`/`pgAA`/`pBAA`/`Y10P`), auto-detects MT6855 CAMSV's `<< 4` left-aligned unpacked 10-bit placement (`bits [13:4]`, max `0x3ff0`), subtracts a uniform 10-bit black pedestal (default `64`), applies 3×3 **bilinear demosaic** (or mono pass-through for `Y10`), static or mean-based gray-world WB gain, optional 99.5th-percentile linear stretch, IEC 61966-2-1 sRGB tone curve (or `--tone gamma|linear`), optional integer box-filter downscaling (`--scale K`), and Sub-filtered lossless 8-bit PNG encoding. **Not** a full camera ISP or real-time `libcamera` SoftISP pipeline (no LSC, CCM, denoising, defect pixel correction, or closed-loop 3A).
- **Bayer phase verification:** Converting `/root/s5khm2sp-bars.raw` (`4000×3000 BA10`, `--black-level 0 --tone linear`) reproduced the exact 8-bar SMPTE sequence (White, Yellow, Cyan, Green, Magenta, Red, Blue, Black; `rgb8 R/G/B mean = 127.53 / 127.50 / 127.47`, `spread = 255/255/255`).
- **Packed CAMSV note:** Probing `Y10P` on `imx350` showed `mt6855-camsv` currently hits `CAMSV_INT_TG_DROP` (`pass1=0 err=2`) in hardware `PAK` mode; all four sensor pipelines capture reliably in unpacked 16-bit modes (`BA10`, `RG10`, `Y10 `).

### Live On-Device 4-Sensor Converted Bench Images (`7.3.8-gfee959d3d8f1`)

All statistics below are computed at **full sensor resolution** before optional integer downscaling for repository-sized preview PNGs (`<= 500 KB` each, bench scenes only):

| Sensor / Role | Mode & Format | Capture Controls (on subdev) | Raw 10-bit Stats (`shift=4`, `nz`) | Output 8-bit Channel Stats (Full-Res: `mean` / `p50` / `p95` / `p99` / `spread` / `nz`) | Preview PNG (Scale, Dims, Size, SHA-256) |
|---|---|---|---|---|---|
| **`s5khm2sp`** (`2-0010`, rear main) | `4000×3000` `BA10` (`frame=2`) | `vblank=25000`, `exp=26000`, `ag=512`, `dg=256` (ambient) | `nz=100.00%`, `min=48`, `max=409`, `spread=361`, `mean=66.13` (`R=66.21 Gr=66.58 Gb=66.58 B=65.16`) | `wb=1.170,1.000,2.225`, `gain=64.0`:<br>`R`: `95.73` / `88` / `207` / `229` / `255` / `83.08%`<br>`G`: `94.70` / `89` / `204` / `222` / `255` / `83.60%`<br>`B`: `98.30` / `107` / `202` / `224` / `255` / `77.78%` | [`cam-s5khm2sp-rear-main-2026-12-15.png`](images/cam-s5khm2sp-rear-main-2026-12-15.png) (`scale=8`, `500×375` RGB8, `426 KB`, `47c8a0920ecc…`) |
| **`s5kgd1sp`** (`4-0010`, front selfie) | `3280×2464` `BA10` (`frame=2`) | `vblank=4000`, `exp=5000`, `ag=96`, `dg=256` (ambient) | `nz=100.00%`, `min=56`, `max=190`, `spread=134`, `mean=67.92` (`R=67.44 Gr=69.13 Gb=69.15 B=65.97`) | `wb=1.495,1.000,2.609`, `gain=12.147`:<br>`R`: `40.20` / `25` / `181` / `243` / `255` / `67.28%`<br>`G`: `37.92` / `19` / `182` / `250` / `255` / `70.55%`<br>`B`: `40.30` / `22` / `184` / `255` / `255` / `57.74%` | [`cam-s5kgd1sp-front-selfie-2026-12-15.png`](images/cam-s5kgd1sp-front-selfie-2026-12-15.png) (`scale=6`, `546×410` RGB8, `443 KB`, `aa3f4e6c7bc4…`) |
| **`imx355`** (`7-001a`, rear ultrawide) | `3280×2464` `RG10` (`frame=2`) | `vblank=30000`, `exp=30000`, `ag=480`, `dg=256` (ambient) | `nz=100.00%`, `min=41`, `max=515`, `spread=474`, `mean=65.59` (`R=65.40 Gr=66.11 Gb=66.06 B=64.81`) | `wb=1.486,1.000,2.581`, `gain=64.0`:<br>`R`: `89.32` / `89` / `178` / `203` / `255` / `80.46%`<br>`G`: `88.16` / `89` / `179` / `204` / `255` / `83.53%`<br>`B`: `90.79` / `101` / `190` / `216` / `255` / `74.43%` | [`cam-imx355-rear-ultrawide-2026-12-15.png`](images/cam-imx355-rear-ultrawide-2026-12-15.png) (`scale=7`, `468×352` RGB8, `382 KB`, `5d078bccfc8a…`) |
| **`imx350`** (`8-0010`, rear night-vision) | `2592×1936` `Y10 ` (`frame=2`) | `vblank=4000`, `exp=5000`, `ag=480`, `dg=256` + brief `ir:torch` ON | `nz=100.00%`, `min=64`, `max=511`, `spread=447`, `mean=95.20` (`p01=66 p50=74 p99=206`) | `gain=6.240`:<br>`Y`: `100.18` / `72` / `231` / `246` / `255` / `100.00%` | [`cam-imx350-rear-nightvision-2026-12-15.png`](images/cam-imx350-rear-nightvision-2026-12-15.png) (`scale=4`, `648×484` RGB8, `187 KB`, `82f57fe56033…`) |

### V4L2 Exposure & Gain Verification on Rear Main (`s5khm2sp 2-0010`)

- **Control topology:** `v4l2-ctl -d /dev/video0 -l` returns **0 controls** (standard V4L2 Media Controller split: `mt6855-camsv` is the raw DMA video node without a `ctrl_handler`). All 11 sensor controls live on `/dev/v4l-subdev4` (`s5khm2sp 2-0010`), including `exposure` (`4..4794` at default `vertical_blanking=1810`, expanding dynamically to `4..27984` at `vertical_blanking=25000`), `analogue_gain` (`32..1280`, `val/32×`), and `digital_gain` (`256..4095`, 8.8 fixed-point `val/256×`). Note: set `vertical_blanking` in a separate `v4l2-ctl` call before setting `exposure` above the default range so V4L2 updates the `exposure` control max first.
- **Measured ambient sweep (`4000×3000 BA10`, `vblank=25000`, `frame=2`, `black_level=64`, unstretched `--gain 1.0 --tone srgb`, 100.00% non-zero pixels across every step):**

| Sweep Axis | `exposure` (lines) | `analogue_gain` | `digital_gain` | Raw 10-bit `mean` (above-64 pedestal) | Raw `u16_mean` | Raw 10-bit `max` / `p99` | Unstretched `rgb8_G mean` |
|---|---|---|---|---|---|---|---|
| **Exposure** | `500` | `512` (16×) | `256` (1.0×) | `64.15` (`+0.15`) | `1026.38` | `94` / `67` | `1.54` |
| **Exposure** | `4000` | `512` (16×) | `256` (1.0×) | `64.35` (`+0.35`) | `1029.55` | `230` / `67` | `2.19` |
| **Exposure** | `16000` | `512` (16×) | `256` (1.0×) | `65.34` (`+1.34`) | `1045.43` | `355` / `71` | `5.63` |
| **Exposure** | `26000` | `512` (16×) | `256` (1.0×) | `66.09` (`+2.09`) | `1057.47` | `427` / `75` | `8.03` |
| **Analog gain** | `16000` | `32` (1×) | `256` (1.0×) | `64.13` (`+0.13`) | `1026.01` | `87` / `65` | `0.93` |
| **Analog gain** | `16000` | `256` (8×) | `256` (1.0×) | `64.70` (`+0.70`) | `1035.15` | `216` / `68` | `3.10` |
| **Analog gain** | `16000` | `512` (16×) | `256` (1.0×) | `65.33` (`+1.33`) | `1045.35` | `367` / `71` | `5.63` |
| **Analog gain** | `16000` | `1024` (32×) | `256` (1.0×) | `66.61` (`+2.61`) | `1065.73` | `660` / `78` | `9.70` |
| **Digital gain** | `16000` | `512` (16×) | `256` (1.0×) | `65.35` (`+1.35`) | `1045.61` | `362` / `71` | `5.67` |
| **Digital gain** | `16000` | `512` (16×) | `512` (2.0×) | `66.60` (`+2.60`) | `1065.64` | `674` / `79` | `9.87` |
| **Digital gain** | `16000` | `512` (16×) | `1024` (4.0×) | `69.31` (`+5.31`) | `1109.02` | `1023` / `94` | `16.55` |

All three controls (`exposure`, `analogue_gain`, `digital_gain`) produce consistent, monotonic, near-linear increases in measured optical brightness above the 64-DN pedestal.

---

## Real-Time `libcamera` SoftISP / 3A & PipeWire Viewfinder (`2026-12-15`, `7.3.8-g279f568273c6`, `#67` CLOSED)

> **Scope note:** Stages 1–3 are all verified live on Cubot KingKong 11 (`KINGKONG_11`), kernel `7.3.8-g279f568273c6` (Stage 1 commit `279f56827`; Stage 2–3 userspace/rootfs-only, zero kernel changes or flashes). Hardware ISP6s remains out of scope.

### 1. Live Media Controller & V4L2 Surface Audit (`/dev/media0`, `/dev/video0`, `/dev/v4l-subdev0..4`)

Audited live on Cubot KingKong 11 (`KINGKONG_11`) against in-tree `mt6855-seninf.c`, `mt6855-camsv.c`, the four sensor drivers, `omnipha_mt6855_defconfig`, and Debian `forky` **`libcamera v0.7.2-1`** (`SimplePipelineHandler` + `SoftwareIsp` `DebayerCpu`/`DebayerEGL` + `ipa_soft_simple.so`):

- **Live `/dev/media0` topology (`media-ctl -p -d /dev/media0`):**
  - `driver: mt6855-seninf`, `model: MT6855 SENINF`, `bus info: platform:1a004000.seninf`
  - `entity 1`: `mt6855-seninf` (`/dev/v4l-subdev0`, `MEDIA_ENT_F_VID_IF_BRIDGE`, 4 mutually exclusive sink pads `0..3`, 1 immutable source pad `4 -> mt6855-camsv:0`; **zero pad formats exposed** because `mt6855_seninf_subdev_ops` has `.video` only and no `.pad` ops or `v4l2_subdev_init_finalize()`).
  - `entity 7`: `imx350 8-0010` (`/dev/v4l-subdev1`, `MEDIA_ENT_F_CAM_SENSOR`, `Y10_1X10/2592x1936`, `crop.bounds:(0,0)/5184x3880`, `crop:(0,0)/5184x3872`) → `mt6855-seninf:0 [ENABLED]`.
  - `entity 11`: `imx355 7-001a` (`/dev/v4l-subdev2`, `MEDIA_ENT_F_CAM_SENSOR`, `SRGGB10_1X10/3280x2464`, `crop.bounds/crop:(0,0)/3280x2464`) → `mt6855-seninf:1 []`.
  - `entity 15`: `s5kgd1sp 4-0010` (`/dev/v4l-subdev3`, `MEDIA_ENT_F_CAM_SENSOR`, `SGRBG10_1X10/3280x2464`, `crop.bounds/crop:(0,0)/6560x4928`) → `mt6855-seninf:3 []`.
  - `entity 19`: `s5khm2sp 2-0010` (`/dev/v4l-subdev4`, `MEDIA_ENT_F_CAM_SENSOR`, `SGRBG10_1X10/4000x3000`, `crop.bounds/crop:(0,0)/12000x9000`) → `mt6855-seninf:2 []`.
  - `entity 33`: `mt6855-camsv` (`/dev/video0`, `V4L2 I/O`, `V4L2_CAP_VIDEO_CAPTURE | V4L2_CAP_STREAMING | V4L2_CAP_EXT_PIX_FORMAT`, `VIDIOC_ENUM_FMT`: `RG10`, `pRAA`, `BA10`, `GB10`, `BG10`, `Y10 `, `Y10P`).

- **Per-component compliance matrix vs `libcamera v0.7.2` `simple` + `SoftwareIsp` + `ipa_soft_simple`:**

| Layer / Requirement | Current State (Measured) | Exact Gap & Required Action |
|---|---|---|
| **Sensor entity & pad API** (`s5khm2sp`, `s5kgd1sp`, `imx350`, `imx355`) | ✅ All 4 set `MEDIA_ENT_F_CAM_SENSOR` and implement `enum_mbus_code`, `enum_frame_size`, `get_fmt`, `set_fmt`, `get_selection` (`NATIVE_SIZE`, `CROP_DEFAULT`, `CROP_BOUNDS`, `CROP`). | Ready for `libcamera::CameraSensorLegacy`. |
| **Sensor V4L2 controls** | ✅ All 4 expose `V4L2_CID_PIXEL_RATE`, `LINK_FREQ`, `HBLANK`, `VBLANK`, `EXPOSURE`, `ANALOGUE_GAIN`, `DIGITAL_GAIN`, `HFLIP`, `VFLIP`, `TEST_PATTERN`, and `V4L2_CID_CAMERA_ORIENTATION` (`Front` on `s5kgd1sp`, `Back` on `s5khm2sp`/`imx350`/`imx355`). | ❌ **`rotation` DT property missing** on all 4 sensor nodes in `mt6855-cubot-kingkong-11.dts` & `mt6855-cubot-kingkong-11-overlay.dtso`, so `v4l2_ctrl_new_fwnode_properties()` omits `V4L2_CID_CAMERA_SENSOR_ROTATION` (add verified mounting rotation in Stage 1). |
| **Media device driver match (`SimplePipelineHandler::supportedDevices[]`)** | ❌ `mt6855-seninf` registers `mdev.driver = "mt6855-seninf"`. Live inspection of Debian `libcamera.so.0.7.2` proves upstream `supportedDevices[]` ALREADY contains **`"mtk-seninf"`** (plus `/etc/libcamera/configuration.yaml` `pipelines.simple.supported_devices` override for `software_isp: true`). | Set `seninf->mdev.driver` to `"mtk-seninf"` in `mt6855-seninf.c` (1-line change) + ship `/etc/libcamera/configuration.yaml` enabling `software_isp: true` for `mtk-seninf`. **Zero custom `libcamera` rebuild required.** |
| **`mt6855-seninf` bridge pad ops (`/dev/v4l-subdev0`)** | ❌ `mt6855_seninf_subdev_ops` defines `.video` only; **zero `.pad` ops** (`init_state`, `get_fmt`, `set_fmt`, `enum_mbus_code`, `enum_frame_size`) and no `v4l2_subdev_init_finalize()`. | `SimplePipelineHandler::setupFormats()` calls `VIDIOC_SUBDEV_S_FMT` on every bridge entity and fails with `-ENOTTY`. Add pass-through `.pad` ops + `v4l2_subdev_init_finalize()` propagating active sink format to source pad 4. |
| **`mt6855-camsv` DMA-BUF export & format enumeration (`/dev/video0`)** | ❌ `mt6855_camsv_ioctl_ops` **omits `.vidioc_expbuf = vb2_ioctl_expbuf`** and `.vidioc_enum_framesizes`; `VIDIOC_ENUM_FMT` ignores `f->mbus_code`. | **Hard blocker:** `libcamera` `V4L2VideoDevice::exportDmabufFd()` requires `VIDIOC_EXPBUF` to pass raw frames to `SoftwareIsp`. Add `.vidioc_expbuf = vb2_ioctl_expbuf` and `.vidioc_enum_framesizes` (stepwise `64..8192 × 64..6144`, step `4×2`). |
| **`mt6855-camsv` 10-bit pixel placement & packed MIPI RAW10** | ❌ Unpacked `BA10`/`RG10`/`Y10 ` writes 10-bit pixels **left-aligned `<< 4` (`bits [13:4]`, max `0x3ff0`)**, whereas `libcamera` `DebayerCpu::debayer10_*` / `DebayerEGL` expect standard V4L2 right-aligned `bits [9:0]` (`0..1023`). Hardware packed `CAMSV_PAK_MODE_RAW10` (`pRAA`/`Y10P`) hits `CAMSV_INT_TG_DROP` (`pass1=0 err=2`) and `mt6855_camsv_formats[]` lacks `SGRBG10P` (`pgAA`), `SGBRG10P`, `SBGGR10P`. | **Hard image-quality blocker:** Fix either CAMSV unpacked right-alignment (`bits [9:0]`) or CAMSV `PAK` MIPI RAW10 packed DMA (plus add `SGRBG10P`/`SGBRG10P`/`SBGGR10P`) so `DebayerCpu` (`debayer10_*` / `debayer10P_*`) and `SwStatsCpu` receive spec-compliant 10-bit values without 16× clipping. |
| **Single-`/dev/video0` multi-sensor topology** | ✅ 4 sensors → 1 `mt6855-seninf` (mutually exclusive sink links) → 1 `/dev/video0`. | **Compatible with `SimplePipelineHandler`:** `libcamera` creates one `Camera` per sensor sharing `/dev/video0`, disables conflicting links via `setupLinks()`, and serializes capture (1 active camera at a time). No per-sensor `/dev/videoN` split is required for Stages 1–3. |
| **Monochrome `imx350` (`Y10`) & `CameraSensorHelper` gain models** | ⚠️ `libcamera v0.7.2` `DebayerCpu`/`DebayerEGL` only debayer Bayer formats (not mono `Y10`), and none of the 4 sensors are in `CameraSensorProperties`/`CameraSensorHelper` (uses `uncalibrated.yaml` + generic linear gain). | Expose `imx350` as raw monochrome (`Y10`/`Y10P`) without debayering; add tuning/black-level YAML per Bayer sensor in Stage 2 (note `imx355`/`imx350` use inverse SMIA gain `1024 / (1024 - val)` while `s5khm2sp`/`s5kgd1sp` use linear `val / 32`). |
| **Kernel defconfig & DMA-BUF heap (`omnipha_mt6855_defconfig`)** | ✅ Enabled: `CONFIG_MEDIA_SUPPORT=y`, `CONFIG_MEDIA_CAMERA_SUPPORT=y`, `CONFIG_MEDIA_CONTROLLER=y`, `CONFIG_VIDEO_DEV=y`, `CONFIG_VIDEO_V4L2_SUBDEV_API=y`, `CONFIG_V4L2_{FWNODE,ASYNC,CCI,CCI_I2C}=y`, `CONFIG_VIDEO_MEDIATEK_MT6855_{SENINF,CAMSV}=m`, `CONFIG_VIDEOBUF2_DMA_CONTIG=m`, all 4 sensor configs `=y`, `CONFIG_DMABUF_HEAPS{,_SYSTEM,_CMA}=y`.<br>⚠️ Unset: `CONFIG_UDMABUF`, `CONFIG_V4L2_FLASH_LED_CLASS`. | `DmaBufAllocator` already opens `/dev/dma_heap/system` (`root:render 0660`) cleanly as uid `1000` (`user`, member of `video` & `render`) and `/dev/dma_heap/reserved` as `root`. Enabling `CONFIG_UDMABUF=y` in Stage 1 adds the standard unprivileged `/dev/udmabuf` fallback; `CONFIG_V4L2_FLASH_LED_CLASS=y` is optional for future `sgm3140` flash integration. |

### 2. Rootfs `libcamera` Prep & Live `cam --list` Check (`2026-12-15`)

Installed directly from Debian `forky` arm64 repositories on the device (no source build needed):

| Package | Installed Version | Role |
|---|---|---|
| `libcamera0.7` | `0.7.2-1` | Core library (`SimplePipelineHandler` w/ `mtk-seninf`, `DebayerCpu` & `DebayerEGL`) |
| `libcamera-ipa` | `0.7.2-1` | Signed `ipa_soft_simple.so` + `/usr/share/libcamera/ipa/simple/uncalibrated.yaml` (`BlackLevel`, `Awb`, `Adjust`, `Agc`) |
| `libcamera-tools` | `0.7.2-1` | `cam`, `qcam`, `lc-compliance` |
| `libcamera-v4l2` | `0.7.2-1` | V4L2 compatibility preload layer |
| `gstreamer1.0-libcamera` | `0.7.2-1` | `libcamerasrc` GStreamer element |
| `libspa-0.2-libcamera` | `1.6.12-1` | PipeWire SPA camera plugin (`/usr/lib/aarch64-linux-gnu/spa-0.2/libcamera/libspa-libcamera.so`), pairing with `pipewire 1.6.12-1` & `wireplumber 0.5.19-1` |

- **Live `LIBCAMERA_LOG_LEVELS='*:DEBUG' cam --list` result (both `root` and uid `1000` `user`):**
  - `libcamera v0.7.2` loads signed `ipa_soft_simple.so`, discovers `/dev/media0` (`mt6855-seninf`), registers pipeline handler `simple`, and initializes `DmaBufAllocator` (`/dev/dma_heap/reserved` as `root`, `/dev/dma_heap/system` as `user`).
  - `Available cameras:` is **empty** as expected — confirming `"mt6855-seninf"` does not match `SimplePipelineHandler`'s `"mtk-seninf"` entry and `configuration.yaml` `supported_devices` only toggles `software_isp` on already-matched drivers.
  - Device node permissions verified ready for `user`: `/dev/media0`, `/dev/video0`, `/dev/v4l-subdev0..4` are `root:video 0660+`; `/dev/dma_heap/system` is `root:render 0660`; `user` belongs to both `video` and `render`.

### 3. Stage 1 Kernel / V4L2 Media Prep — Verified Live (`2026-12-15`, `7.3.8-g279f568273c6`, Commit `279f56827`, `#67` OPEN for Stages 2–3)

Implemented in commit `279f56827` (0 warnings under `LLVM=1 W=1` on all touched `.o` and `.dtbo`) and verified live on Cubot KingKong 11 (`KINGKONG_11`), kernel `7.3.8-g279f568273c6`:

- **`mt6855-seninf.c` (`mdev.driver_name = "mtk-seninf"` + pass-through pad ops):**
  - Renamed media device driver string from `"mt6855-seninf"` to `"mtk-seninf"` so upstream Debian `libcamera v0.7.2` `SimplePipelineHandler::supportedDevices[]` matches automatically.
  - Added `v4l2_subdev_pad_ops` (`enum_mbus_code`, `enum_frame_size`, `get_fmt`, `set_fmt`), `v4l2_subdev_internal_ops` (`init_state`), and `v4l2_subdev_init_finalize()` / `v4l2_subdev_cleanup()`, propagating sink-pad format changes (`0..3`) cleanly onto the source pad (`4`) for `SimplePipelineHandler::setupFormats()`.
- **`mt6855-camsv.c` & `mt6855-seninf-regs.h` (`VIDIOC_EXPBUF`, `enum_framesizes`, `V4L2_CAP_IO_MC`, right-aligned 10-bit):**
  - Added `.vidioc_expbuf = vb2_ioctl_expbuf` (live `VIDIOC_EXPBUF` on `/dev/video0`: `rc=0`, `dmabuf_fd=4`, `fstat_size=24,002,560 B`), `.vidioc_enum_framesizes` (stepwise `64..8192 × 64..6144`, step `4×2`), and `V4L2_CAP_IO_MC` with `f->mbus_code` filtering in `VIDIOC_ENUM_FMT` so `SimplePipelineHandler` maps each sensor's bus code directly to its exact matching V4L2 fourcc (`Y10 `, `RG10`, `BA10`).
  - Added threaded-IRQ 64-bit SWAR right-alignment (`rshift10=true` default) shifting CAMSV unpacked 10-bit pixels from `bits [13:4]` (`0..16368`) to spec-compliant V4L2 `bits [9:0]` (`0..1023`). Live `s5khm2sp` SMPTE color-bar capture (`4000×3000 BA10`, 3 frames, `irq=46 vs1=23 pass1=23 err=0 seq=6`) confirmed `frame2_row0_min=0`, `max=1023`, `bars=[1023, 1023, 1023, 1023, 0, 0, 0, 0]`, `upper6bits_nonzero=0`.
  - Updated `CAMSV_PAK_MODE_RAW10 = 0x09` (replacing invalid `0x01`) + `CAMSV_PAK_CONT (0x02d0) = 0x0e << 16` from stock `libimageio_plat_drv.so` (`CAMSV_TOP_CTRL::_config`) and added packed entries (`SGRBG10P`/`SGBRG10P`/`SBGGR10P`) behind `expose_packed=false` default. Live silicon probe with `expose_packed=1` on `s5khm2sp` `pgAA` confirmed CAMSV hardware `PAK` mode still asserts `CAMSV_INT_TG_DROP` (`last_sta=0x41`, `pass1=0 err=2`), and stock `NormalSvIOPipe` only uses `0x09` for MTK-packed `eImgFmt_BAYER10` (not MIPI RAW10); keeping `expose_packed=false` + `rshift10=true` as default gives `libcamera` reliable, zero-error right-aligned 10-bit capture.
- **Verified sensor mounting `rotation` DT properties (`mt6855-cubot-kingkong-11.dts` & `mt6855-cubot-kingkong-11-overlay.dtso`):**
  - Derived from read-only stock `vendor_a` `/lib64/mt6855/libcameracustom.so` `CUSTOM_CFG` table (`orientation` CW: `s5khm2sp=90`, `s5kgd1sp=270`, `imx350=90`, `imx355=90` → Linux DT CCW `(360 - CW) % 360`: rear `270`, front `90`) and cross-checked against all 4 captured bench PNGs (`cam-*-2026-12-15.png`).
  - Live `v4l2-ctl --list-ctrls` & `cam -c 1..4 -p` verification:
    - `/dev/v4l-subdev1` (`imx350 8-0010`): `camera_orientation=1 (Back)`, `camera_sensor_rotation=270` (`Location=1`, `Rotation=270`, `PixelArraySize=5184x3880`)
    - `/dev/v4l-subdev2` (`imx355 7-001a`): `camera_orientation=1 (Back)`, `camera_sensor_rotation=270` (`Location=1`, `Rotation=270`, `PixelArraySize=3280x2464`)
    - `/dev/v4l-subdev3` (`s5kgd1sp 4-0010`): `camera_orientation=0 (Front)`, `camera_sensor_rotation=90` (`Location=0`, `Rotation=90`, `PixelArraySize=6560x4928`)
    - `/dev/v4l-subdev4` (`s5khm2sp 2-0010`): `camera_orientation=1 (Back)`, `camera_sensor_rotation=270` (`Location=1`, `Rotation=270`, `PixelArraySize=12000x9000`)
- **`CONFIG_UDMABUF=y` (`omnipha_mt6855_defconfig`):** Present in `/proc/config.gz`; `/dev/udmabuf` (`crw-rw----+ root kvm`) live alongside `/dev/dma_heap/system` (`root:render 0660`).
- **Live `cam --list` & `SimplePipeline:DEBUG` output (both `root` and uid `1000` `user`):**
  - `SimplePipelineHandler` matches `mtk-seninf` and registers all 4 cameras cleanly:
    1. `Internal back camera (/base/i2c@11db3000/imx350@10)`
    2. `Internal back camera (/base/i2c@11db2000/imx355@1a)`
    3. `Internal front camera (/base/i2c@11ed3000/s5kgd1sp@10)`
    4. `Internal back camera (/base/i2c@11ed2000/s5khm2sp@10)`
  - Camera idle state verified after tests: `mt6855-cam_main`/`cam_suba`/`cam_subb`/`csi_rx` all `off-0`; all 16 camera/flash/IR GPIOs (`4, 5, 9, 20, 21, 26, 29, 30, 31, 32, 113, 117, 119, 120, 121, 182`) rest `out lo`.

### 4. Stage 2 Live `libcamera` SoftISP / 3A Capture (`2026-12-15`, `7.3.8-g279f568273c6`, Reconciled in `kingkong-11-rootfs-sync`)

Measured live on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g279f568273c6`, running unprivileged as uid `1000` (`user`) with `/etc/libcamera/configuration.yaml` (`pipelines.simple.supported_devices: [{driver: mtk-seninf, software_isp: true}]`, default `software_isp.mode: cpu`, reconciled in [`kingkong-11-rootfs-sync`](kingkong-11-rootfs-sync)):

- **Tuning / BlackLevel note:** Hardcoding `blackLevel: 4096` in custom per-sensor IPA YAML files clipped dark-bench frames to zero (`ColourGains = 0.000239/0.000135`, RGB `mean = 0.00`); leaving sensors on upstream `/usr/share/libcamera/ipa/simple/uncalibrated.yaml` lets `ipa_soft_simple`'s automatic `BlackLevel` calibrate cleanly (`4096 → 3072`) with balanced AWB and smooth AE/AG convergence. Truncated 0-byte YAML files are guarded against in `kingkong-11-rootfs-sync`.
- **`cam --list` & `--info` (both `root` and `user`):** All 4 cameras enumerate cleanly with `0` YAML/IPA init errors:
  - `cam 1` (`imx350@10`): raw monochrome `2592×1936-R10/sYCC` (not debayered; `DebayerCpu`/`DebayerEGL` log `Unsupported input format R10`).
  - `cam 2` (`imx355@1a`): SoftISP RGB up to `3276×2464` (`ABGR8888`/`XBGR8888`/`BGR888`/`RGB888`/`ARGB8888`/`XRGB8888`).
  - `cam 3` (`s5kgd1sp@10`): SoftISP RGB up to `3276×2464` (same formats).
  - `cam 4` (`s5khm2sp@10`): SoftISP RGB up to `3996×3000` (same formats).
- **Per-sensor live capture proof (`0` kernel faults / `0` IOMMU errors across every capture):**

| Sensor / Role | Pipeline / Mode | Frames & FPS | 3A Progression (`SensorBlackLevels` / `ExposureTime` / `AnalogueGain` / `ColourGains`) | Final Frame Pixel Stats | Proof PNG (Repo Path, Dims, Size, SHA-256) |
|---|---|---|---|---|---|
| **`s5khm2sp`** (`cam 4`, rear main) | `DebayerCpu`, `1996×1500 XBGR8888` (`11,976,000 B`) | `40` frames (`11–40 fps`); 110-frame 3A soak (`11–30 fps`) | `BL 4096→3072`; 40f: `Exp 2100→3727 µs`, `CG [1.0,1.0]→[0.993,0.986]`; 110f soak: `Exp 7444→26177 µs`, `AG 64→71→83`, `CG [1.0,1.0]→[0.986,0.989]` | `R=37.08 (max 38)`, `G=37.18 (max 42)`, `B=37.11 (max 38)`, `nz=100.00%` | [`cam-softisp-s5khm2sp-2026-12-15.png`](images/cam-softisp-s5khm2sp-2026-12-15.png) (`499×375`, `75 KB`, `80b1446cb6e3…`) |
| **`s5khm2sp`** (`cam 4`, rear main, GPU) | **`DebayerEGL`** (`LIBCAMERA_SOFTISP_MODE=gpu` under `/usr/local/bin/pvr-wayland-run`, PowerVR BXM-8-256 GLES 3.2 `1.15@6133110`), `1996×1500 XBGR8888` (`12,288,000 B`, stride `8192`) | `20` frames (`15–40 fps`) + `10`-frame PNG run | `Exp 26177 µs`, `AG 87→108→114`, `CG [1.0,1.0]→[1.004,3.144]` | `R=29.55 (max 196)`, `G=29.86 (max 196)`, `B=28.95 (max 246)`, `nz=97.11%` (PNG sample: `R=31.89/204, G=32.08/204, B=31.88/255, nz=99.55%`) | [`cam-softisp-s5khm2sp-egl-2026-12-15.png`](images/cam-softisp-s5khm2sp-egl-2026-12-15.png) (`499×375`, `311 KB`, `3da4b8737b65…`) |
| **`s5khm2sp`** (`cam 4` + `white:flash`) | `DebayerCpu`, `1996×1500 XBGR8888`, brief `white:flash` torch ON (`1→0`) | `10` frames (`15–40 fps`) | `Exp 26177→13107 µs` (AE backed off for flash), `AG 347`, `CG [1.077,1.127]` | `R=40.88 (max 180)`, `G=41.03 (max 218)`, `B=40.92 (max 167)` | Verified live (ephemeral `/tmp`, `white:flash` restored `0`) |
| **`s5kgd1sp`** (`cam 3`, front selfie) | `DebayerCpu`, `1600×1200 XBGR8888` (`7,680,000 B`) | `30` frames (`6–30 fps`) | `BL 4096→3072`, `Exp 10761→16058 µs`, `AG 64`, `CG [1.0,1.0]→[1.024,0.944]→[0.990,0.997]` | `R=36.92 (33..42)`, `G=37.01 (33..46)`, `B=36.80 (28..42)`, `nz=100.00%` | [`cam-softisp-s5kgd1sp-2026-12-15.png`](images/cam-softisp-s5kgd1sp-2026-12-15.png) (`800×600`, `186 KB`, `6e4a14ce1f54…`) |
| **`imx355`** (`cam 2`, rear ultrawide) | `DebayerCpu`, `3276×2464 XBGR8888` (`32,288,256 B`) | `20` frames (`4.3–30 fps`) | `BL 4096→3072`, `Exp 8185→10914 µs`, `AG 0` (SMIA inverse gain `1.0×`, no `CameraSensorHelperImx355`), `CG [1.0,1.0]→[0.988,0.985]` | `R=36.55 (18..88)`, `G=36.75 (18..83)`, `B=36.73 (18..72)`, `nz=100.00%` | [`cam-softisp-imx355-2026-12-15.png`](images/cam-softisp-imx355-2026-12-15.png) (`546×410`, `100 KB`, `50ef5d8fb5eb…`) |
| **`imx350`** (`cam 1`, night vision) | Raw monochrome `2592×1936 R10` (`10,036,224 B`, **not debayered**) | `25` frames ambient + `10` frames `ir:torch` ON (`10–30 fps`) | Raw pass-through (`R10` mono) | Ambient: `10-bit mean=64.33 (63..72)`, `nz=100.00%`; `ir:torch` ON: **`mean=80.49 (64..951)`**, `nz=100.00%` (`ir:torch` restored `0`) | [`cam-softisp-imx350-2026-12-15.png`](images/cam-softisp-imx350-2026-12-15.png) (`648×484` Y8, `44 KB`, `28890a486448…`) |

- **GPU health after `DebayerEGL`:** `/proc/pvr/status` remained `Driver Status: OK`, `Firmware Status: OK`, `HWR Event Count: 0` (`CRR=0, SLR=0, WGP=0, TRP=0, FWF=0`).

### 5. Stage 3 PipeWire / WirePlumber / Portal & GStreamer End-to-End Proof (`2026-12-15`, `7.3.8-g279f568273c6`)

Installed cleanly from Debian `forky` (`--no-install-recommends`, zero `phosh`/`phoc`/`squeekboard` packages): `xdg-desktop-portal 1.22.1+ds-1`, `gstreamer1.0-tools 1.28.9-1`, `gstreamer1.0-pipewire 1.6.12-1` (alongside `pipewire 1.6.12-1`, `wireplumber 0.5.19-1`, `libspa-0.2-libcamera 1.6.12-1`, `gstreamer1.0-libcamera 0.7.2-1`).

- **PipeWire & WirePlumber (`wpctl status` & `pw-dump` as `user`):**
  - All 4 libcamera devices (`s5khm2sp`, `s5kgd1sp`, `imx355`, `imx350`) and all 4 `Video/Source` nodes (`libcamera_input._base_i2c_11ed2000_s5khm2sp_10`, `..._11ed3000_s5kgd1sp_10`, `..._11db2000_imx355_1a`, `..._11db3000_imx350_10`) registered cleanly with `0` IPA/YAML errors.
- **Camera Portal (`xdg-desktop-portal.service` active/running, PipeWire client #58):**
  - `org.freedesktop.portal.Camera`: `IsCameraPresent = true`, `version = 1`, `AccessCamera` returns portal request object cleanly.
- **Live GStreamer end-to-end streaming proofs (as `user`, `0` IOMMU/kernel faults):**
  1. **`libcamerasrc` (`s5khm2sp`):** `gst-launch-1.0 libcamerasrc camera-name=/base/i2c@11ed2000/s5khm2sp@10 ! video/x-raw,width=1996,height=1500 ! identity ! fakesink num-buffers=30` → negotiated `RGBA 1996×1500 sRGB`, **`30/30` frames** (`11,976,000 B/frame`) in `2.08 s`, clean EOS.
  2. **`pipewiresrc` rear main (`s5khm2sp`):** `gst-launch-1.0 pipewiresrc target-object=libcamera_input._base_i2c_11ed2000_s5khm2sp_10 ! video/x-raw,width=1600,height=1200 ! identity ! fakesink num-buffers=25` → negotiated `RGBA 1600×1200 sRGB` with automatic DT rotation tag `image-orientation=rotate-90`, **`25/25` frames** (`7,680,000 B/frame`) in `1.81 s`, clean EOS. *(Note: `libspa-0.2-libcamera` advertises discrete standard sizes like `1600×1200` / `1920×1080` rather than `1996×1500`.)*
  3. **`pipewiresrc` front selfie (`s5kgd1sp`, camera switch):** `gst-launch-1.0 pipewiresrc target-object=libcamera_input._base_i2c_11ed3000_s5kgd1sp_10 ! video/x-raw,width=1600,height=1200 ! identity ! fakesink num-buffers=15` → negotiated `RGBA 1600×1200 sRGB` with `image-orientation=rotate-270`, **`15/15` frames** in `2.54 s`, clean EOS.
- **Idle power-down & system health after all captures:** `mt6855-cam_main`/`cam_suba`/`cam_subb`/`csi_rx` all `off-0`, `white:flash = 0`, `ir:torch = 0`, `0` failed systemd units, `deck.service` `active/running` (`NRestarts=0`), `watchdog0` `active` (`60 s`).
- **Optional owner visual checks remaining:** Interactive live viewfinder preview on the physical `deck`/`keel` touchscreen (e.g. GTK4/WebRTC camera app via PipeWire) and real-world daylight/indoor colour/WB inspection (upstream `uncalibrated.yaml` has no per-sensor CCM or `CameraSensorHelper` gain table).

### 6. Reboots During Capture (Bounded Investigation Note)

Two earlier unattended capture sessions experienced sudden resets (`journalctl --list-boots`: boot `-2` cut off at `17:43:27` mid-capture after `imx355` + `white:flash` ON + `s5kgd1sp` in a single long command, leaving freshly written ext4 tuning files 0-byte; boot `-1` cut off silently at `18:04:55` after ~20 min idle with zero camera activity). Both boots left `/sys/fs/pstore` empty and `watchdog0/bootstatus=0` (userspace `kingkong-11-watchdog.service` keeps `mtk_wdt` armed at `timeout=60 s`, `interval=15 s`, `CPUSchedulingPolicy=rr`, `OOMScoreAdjust=-900`, overriding the initramfs `mtk_wdt.timeout=600` cmdline value). During heavy capture CPU load, `sh5001 spi2.0` occasionally logs transient `SPI transfer timed out` / `noqueue transfer failed` messages. Exact root cause of the two earlier sudden resets is **inconclusive**; with short, single-sensor bounded sessions (`<= 180 s`), zero reboots occurred across all Stage 2–3 captures (including `DebayerEGL` and an isolated short `white:flash` torch capture).
