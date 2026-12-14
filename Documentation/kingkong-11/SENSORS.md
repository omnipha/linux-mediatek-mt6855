# Cubot KingKong 11 · Motion & Environment Sensors Audit (`#31`)

> **Status:** Stock hardware audit (`#31` closed) and mainline DTS AP-remux wiring (`#32`) complete; post-soak live read-only probe on `7.3.8-gff47de154272` (2026-12-14) confirmed stock `vendor_boot_a` FDT keeps `GPIO139/140` on `SCP_I2C0` (mode 2) and `GPIO69..72` on `SCP_SPI2` (mode 1) with no AP sensor children, leaving AP `i2c-1` `0x30`/`0x46` at `-ETIMEDOUT` and `mmc5633` unbound (`#32` reopened, blocked on `#48`). LVTS thermal zones (`#19`) and NFC (`#29`) are excluded.

## Audited Stock Artifacts (Reused from `#30` in `/tmp`, Not Committed)

| Artifact | Size | Offset / Origin | SHA-256 |
|---|---|---|---|
| `vendor_boot_a_fdt0.dtb` | 233,283 B | Extracted from `vendor_boot_a.bin` @ `0x1596040` | `157cd93a8dabed6cec2b8b0a34686b6e89a4252aa719b79774595b9e12496b88` |
| `dtbo_a_entry0.dtb` | 32,064 B | Extracted from `dtbo_a.bin` @ `0x40` (`id=0`, `rev=0`) | `85f6605a76af67976a794be0bad28861568adc624692ce0c00ed0f8dcbeeaea8` |
| `scp_a.bin` | 6,291,456 B | Unit stock backup (`2026-12-12-readall`, RISC-V `tinysys-scp-RV55_A`) | `5002fc7a49c378f65206457a1739673863c9c40788722bdfa1bbf12a07f17830` |
| `nvcfg.bin` | 33,554,432 B | Unit stock backup (`2026-12-12-readall`, ext4 `/mnt/vendor/nvcfg`) | `d7813416b8aaf9fefa2e4470e52cefda63da3346dc03934c9de0ea2145a0f943` |
| `vendor_dlkm.img` | 36,962,416 B | Stock ROM `CUBOT_F041_KINGKONG_11_V1.0_20250724` | `7fa7649bbeb51bba1ebadc3e9933a8c8f527758eb5c22b02eac9ddcf53aba63f` |

---

## Architecture Finding: SCP-Hosted Discrete Sensors (AP-Remuxable!)

- **Zero motion or environment sensor nodes exist in the stock AP DTB or DTBO** (`vendor_boot_a_fdt0.dtb` + `dtbo_a_entry0.dtb` declare no accel, gyro, mag, ALS/PS, barometer, hall, or SAR child nodes on any AP I2C/SPI bus).
- Instead, all three physical discrete sensor ICs are managed by the **MT6855 SCP (System Companion Processor, `scp@1c700000`, RISC-V `tinysys-scp-RV55_A`)** via its embedded `sensor_dts` table (`scp_a.bin` DRAM section `tinysys-scp-RV55_A_dram` offset `0x0d000..0x0d100`), bridged to Android over IPI (`scp.ko` + `hf_manager.ko` + `sensorhub.ko`).
- **Critical pinmux discovery (`dtbo_a` fragment 30 `gpio_init_default` + `include/dt-bindings/pinctrl/mt6855-pinfunc.h`):** Every SCP sensor bus shares physical SoC pads with a standard AP peripheral. With SCP idle (not booted on mainline), re-muxing these pins lets Linux talk directly to all three discrete sensor ICs over standard AP `i2c1` and `spi2`:

| Physical Pads | Stock Pinmux (`dtbo_a` frag 30) | Stock SCP Bus | Mainline AP Alternative Pinmux | AP Controller (Base / GIC SPI / Clocks) | Attached Discrete Sensor(s) |
|---|---|---|---|---|---|
| `GPIO139` / `GPIO140` | `mode=2` (`SCP_SCL0` / `SCP_SDA0`, pull-up) | `SCP_I2C0` (`bus_id = 0`, `0x700b0000`) | `mode=1` (**`SCL1` / `SDA1`**) | **`i2c1` (`i2c@11ed1000`)**, SPI `401`, `imp_iic_wrap1` (`0x11ed5000`) clk `0` + `AP_DMA` | `MMC5603` (`0x30`), `STK3A5X` (`0x46`) |
| `GPIO69` / `GPIO70` / `GPIO71` / `GPIO72` | `mode=1` (`SCP_SPI2_{CK,CS,MO,MI}`) | `SCP_SPI2` (`bus_id = 2`, `0x7002c000`) | `mode=2` (**`SPI2_{CLK,CSB,MO,MI}`**) | **`spi2` (`spi@11012000`)**, SPI `461`, `CLK_PERAO_SPI2_BCLK` (`12`) | `SH5001` (6-axis IMU) |
| `GPIO155` / `GPIO156` | `mode=3` (`SCP_SCL4` / `SCP_SDA4`, pull-up) | `SCP_I2C4` (`0x700b4000`) | `mode=1` (`SCL9` / `SDA9`) | `i2c9` (`i2c@11ed4000`), SPI `409` | *(Unused in `sensor_dts`)* |

---

## Per-Sensor Hardware Inventory & Mainline Driver Verdict (`v7.3.8`)

Audited from `scp_a.bin` (`sensor_dts` @ `dram+0x0d000..0x0d100`, driver overlays `0xbc200..0xc2400`), `dtbo_a` fragment 30, `vendor_boot_a_fdt0.dtb`, and `ProjectConfig.mk`:

| Sensor Class | Fitted Part Number (Discrete vs SoC) | Bus & Address (`scp_a.bin` `sensor_dts`) | IRQ / EINT & Config | Power Rails (`vendor_boot_a`) | Mainline `v7.3.8` Driver Verdict |
|---|---|---|---|---|---|
| **Accelerometer + Gyroscope (6-axis IMU)** | **Senodia `SH5001`** (`sh5001_acc`, `sh5001_gyro`, `sh5001_any_motion`; WHO_AM_I reg `0x1F` = `0xA1`) — discrete IC | **`SCP_SPI2`** (`bus_id = 2`, `GPIO69..72`, AP-remuxable to **`spi2@11012000`**) | `direction = 0`; `sensor_dts` lists `eint_num = 4` (note: `GPIO4` is rear IR LED output in `dtbo_a` frag 16/30 — likely polled/unused EVB leftover; verify before enabling IRQ) | `mt6363_vio18` (1.8 V) / `mt6369_vio28` (2.8 V), both `regulator-always-on` | **No in-tree driver.** No `sh5001` or `senodia` driver in `drivers/iio/`. Requires a small new IIO SPI driver (standard register read/write; WHO_AM_I `0x1F == 0xA1`). |
| **Magnetometer (3-axis compass)** | **MEMSIC `MMC5603`** (`mmc5603`, `memsic`) — discrete IC | **`SCP_I2C0`** (`bus_id = 0`, `GPIO139/140`, AP-remuxable to **`i2c1@11ed1000`**) @ **7-bit `0x30`** | `direction = 3`; polling mode (no IRQ GPIO) | `mt6363_vio18` / `mt6369_vio28` (`regulator-always-on`) | **IIO in-tree driver EXISTS (`drivers/iio/magnetometer/mmc5633.c`, `CONFIG_MMC5633`, `compatible = "memsic,mmc5603"`, WHO_AM_I reg `0x39`).** Ready for direct AP `i2c1` bring-up post-soak. |
| **Ambient Light + Proximity (ALS / PS)** | **Sensortek `STK3A5X`** (`stk3a5x_als`, `stk3a5x_ps`, `sensortek`; WHO_AM_I reg `0x3E`) — discrete IC | **`SCP_I2C0`** (`bus_id = 0`, `GPIO139/140`, AP-remuxable to **`i2c1@11ed1000`**) @ **7-bit `0x46`** | `eint_num = 17` (**`GPIO17`**, `MTK_EINT_FUNCTION(0, 17)`, input pull-up in `dtbo_a` frag 30); `polling_mode_als = 1`, `polling_mode_ps = 1`, `debounce_time = 200`, `ps_threshold_high = 16000`, `ps_threshold_low = 12000` | `mt6363_vio18` / `mt6369_vio28` (`regulator-always-on`) | **No direct in-tree driver (`stk3a5x` not matched).** Shares Sensortek `REG_ID = 0x3E` lineage with in-tree `drivers/iio/light/stk3310.c` (`stk3013`/`stk3310`/`stk3311`/`stk3335` @ `0x48`); read reg `0x3E` over `i2c1` post-soak to evaluate extending `stk3310.c` vs adding a dedicated driver. |
| **Barometer** | **Not present** | — | — | — | Not fitted (`CUSTOM_KERNEL_BAROMETER = no`, no driver in `scp_a.bin` or `vendor_dlkm`). |
| **Hall sensor** | **Not present** | — | — | — | Not fitted (no DT node, no driver in `scp_a.bin` or `vendor_dlkm`). |
| **SAR sensor** | **Not present** | — | — | — | Not fitted (no DT node, no driver in `scp_a.bin` or `vendor_dlkm`). |
| **Virtual / Fusion Sensors** | Software algorithms in `scp_a.bin`: `step_recognition` (`ro.factory.pedometer=true`), `tilt_dector`, `wakeup`, `dev_ori`, `fusion` (`mtkAhrs`), `uncali_{accel,gyro,mag}`, `linear_acc`, `virtual_gyro` | Derived on SCP from `sh5001` + `mmc5603` + `stk3a5x` | — | — | Handled in Linux userspace (`iio-sensor-proxy`) once physical accel/gyro/mag/ALS IIO devices exist. |

> Note: Stock DTB also includes `snd_scp_ultra` (`mediatek,snd_scp_ultra`) for SCP audio ultrasonic proximity fallback alongside the physical `stk3a5x` optical proximity sensor. Fingerprint hardware (`goodix_tee` on `spi1`) and NFC (`slmnfc@28` on `i2c3`, `#29`) are tracked outside this audit.

---

## Calibration Storage & Stock Vendor Sensor Stack

- **Calibration storage (`nvcfg` partition, `/dev/block/sdc5`):**
  - Inspected `nvcfg.bin` directory tree (filenames only; no calibration values copied): stock Android stores persistent sensor calibration JSON files under **`/mnt/vendor/nvcfg/sensor/`**:
    - `/sensor/acc_cali.json` (59 B)
    - `/sensor/mag_bias.json` (65 B)
    - `/sensor/mag_cali.json` (96 B)
  - No `cam_cal`-style dedicated sensor partition exists; `persist` (`/dev/block/sdc14`) and `nvdata` (`/dev/block/sdc6`) contain no `/sensor` directory.
- **Stock kernel modules (verified loaded in `kernel-modules-list.txt` & unpacked from `vendor_dlkm.img`):**
  - `scp.ko`, `mtk_tinysys_ipi.ko`, `hf_manager.ko` (`drivers/misc/mediatek/sensor/2.0/core/hf_manager.c`), `sensorhub.ko` (`drivers/misc/mediatek/sensor/2.0/sensorhub/`). Zero standalone AP-side `iio` or `input` motion/light sensor `.ko` modules exist.
- **Stock vendor sensor HAL binaries & configs (`installed-files-vendor.txt`):**
  - Service binary: `/vendor/bin/hw/android.hardware.sensors@2.0-service.multihal-mediatek`
  - HAL libraries: `/vendor/lib64/hw/android.hardware.sensors@2.X-subhal-mediatek.so`, `/vendor/lib64/hw/sensors.mediatek.V2.0.so`, `/vendor/lib64/libksensor.so`, `/vendor/lib64/librgbwlightsensor.so`
  - Init / config: `/vendor/etc/init/android.hardware.sensors@2.0-service.multihal-mediatek.rc`, `/vendor/etc/init/hw/init.sensor_2_0.rc`, `/vendor/etc/sensors/hals.conf`
- **Stock properties (`full-properties.txt` / `vendor.prop`):**
  - `ro.vendor.mtk.sensor.support = yes`, `ro.vendor.init.sensor.rc = init.sensor_2_0.rc`, `ro.factory.pedometer = true`.

---

## Smallest Realistic Mainline Bring-Up Path (Post-Soak)

Bringing up the MT6855 SCP remoteproc (`drivers/remoteproc/mtk_scp.c` has no `mt6855` support) plus an out-of-tree `hf_manager` IPI bridge is unnecessary because **both sensor buses can be pinmuxed directly to the AP**:

1. **Step 1 — Magnetometer (`MMC5603`, immediate in-tree win) + ALS/PS bus probe (`STK3A5X`) (`#32`, repo-side wired; on-device probe gated post-soak):**
   - Added SoC-wide `i2c1: i2c@11ed1000` (AP_DMA `0x11300100`, GIC SPI `401`) to `arch/arm64/boot/dts/mediatek/mt6855.dtsi` (matching `i2c3`/`i2c5`/`i2c6`, relying on `i2c-mt65xx` MT6855 26 MHz fallback until an `imp_iic_wrap` clock driver lands).
   - Wired `i2c1_pins` (`GPIO139`/`GPIO140` remuxed from `SCP_SCL0`/`SCP_SDA0` mode 2 to `SCL1`/`SDA1` mode 1), `stk3a5x_pins` (`GPIO17` input pull-up), and `&i2c1` (`400 kHz`) with `mmc5633@30` (`memsic,mmc5603`) and `stk3a5x@46` (`sensortek,stk3a5x`, `status = "okay"`) in `mt6855-cubot-kingkong-11.dts`.
   - Enabled `CONFIG_MMC5633=m` (alongside existing `CONFIG_IIO=y` and `CONFIG_I2C_CHARDEV=y`) in `omnipha_mt6855_defconfig`.
   - On silicon (post-soak): confirm `/sys/bus/iio/devices/iio:device*/in_magn_*` readings from `MMC5603 @ 0x30`, and probe `0x46` reg `0x3E` on `i2c1` to record the exact `STK3A5X` chip ID.
2. **Step 2 — Ambient Light & Proximity (`STK3A5X` on `i2c1 @ 0x46`, optional IRQ `GPIO17`):**
   - Using the measured reg `0x3E` chip ID from Step 1, either add a small `stk3a5x` variant entry to `drivers/iio/light/stk3310.c` (if register-compatible) or write a minimal IIO driver for `STK3A5X`.
3. **Step 3 — 6-Axis Accel/Gyro (`SH5001` on `spi2@11012000`, `GPIO69..72`) (`#32`, repo-side bus/pinctrl wired; placeholder disabled):**
   - Added SoC-wide `spi2: spi@11012000` (GIC SPI `461`, `CLK_PERAO_SPI2_BCLK`) to `mt6855.dtsi` and wired `spi2_pins` (`GPIO69..72` remuxed from `SCP_SPI2_*` mode 1 to `SPI2_{CLK,CSB,MO,MI}` mode 2) + `&spi2` (`status = "okay"`) with placeholder child `sh5001@0` (`status = "disabled"`).
   - Post-soak: verify SPI WHO_AM_I (`reg 0x1F == 0xA1`) on silicon via `spidev` (`CONFIG_SPI_SPIDEV=m`) before filing a follow-up issue for an in-tree `sh5001` IIO SPI driver to enable screen auto-rotation (`iio-sensor-proxy`) in `deck`.

---

## Mainline DT & Kernel Wiring (`#32`, Repo-Side AP-Remux Prep)

| Controller / Device | DT Location | Compatible / `reg` / Bus Config | Pinctrl Remux & Electrical Config (`&pio`) | Conflict Audit | Status & Kernel Config |
|---|---|---|---|---|---|
| **AP `i2c1`** | `mt6855.dtsi` (`i2c@11ed1000`) + `mt6855-cubot-kingkong-11.dts` (`&i2c1`) | `mediatek,mt6855-i2c`, `mediatek,mt6983-i2c`; AP_DMA `0x11300100`; GIC SPI `401`; `400 kHz` | `i2c1_pins`: `GPIO139` (`FUNC_SCL1`), `GPIO140` (`FUNC_SDA1`), `input-schmitt-enable`, `bias-pull-up` (remuxed from `SCP_I2C0` mode 2) | **None** (zero existing `mt6855.dtsi`/board users; SCP not booted) | `status = "okay"`; `CONFIG_I2C_MT65XX=y`, `CONFIG_I2C_CHARDEV=y` |
| **`MMC5603` Mag** | `&i2c1/mmc5633@30` | `memsic,mmc5603`, `reg = <0x30>` | Shares `i2c1_pins` (polled, no IRQ GPIO) | **None** | `status = "okay"`; `CONFIG_IIO=y`, `CONFIG_MMC5633=m` |
| **`STK3A5X` ALS/PS** | `&i2c1/stk3a5x@46` | `sensortek,stk3a5x`, `reg = <0x46>`, `interrupts = <17 IRQ_TYPE_LEVEL_LOW>` | `stk3a5x_pins`: `GPIO17` (`FUNC_GPIO17`), `input-enable`, `input-schmitt-enable`, `bias-pull-up` | **None** (GPIO17 unused in DTS) | `status = "okay"` (no driver bound; `i2c-dev` probes reg `0x3E` post-soak) |
| **AP `spi2`** | `mt6855.dtsi` (`spi@11012000`) + `mt6855-cubot-kingkong-11.dts` (`&spi2`) | `mediatek,mt6983-spi`, `mediatek,mt6855-spi`; GIC SPI `461`; `CLK_PERAO_SPI2_BCLK`; `pad-select = <0>` | `spi2_pins`: `GPIO69..71` (`FUNC_SPI2_{CLK,CSB,MO}`, schmitt, `bias-disable`), `GPIO72` (`FUNC_SPI2_MI`, schmitt, `bias-pull-down`) (remuxed from `SCP_SPI2` mode 1) | **None** (zero existing `mt6855.dtsi`/board users; SCP not booted) | `status = "okay"`; `CONFIG_SPI_MT65XX=y`, `CONFIG_SPI_SPIDEV=m` |
| **`SH5001` 6-axis IMU** | `&spi2/sh5001@0` | `senodia,sh5001`, `reg = <0>`, `spi-max-frequency = <10000000>` | Shares `spi2_pins` (**no IRQ wired**: stock `eint_num = 4` conflicts with `GPIO4` NV IR LED `#33`) | `GPIO4` kept exclusively on NV IR LED (`#33`) | `status = "disabled"` placeholder until post-soak WHO_AM_I `0x1F=0xA1` probe & driver |

## Live Read-Only Probe (`2026-12-14`, `7.3.8-gff47de154272`, `#32` Reopened)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gff47de154272` (running stock `vendor_boot_a` + `dtbo_a` FDT):

- Live DT: `/i2c@11ed1000` (`i2c-1`, `mediatek,mt6983-i2c`) and `/soc/spi2@11012000` (`spi2`, bound to `mtk-spi`) contain zero sensor child nodes.
- Live `pinctrl_paris`: `GPIO139`/`GPIO140` = mode `2` (`SCP_SCL0`/`SCP_SDA0`, not AP `SCL1`/`SDA1` mode `1`); `GPIO69..72` = mode `1` (`SCP_SPI2_CK/CS/MO/MI`, not AP `SPI2` mode `2`); `GPIO17` = mode `0` input HIGH (unclaimed).
- AP `/dev/i2c-1` probe: `0x30` reg `0x39` (`mmc5633`) → `-ETIMEDOUT` (`errno=110`); `0x46` reg `0x3e` (`stk3a5x`) → `-ETIMEDOUT` (`errno=110`).
- `/sys/bus/spi/devices/`: `spi0.0`, `spi1.0`, `spi3.0` only (no `spi2.0`); `/sys/bus/iio/devices/`: `iio:device0` (`mt6363-auxadc`) only; `CONFIG_MMC5633=m` unbound.
- **Remaining gap:** remux `GPIO139/140` → `i2c1` and `GPIO69..72` → `spi2` on the live device (via mainline DTB / stock-FDT binding path `#48`), measure `0x30`/`0x46`/`sh5001` (`0xA1`) chip IDs, and bind `mmc5633` (`#32`).
