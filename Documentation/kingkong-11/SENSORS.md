# Cubot KingKong 11 · Motion & Environment Sensors Audit (`#31`)

> **Status:** Live on `7.3.8-g869b5569379d`: `SH5001` 6-axis IMU on `spi2.0` (`iio:device0`, `#73` convergent-read fix verified & closed), `MMC5603` compass on `i2c-1 @ 0x30` (`iio:device2`), both with mount matrices (#49, #61, #63, #64, #73). `STK3A5X` ALS/PS not fitted (all 12 AP I2C buses scanned). Full live-tree inventory in [Live Full-Tree Sensor Audit](#live-full-tree-sensor-audit-2026-12-15-73-8-g41d57ff2d1a8).

### What is fitted / what is not (live probe, 2026-12-15)

| | Found |
|---|---|
| ✅ Live in mainline | `SH5001` 6-axis IMU (`spi2.0`, `iio:device0`) · `MMC5603` compass (`i2c-1 @ 0x30`, `iio:device2`) · front touch `ICNL9922C` (`spi3.0`) · rear touch `CST816x` (`i2c-6`) · NFC `slmnfc` (`i2c-3`) · PMIC auxadc `iio:device1` (16 ch) · rear tiny LCD (`spi0.0`) · all 4 cameras · `aw88395` PA · `hl1280` switch · vibrator · LED |
| ⚪ Declared in stock DT, not fitted (NACK) | `stk3a5x` ALS/PS (`0x46`) · 4 camera EEPROMs · 4 camera AF VCM modules · `aw883xx@34` secondary PA · `rt5512` · `gate-ic@11` · `wl28661d` · `rt6160` · `cap_touch_tls` · `aw2013` |
| 🔴 Fitted, no mainline driver | Goodix G3S fingerprint (`spi1.0`) · `vcp@1ec00000` |
| — Not in hardware | barometer · hall · SAR · eSIM · 3.5 mm jack |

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

## Live AP-Remux Probe (`2026-12-14`, `7.3.8-g2ef2115ca73d`, `#48` Overlay Active, `#32` Partial)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g2ef2115ca73d` (`0be2afa6f` + `2ef2115ca`, built-in stock-FDT DTBO overlay active):

- **Pinmux (`pinctrl_paris`):** `GPIO139`/`GPIO140` = mode `1` (`SCL1`/`SDA1`, `1001001111 (7)`); `GPIO69..72` = mode `2` (`SPI2_CLK/CSB/MO/MI`).
- **`MMC5603` (`i2c-1 @ 0x30` — LIVE & BOUND):** `mmc5633_i2c` bound `1-0030` (`rc=0`, `9459 µs`) → `/sys/bus/iio/devices/iio:device1` (`name = mmc5603`). Direct `I2C_RDWR` reg `0x39` = **`0x12`**. Live IIO readback: sample 1 `X=548779 Y=549782 Z=530802 T=61`, sample 2 `X=548810 Y=549772 Z=530866 T=61` (`in_magn_scale=0.000062500`, `in_temp_scale=0.800000000`, `in_temp_offset=-75`).
- **`SH5001` (`spi2.0` — WHO_AM_I `0xA1` PROVEN):** temporarily bound `spidev` to `spi2.0` via `driver_override` (`/dev/spidev2.0`); reg `0x1F` (`0x9F`) returned **`0xA1`** in both SPI mode 0 (`[0x7f, 0xa1]`) and mode 3 (`[0xff, 0xa1]`); reg `0x00` returned `0xF3`.
- **`STK3A5X` (`i2c-1 @ 0x46` — `-ENXIO` NACK):** `I2C_RDWR` reg `0x3E` returned `-ENXIO` (`errno=6`, NACK — bus live, no longer `-ETIMEDOUT`). Full `i2c-1` scan (`0x08..0x77`) found only `0x30`, and `0x46..0x49` probes across all other AP `/dev/i2c-*` buses returned no ACK.
- **Remaining gap (`#32` OPEN):** determine why `stk3a5x` did not ACK at `0x46` (check `SCP_I2C4` `GPIO155/156` → `i2c-9` or gated supply rail) and add an in-tree `senodia,sh5001` IIO SPI driver (tracked in `#49`).

## Live `SH5001` IIO SPI Driver & `STK3A5X` SKU Verdict (`2026-12-14`, `7.3.8-g232ad5d7e0c1`, `#49` & `#32` CLOSED)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g232ad5d7e0c1` (`6947577f0` + `9f39d340f` + `232ad5d7e`):

### 1. Senodia `SH5001` 6-Axis IMU (`drivers/iio/imu/sh5001.c`, `CONFIG_SENSORS_SH5001=y`, `#49` CLOSED)

- **Driver & hardware protocol:** Banked SPI access (reg `0x7F`: bank 0 for `0x00..0x7F`, bank 1 for `0x80..0xFF`; SPI mode 0 up to 10 MHz, verified clean at 1/4/10 MHz); `WHO_AM_I` reg `0x1F = 0xA1`; hardware reset and accel/gyro init (`0x20..0x25`, `0x28`) matched to stock `scp_a.bin` `sh5001.c`. Polled-mode IIO triggered buffer (`iio-trig-hrtimer` compatible; no IRQ wired because stock `eint_num = 4` conflicts with rear IR LED `GPIO4`).
- **Auto-bind (`dmesg`):**
  - `[    1.558081] sh5001 spi2.0: Senodia SH5001 6-axis IMU probed (WHO_AM_I=0xa1)`
  - `[    1.559553] probe of spi2.0 with driver sh5001 returned 0 after 224367 usecs`
- **IIO sysfs (`/sys/bus/iio/devices/iio:device0`, `name = sh5001`):**
  - `in_accel_scale = 0.002394202` m/s²/LSB (±8g default; `scale_available`: `0.000598550 0.001197101 0.002394202 0.004788403` for ±2/4/8/16g)
  - `in_anglvel_scale = 0.001065264` rad/s/LSB (±2000 dps default; `scale_available`: `0.000066579 0.000133158 0.000266316 0.000532632 0.001065264` for ±125/250/500/1000/2000 dps)
  - Static bench readback (5 samples): `acc_raw = (-534, 3848, 1756)` → `(-1.279, +9.213, +4.204) m/s²`, `|a| = 10.207 m/s²` (**`1.041 g`**); `gyro_raw = (3, -103, -20)` → `(+0.0032, -0.1097, -0.0213) rad/s`.
- **Polled `iio-trig-hrtimer` buffer + dynamic motion check:** 30 frames at 50 Hz (`dt = 20.00 ms`, 24 B/frame: 6× `s16` + 4 B pad + `s64` timestamp) with a mid-capture haptic pulse: `acc_x` peak-to-peak jumped from `15 LSB` at rest to **`966 LSB` (`2.31 m/s²`)** mid-pulse (`gyro_x` p2p `5 → 31 LSB`) and settled cleanly back to rest.
- **Userspace (`iio-sensor-proxy` `3.9-1`):** `udev` tags `iio:device0` with `IIO_SENSOR_PROXY_TYPE=iio-poll-accel iio-buffer-accel`; `iio-sensor-proxy.service` active/running and `monitor-sensor` reports `=== Has accelerometer (orientation: bottom-up, tilt: tilted-up)`.

### 2. `STK3A5X` ALS/PS Investigation & Unfitted SKU Verdict (`#32` CLOSED)

- **Stock DT & SCP firmware proof:** Stock `vendor_boot_a` + `dtbo_a` declare zero ALS/PS nodes on any AP I2C bus. Stock `scp_a.bin` `sensor_dts` (`dram+0x0d080..0x0d10f`) lists `stk3a5x` on `bus_id = 0` (`SCP_I2C0` = `GPIO139/140` = AP `i2c-1`, the same bus where `MMC5603 @ 0x30` ACKs), `slave_addr = 0x46`, `eint_num = 17` (`GPIO17`, `in hi`). Disassembly of `stk3a5x_parse_dts` / `stk3a5x_detect` (`0xc0880..0xc0a7a` in `scp_a.bin`) confirms it reads reg `0x3E` directly at `bus_id=0 @ 0x46` (`400 kHz`) with zero regulator or GPIO enable calls.
- **Full AP I2C bus scans (all 12 controllers, including remuxed `i2c-9`):**
  - Remuxed `GPIO155/156` from `SCP_SCL4/SCP_SDA4` (mode 3) to AP `SCL9/SDA9` (mode 1, `MTK_PULL_SET_RSEL_111`, commit `232ad5d7e`): `/dev/i2c-9` transitioned from `-ETIMEDOUT` to live `-ENXIO` across `0x08..0x77` with **0 ACKs** (both bare read and `wr(0x3e)+rd`).
  - `/dev/i2c-1` (`0x08..0x77`, bare read + `wr(0x3e)+rd`): only `0x30` (`MMC5603` ID `0x12`) ACKs; `0x46` and all common ALS/PS addresses (`0x38, 0x39, 0x44..0x49, 0x53, 0x57, 0x60`) NACK (`-ENXIO`).
  - `/dev/i2c-2..8` (`0x08..0x77`): only known board devices ACK (`i2c-3`: `0x42`, `0x61`; `i2c-5`: MT6375 `0x1a/34/4a/4e/55/64`; `i2c-6`: `0x35`, `0x52`; camera buses `i2c-2/4/7/8` empty when powered off). `i2c-0/10/11` unused in stock `dtbo_a`.
- **Supply rails & factory calibration:** Both sensor supply rails (`mt6363_vio18` `1.82 V` and `mt6369_vio28` `2.80 V`, HW reg `0x1bcf=0x01`, `0x1d9d=0x09`) plus `vaux18`/`vaud28`/`vusb` are ON in hardware; unused `mt6369_vtp` (`0x1c15=0x00`, `0x1da5=0x04` 1.8 V reset default) is never configured by stock DT/Preloader/LK. Stock `nvcfg.bin` (`/mnt/vendor/nvcfg/sensor/`) contains only `acc_cali.json`, `mag_bias.json`, and `mag_cali.json` (zero ALS/PS calibration files), while `ProjectConfig.mk` enables `MTK_ULTRASND_PROXIMITY = yes` and stock `vendor_boot_a` wires `snd_scp_ultra` (ultrasonic proximity).
- **Verdict:** No optical `stk3a5x` IC is populated on this KingKong 11 unit (`#32` closed; no driver follow-up needed).

## Live `SH5001` Mount-Matrix & `iio-sensor-proxy` Orientation Fix (`2026-12-15`, `7.3.8-g7d43ff9980fb`, `#61` OPEN for 4-pose check)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g7d43ff9980fb` (`99c3a0a59`):

- **Stock vendor frame derivation (no guesswork):**
  - Stock `scp_a.bin` `sensor_dts` (`tinysys-scp-RV55_A_dram+0xd000..0xd03f`) sets `sh5001` `direction = 0`.
  - Disassembly of `scp_sram.elf` `coordinate_map` (`0x214cc`, table `0x4cb50`) confirms `direction = 0` is `sign=(+1, +1, +1), map=(0, 1, 2)` (identity in Android coordinates: `+X` right, `+Y` top, `+Z` out of screen). Disassembly of `sh5001` sample readout (`0xbd854..0xbd892`) confirms raw 16-bit LE registers `0x00..0x0b` pass directly into `coordinate_map(direction, raw)` with no pre-swap or sign flip.
  - Cross-check against bench pose: the unit stands upright in a phone stand tilted back `~25°` (confirmed by `images/cam-s5khm2sp-rear-main-2026-12-15.png`), giving raw accel `(-478, +3857, +1767)` → `(-1.14, +9.23, +4.23) m/s²` (`|a| = 10.22 m/s²`, `atan2(4.23, 9.23) = +24.6°`), matching Android `direction = 0`.
  - Disassembly of `/usr/libexec/iio-sensor-proxy` (`0x7880..0x7b30`) confirms `orientation_calc()` expects `y < 0` for `normal`, `y > 0` for `bottom-up`, `x > 0` for `left-up`, `x < 0` for `right-up`, and `tilt_calc()` expects `z > 0` for `face-up`/`tilted-up`. Thus the Android → Linux IIO transform is a `180°` rotation around Z (`det = +1`): `mount-matrix = "-1", "0", "0", "0", "-1", "0", "0", "0", "1"`. Without it, portrait and both landscape poses are inverted `180°`.
- **Driver & DT (`99c3a0a59`):**
  - `drivers/iio/imu/sh5001.c`: reads DT `mount-matrix` via `iio_read_mount_matrix()` and exposes `IIO_MOUNT_MATRIX(IIO_SHARED_BY_DIR, sh5001_get_mount_matrix)` (`/sys/bus/iio/devices/iio:device0/in_mount_matrix`) across all 6 accel and gyro channels (overridable via DT or udev `ACCEL_MOUNT_MATRIX`).
  - Wired `mount-matrix` in `mt6855-cubot-kingkong-11.dts` and `drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.dtso`.
- **Live cold-boot measurement (`7.3.8-g7d43ff9980fb`, upright in bench stand):**
  - `/sys/bus/iio/devices/iio:device0/in_mount_matrix`: `-1, 0, 0; 0, -1, 0; 0, 0, 1`
  - 5-sample bench readback (scale `0.002394202` m/s²/LSB, gyro `0.001065264` rad/s/LSB): `acc = (-479,3855,1767)`, `(-487,3855,1760)`, `(-478,3858,1760)`, `(-473,3859,1762)`, `(-478,3859,1788)`; `gyro = (4,-105,-23)`, `(5,-106,-22)`, `(0,-102,-20)`, `(3,-104,-22)`, `(2,-102,-20)`.
  - `iio-sensor-proxy`: `HasAccelerometer = true`, **`AccelerometerOrientation = "normal"`** (was `"bottom-up"` before `99c3a0a59`), `AccelerometerTilt = "tilted-up"`.
- **Remaining gap (`#61` kept OPEN):** Physical rotation of the unit across the remaining poses (flat `face-up`, `bottom-up`, `left-up`, `right-up`) and dynamic gyro axis verification are hardware-gated on the unattended bench unit.

## Live `MMC5603` Mount-Matrix (`direction = 3`) & Polarity/Offset Audit (`2026-12-15`, `7.3.8-gda4f8d1ad6cc`, `#63` CLOSED)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gda4f8d1ad6cc` (`da4f8d1ad`):

- **Stock vendor frame derivation (no guesswork):**
  - Stock `scp_a.bin` `sensor_dts` (`tinysys-scp-RV55_A_dram` @ `0xc36b0 + 0xd040..0xd07f`) sets `mmc5603` `bus_id = 0`, `slave_addr = 0x30`, **`direction = 3`**.
  - Disassembly of `scp_sram.elf` `mmc5603_init` (`0xbf90a..0xbf964`, overlay VMA delta `0x6bfee`) confirms `"direction"` is stored at `dev+0xc`.
  - Disassembly of `mmc5603_sample` (`0xbff9a..0xc0036`) confirms raw 16-bit big-endian registers `0x00..0x05` (`XOUT0..ZOUT1`) have `0x8000` subtracted with **zero pre-swap and zero pre-sign-flip**, then pass directly to `coordinate_map(direction, int32_t data[3])` (`0xbffee: jal 0x8d4ba` → SRAM `0x214cc`), followed by uniform `+1/1024` G/LSB (`0x4c91c`) × `+100.0` (`0x4ca48` → µT) scaling with no post-sign-flip.
  - Disassembly of `coordinate_map` (`0x214cc..0x21534`, 8×6-byte table at `0x4cb50..0x4cb7f`, `[sign[0..2], map[0..2]]`) confirms it computes `tmp[map[i]] = data[i] * sign[i]` (`i = 0, 1, 2`) and writes `tmp[0..2]` back to `data[0..2]`.
  - Table row `direction = 3` (`0x4cb62`) is `sign = [+1, -1, +1]`, `map = [1, 0, 2]`:
    - `out_X = tmp[0] = -raw_Y`
    - `out_Y = tmp[1] = +raw_X`
    - `out_Z = tmp[2] = +raw_Z`
  - Matrix form (`det = +1`, +90° CCW rotation about `+Z`):
    ```
    [  0, -1,  0 ]
    [  1,  0,  0 ]
    [  0,  0,  1 ]
    ```
  - **Android vs Linux IIO magnetometer frame:** Unlike accelerometers (where `iio-sensor-proxy` requires a 180° Z rotation from Android `direction = 0`), Linux IIO magnetometers (`Documentation/devicetree/bindings/iio/mount-matrix.txt`, lines 31–34 & 93–127) use the exact same device frame as Android (`+X` right, `+Y` top, `+Z` out of screen). Thus the Linux IIO `mount-matrix` is `M_dir3` directly: `"0", "-1", "0", "1", "0", "0", "0", "0", "1"` (`det = +1`).
- **Live silicon physics cross-check (single-pose `SET`/`RESET`/`AUTO_SR` + 2-pose hard-iron cancellation):**
  - Upright stand pose (`sh5001` Android `direction = 0`): `acc = (-485, +3861, +1768)` → upward unit vector `u_up = (-0.113, +0.903, +0.414)`, downward `u_down = (+0.113, -0.903, -0.414)` (`~24.6°` tilt back).
  - Direct live I2C `SET`/`RESET`/`AUTO_SR` readback on `1-0030` (`ID = 0x12`):
    - `SET` (`CTRL0=0x08` + `0x01`): `raw = (500669, 502007, 524978)`, centered `(-23619, -22281, +690)`
    - `RESET` (`CTRL0=0x10` + `0x01`, state left by upstream `mmc5633_init()`): `raw = (548720, 550325, 531682)`, centered `(+24432, +26037, +7394)`
    - `AUTO_SR` (`CTRL0=0x21`, same polarity used by stock `scp_a.bin` `0x08`/`0xa0`): `raw = (500235, 500113, 520898)`, centered `(-24053, -24175, -3390)`
    - Bridge-offset-free `(SET - RESET)/2 = (-24025.5, -24159.0, -3352.0)` LSB → `(-146.64, -147.45, -20.46) µT` (`16384 LSB/G`), with bridge zero-field offset `(+406.5, +1878.0, +4042.0)` LSB (`+2.5, +11.5, +24.7 µT`).
  - Transformed with `M_dir3`: `B_dev = (+147.45, -146.64, -20.46) µT` (`|B| = 208.96 µT`, includes uncalibrated local hard-iron bias from chassis/stand); downward projection `B_dev · u_down = +157.6 µT > 0` (downward, consistent with Northern-Hemisphere geomagnetic dip).
  - **2-pose hard-iron-cancelling check:** Comparing the upright stand pose against a sideways pose (`acc = (-4597, +1497, +636)`, `Δu_down = (+0.83, +0.59, +0.28)`), the hard-iron-free `SET`-polarity field change was `ΔB_raw_set = (+36.2, -18.4, +8.1) µT`; applying `M_dir3` yields `ΔB_dev = (+18.4, +36.2, +8.1) µT` (`|ΔB| = 41.4 µT`, all 3 components positive, `ΔB_dev · Δu_down = +38.9 µT`, `cos θ = +0.89`), uniquely confirming `direction = 3` (`dir 0/1/2` yield `+21.5 / -34.4 / -16.9 µT`).
- **Driver & DT (`da4f8d1ad`):**
  - `drivers/iio/magnetometer/mmc5633.c`: reads DT `mount-matrix` via `iio_read_mount_matrix()` in `mmc5633_common_probe()` and exposes `IIO_MOUNT_MATRIX(IIO_SHARED_BY_DIR, mmc5633_get_mount_matrix)` (`/sys/bus/iio/devices/iio:device2/in_mount_matrix`) on the three `IIO_MAGN` channels; raw magnetometer and temperature channels unchanged.
  - Wired `mount-matrix = "0", "-1", "0", "1", "0", "0", "0", "0", "1"` on `&i2c1` `mmc5633@30` in both `mt6855-cubot-kingkong-11.dts` and `drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.dtso`.
- **Live cold-boot measurement (`7.3.8-gda4f8d1ad6cc`, upright in bench stand, `151.66 s` uptime):**
  - `dmesg`: `probe of 1-0030 with driver mmc5633_i2c returned 0 after 17118 usecs`.
  - `/sys/bus/iio/devices/iio:device2/in_mount_matrix`: **`0, -1, 0; 1, 0, 0; 0, 0, 1`** (`det = +1.0`).
  - Channels: `in_magn_scale = 0.000062500`, `in_magn_sampling_frequency = 1.200000`, `in_temp_raw = 62`, `in_temp_scale = 0.800000000`, `in_temp_offset = -75`.
  - 5-sample bench readback (raw unsigned 20-bit, `M_dir3 * (raw - 524288)`):
    - Sample 1: `raw = (548969, 550051, 531202)` → `M*raw = (-550051, 548969, 531202)`, centered `(+24681, +25763, +6914)` → `M*centered = (-25763, +24681, +6914)` (`-161.02, +154.26, +43.21 µT` at `0.00625 µT/LSB`)
    - Sample 5: `raw = (548974, 550097, 531330)` → `M*raw = (-550097, 548974, 531330)`, centered `(+24686, +25809, +7042)` → `M*centered = (-25809, +24686, +7042)` (`-161.31, +154.29, +44.01 µT`)
  - Non-regression on `iio:device0` (`sh5001`): `in_mount_matrix` unchanged (`-1, 0, 0; 0, -1, 0; 0, 0, 1`), `acc = (-523, 3860, 1761)`..`(-765, 3873, 1753)`, `gyro = (4, -104, -22)`..`(1, -104, -22)`, `iio-sensor-proxy` `HasAccelerometer = true`, `AccelerometerOrientation = "normal"`, `AccelerometerTilt = "tilted-up"`.
- **Upstream `mmc5633.c` follow-up (`#64`):** Upstream `mmc5633_init()` ends on `MMC5633_CTRL0_RESET` (inverting all three axes `-B`, a `det = -1` reflection that must not be folded into `mount-matrix`) and omits `IIO_CHAN_INFO_OFFSET = -524288`; resolved in `#64` (`40f0f47a9`, below).

## Live `MMC5603` `AUTO_SR` Polarity & `-524288` Midscale Offset Fix (`2026-12-15`, `7.3.8-g41d57ff2d1a8`, `#64` CLOSED)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g41d57ff2d1a8` (`40f0f47a9` + `41d57ff2d`, `boot.img` SHA-256 `e433f2c12c1e...`):

- **Driver design (`40f0f47a9`, `drivers/iio/magnetometer/mmc5633.c`, `LLVM=1 W=1` zero warnings):**
  - `mmc5633_init()` runs `RESET -> 1 ms -> SET -> 1 ms` so the bridge finishes in forward (`SET`, `+B`) polarity (also fixing I3C HDR-DDR mode).
  - `mmc5633_take_measurement()` sets `MMC5633_CTRL0_MEAS_M | MMC5633_CTRL0_AUTO_SR_EN` (`0x21`) on every magnetic measurement so MMC5603/MMC5633 silicon executes internal SET/RESET bridge-offset cancellation in a single command (matching stock `scp_a.bin` and avoiding 2× I2C overhead vs `mmc5983.c` software differential).
  - Keeps `in_magn_{x,y,z}_raw` as unmodified 20-bit unsigned hardware counts (`0..1048575`) and exposes `IIO_CHAN_INFO_OFFSET = -524288` (`in_magn_offset`, shared by type), matching `Documentation/ABI/testing/sysfs-bus-iio`, `drivers/iio/magnetometer/si7210.c`, and `mmc5633.c`'s own `IIO_TEMP` offset (`-75`). `#63` `in_mount_matrix` and temperature channels are untouched.
- **Live cold-boot readback (`/sys/bus/iio/devices/iio:device2`, `name = mmc5603`, `probe rc=0` in `4972 µs`):**
  - `in_mount_matrix`: `0, -1, 0; 1, 0, 0; 0, 0, 1`
  - `in_magn_offset`: **`-524288`**, `in_magn_scale`: `0.000062500`, `in_magn_sampling_frequency`: `1.200000`
  - `in_temp_raw`: `62`, `in_temp_scale`: `0.800000000`, `in_temp_offset`: `-75`
  - 5 consecutive live samples: `raw = (500760, 500046, 521042)` .. `(500739, 500041, 521058)` → `raw + offset = (-23528, -24242, -3246)` .. `(-23549, -24247, -3230)` LSB.
- **Live silicon `(SET - RESET)/2` cross-check (`1-0030` at the same static upright-stand pose):**
  - Driver before direct I2C check: `raw = (500712, 500059, 521042)`, `raw + offset = (-23576, -24229, -3246)` LSB = `(-147.35, -151.43, -20.29) µT`
  - Manual `SET` (`0x08`+`0x01`): `raw = (501085, 502023, 525138)`, centered `(-23203, -22265, +850)`
  - Manual `RESET` (`0x10`+`0x01`): `raw = (548209, 550503, 531634)`, centered `(+23921, +26215, +7346)`
  - Manual `(SET - RESET)/2`: `(-23562.0, -24240.0, -3248.0)` LSB = `(-147.26, -151.50, -20.30) µT`; bridge zero-field offset `(+359.0, +1975.0, +4098.0)` LSB = `(+2.24, +12.34, +25.61) µT`
  - Driver immediately after manual `RESET` (proving `AUTO_SR_EN` self-recovers without re-init): `raw = (500706, 500016, 521026)`, `raw + offset = (-23582, -24272, -3262)` LSB = `(-147.39, -151.70, -20.39) µT` — **delta vs manual `(SET - RESET)/2`: `(-20.0, -32.0, -14.0)` LSB = `(-0.12, -0.20, -0.09) µT`** (sub-noise-floor, bridge offset cancelled).
  - Matrix-transformed via `in_mount_matrix` (`M_dir3`) with live `sh5001` `acc = (-398, +3846, +1759)` (`u_down = (+0.094, -0.905, -0.414)`): `B_dev = (+151.70, -147.39, -20.39) µT` (`|B| = 212.49 µT`), **`B_dev · u_down = +156.10 µT > 0`** (downward with zero manual sign negation or `-524288` post-subtraction).
- **`SH5001` non-regression (`iio:device0`) & `>= 120 s` boot-survival gates (`181.76 s` uptime):** `in_mount_matrix` unchanged (`-1, 0, 0; 0, -1, 0; 0, 0, 1`), `acc = (-396..405, 3844..3864, 1755..1781)`, `gyro = (3..4, -100..-103, -21)`, `iio-sensor-proxy` `HasAccelerometer = true`, `AccelerometerOrientation = "normal"`, `AccelerometerTilt = "tilted-up"`; all boot-survival gates pass (`#64` closed).

## Live Full-Tree Sensor Audit (`2026-12-15`, `7.3.8-g41d57ff2d1a8`)

Every `status = "okay"` node in the live runtime DT was enumerated and every I2C address probed read-only. Complete inventory:

### Live IIO devices (3)

| IIO device | Driver | Channels | State |
|---|---|---|---|
| `iio:device0` | `sh5001` (`senodia,sh5001`, `spi2.0`, `WHO_AM_I = 0xA1`) | `in_accel_{x,y,z}`, `in_anglvel_{x,y,z}`, `in_mount_matrix` (`-1,0,0; 0,-1,0; 0,0,1`) | ✅ live, `#49` CLOSED, `#61` OPEN for 4-pose |
| `iio:device1` | `MT6363` auxadc | 16 channels: `bat_adc`, `batt_temp`, `chip_temp`, `cdt_v`, `vcore_temp`, `vproc_temp`, `vgpu_temp`, `sys_sns_v`, `tref_v`, `in1_v`–`in7_v` | ✅ 16/16 ch read cleanly (`#74` CLOSED; 8 populated, `bat_adc`/`batt_temp`/`in2_v`–`in7_v` unwired on board; pack NTC is on MT6375 HK2 `#65`) |
| `iio:device2` | `mmc5603` (`memsic,mmc5603`, `i2c-1 @ 0x30`, ID `0x12`) | `in_magn_{x,y,z}`, `in_magn_offset` (`-524288`), `in_mount_matrix` (`0,-1,0; 1,0,0; 0,0,1`), `in_temp` | ✅ live, `#63`/`#64` CLOSED |

### Live SPI devices (4)

| SPI device | Driver | Compatible | State |
|---|---|---|---|
| `spi0.0` | `hxytech-spi-lcd` | `hxytech, spi_tiny_lcd` | ✅ rear 360×360 LCD, `#54` CLOSED |
| `spi1.0` | **unbound** | `mediatek,finger-spi` | 🔴 blocked on vendor TEE/TA (`#37` closed) |
| `spi2.0` | `sh5001` | `senodia,sh5001` | ✅ 6-axis IMU |
| `spi3.0` | `chipone-icnl9922c` | `touch,spi` | ✅ front touch, `event5` |

### Live I2C probe matrix (all stock `status = "okay"` nodes, read-only)

| Bus | Address | Compatible | Driver | Probe | Verdict |
|---|---|---|---|---|---|
| `i2c-1` | `0x30` | `memsic,mmc5603` | `mmc5633_i2c` | ACK | ✅ fitted |
| `i2c-1` | `0x46` | `sensortek,stk3a5x` | — | NAK | ⚪ not fitted (`#32`) |
| `i2c-2` | `0x10` | `samsung,s5khm2sp` | `s5khm2sp` | NAK (idle) | ✅ fitted (`#50`) |
| `i2c-2` | `0x50` | `mediatek,camera_eeprom` | — | NAK | ⚪ no discrete EEPROM ACK |
| `i2c-2` | `0x72` | `mediatek,camera_main_af` | — | NAK | ⚪ VCM AF module not reachable |
| `i2c-3` | `0x28` | `slm,slmnfc` | `slmnfc` | NAK (idle) | ✅ fitted (`#58`) |
| `i2c-3` | `0x42` | `mediatek,hl1280-i2c` | `fsa4480` | ACK | ✅ fitted |
| `i2c-3` | `0x45` | `awinic,aw2013` | — | NAK | ⚪ not fitted (`#38`) |
| `i2c-3` | `0x61` | `southchip,sc853x-standalone` | — | ACK | ✅ fitted, unbound in mainline (`#43`) |
| `i2c-4` | `0x10` | `samsung,s5kgd1sp` | `s5kgd1sp` | NAK (idle) | ✅ fitted (`#51`) |
| `i2c-4` | `0x51` | `mediatek,camera_eeprom` | — | NAK | ⚪ not fitted |
| `i2c-5` | `0x28` | `willsemi,wl28661d` | — | NAK | ⚪ not fitted |
| `i2c-5` | `0x34` | `mediatek,mt6375` | `mt6375-battery` | ACK | ✅ PMU (`#24`) |
| `i2c-5` | `0x4e` | — | `mt6375-tcpc` | ACK | ✅ Type-C port (`#25`/`#42`) |
| `i2c-5` | `0x75` | `richtek,rt6160` | — | NAK | ⚪ not fitted |
| `i2c-6` | `0x11` | `mediatek,gate-ic-i2c` | — | NAK | ⚪ panel gate IC not fitted |
| `i2c-6` | `0x15` | `hynitron,cst816s` | `cst816x` | ACK | ✅ rear touch (`#57`) |
| `i2c-6` | `0x2e` | `mediatek,cap_touch_tls` | — | NAK | ⚪ not fitted |
| `i2c-6` | `0x34` | `awinic,aw883xx_smartpa` | — | NAK | ⚪ secondary PA not fitted |
| `i2c-6` | `0x35` | `awinic,aw883xx_smartpa` | `aw88395` | ACK | ✅ primary PA (`#27`) |
| `i2c-6` | `0x3e` | `mediatek,i2c_lcd_bias` | `icnl9922c-lcd-bias` | NAK (idle) | ✅ front panel bias |
| `i2c-6` | `0x5c` | `richtek,rt5512` | — | NACK | ⚪ not fitted |
| `i2c-7` | `0x0c` | `mediatek,camera_main_three_af` | — | NACK | ⚪ not fitted |
| `i2c-7` | `0x1a` | `sony,imx355` | `imx355` | NAK (idle) | ✅ fitted (`#53`) |
| `i2c-7` | `0x1b` | `mediatek,camera_sub_two_af` | — | NACK | ⚪ not fitted |
| `i2c-7` | `0x50` | `mediatek,camera_eeprom` | — | NACK | ⚪ not fitted |
| `i2c-8` | `0x0c` | `mediatek,camera_main_two_af` | — | NACK | ⚪ not fitted |
| `i2c-8` | `0x10` | `sony,imx350` | `imx350` | NAK (idle) | ✅ fitted (`#52`) |
| `i2c-8` | `0x50` | `mediatek,camera_eeprom` | — | NACK | ⚪ not fitted |

### Live input devices (7)

`mtk-kpd` (AP keypad), `gpio-keys` (rugged `KEY_F1`), `mt6363-keys` (`PWRKEY`/`HOMEKEY`), `Hynitron CST816x Series Touchscreen` (rear), `regulator-haptic` (`FF_RUMBLE`), `mt6855-mt6369 Headset Jack`, `Chipone ICNL9922C Touchscreen` (front).

### Verdict

- **Fitted and live in mainline:** SH5001 6-axis IMU, MMC5603 magnetometer, front ICNL9922C touch, rear Hynitron CST816x touch, NFC, magnetometer/ALS gap, PMIC auxadc (incl. `batt_temp`), rear tiny LCD, all 4 camera sensors, AW88395 PA, HL1280 switch, vibrator, LED.
- **Stock-DT nodes that stay unbound with no upstream driver:** fingerprint SPI, camera AF/EEPROM modules, `wl28661d`, `rt6160`, `cap_touch_tls`, `gate-ic`, `aw883xx@34`, `rt5512`, `vcp@1ec00000`.
- **No sensor class in the hardware tree is missing from this inventory:** no barometer, no hall, no SAR, no ALS/PS (`stk3a5x` `0x46` NACK), no ambient-light/UV, no pressure, no gas, no eSIM.

## `SH5001` Torn 16-Bit Sample Root Cause & Convergent-Read Fix (`2026-12-15`, `#73` CLOSED on `7.3.8-g869b5569379d`)

Audited on stock `scp_a.bin` (`middleware/sensorhub/drivers/physical/accgyro/sh5001.c`, disassembled `0xbc170..0xbe3a0`) and measured live on Cubot KingKong 11 (`KINGKONG_11`, `7.3.8-gcde57271e2cb`, `CONFIG_SENSORS_SH5001=y`, read-only over WLAN SSH):

- **No hardware BDU / direct-read latch register:** Disassembly of the stock Senodia/MediaTek SCP driver confirms no block-data-update or read-status-to-freeze bit exists in the bank 0 (`0x00..0x7F`) or bank 1 (`0x80..0xFF`) register map. Stock SCP never reads the live output registers `0x00..0x0b` directly — it drains complete 6/12-byte frames exclusively from the hardware FIFO (`0x1b`/`0x1c` count/status, `0x1d` FIFO data, `0x35..0x39` FIFO config).
- **Proven silicon mechanism on direct SPI reads (`0x00..0x0b` at 10 MHz):**
  - Internal sample update cadence is `~2.25 ms` (`accel_x` median `2258 µs`, `gyro_x` `~2250 µs`).
  - The SPI output shadow registers hold the previous sample until read; the first SPI read after a new sample becomes ready triggers the staging-to-output transfer **`~0..600 ns` after the first data byte (`XL`) clocks out** — right in the middle of clocking out the high byte (`XH`) MSB-first at 10 MHz.
  - Consequently, on a single 2-byte sysfs read (`sh5001_read_raw`):
    - Off byte boundaries, the first read returns a **1-sample-stale** value (`160/199` = `80.4%` on `accel_x`, `163/199` = `81.9%` on `gyro_x` at 100 Hz matched `prev_r2`).
    - Across any 256-LSB byte boundary (measured on `in_anglvel_x_raw` parked across `0x0000`/`0xFFFF` in the bench stand pose), **100% of sign crossings tear** (`18/18` at 10.8 kHz; `8/8` at 100 Hz). Because the register updates mid-byte while SPI shifts `XH` MSB-first, `0x00 ↔ 0xFF` crossings produce partial-bit high bytes (`0x07`, `0x0f`, `0x1f`, `0x3f`, `0x7f`, `0x80`, `0xc0`, `0xe0`, `0xf0`, `0xf8`, `0xfc`, plus `0x00`/`0xff` — spikes up to **`±32,517 LSB`**), and `0xFD ↔ 0xFE` (`-512`) crossings produce `±256 LSB` tears.
  - On a 12-byte burst read (`sh5001_trigger_handler` starting at `0x00`): reading `0x00` (`ACC_XL`) flushes the 12-byte block; `gyro_x` (`0x06..0x07`, clocked `4.8 µs` later) is already settled (**`0/28` tears across 1,500 hrtimer frames at 200 Hz**), whereas `accel_x` (`0x00..0x01`, clocked at `0.8 µs`) still tears when crossing a byte boundary.
- **Driver fix (`drivers/iio/imu/sh5001.c`, `sh5001_read_stable_locked()`, `LLVM=1 W=1` 0 warnings):**
  - Replaced single `sh5001_read_bulk_locked()` calls in both `sh5001_read_raw()` and `sh5001_trigger_handler()` (under `data->lock`) with a bounded convergent read (`SH5001_MAX_READ_ATTEMPTS = 5`, zero sleeps): re-read until two consecutive transfers match via `memcmp(prev, buf, len) == 0` (typically 2–3 transfers, `~100 µs` vs `2250 µs` internal cadence).
  - Eliminates both partial-bit high-byte tears (`±256..±32517 LSB`), occasional low-byte bit tears, and 1-sample staleness.
- **Live silicon before/after validation (userspace convergent read on live `7.3.8-gcde57271e2cb`, `in_anglvel_x_raw` at `0x0000`/`0xFFFF` boundary, 200 Hz):**
  - Run 1 (`n = 1500`, `max_att = 4`): **before `15/1500` (`1.00%`, `min=-32513`, `max=+32512`) → after `0/1500` (`0.00%`, `min=-1`, `max=+8`)**; attempts `{2: 330, 3: 1030, 4: 140}`.
  - Run 2 (`n = 1200`, `max_att = 5`): **before `29/1200` (`2.42%`, `min=-32515`, `max=+32517`) → after `0/1200` (`0.00%`, `min=-3`, `max=+9`)**; attempts `{2: 276, 3: 788, 4: 131, 5: 5}`.
  - Combined (`n = 2700` at boundary): **`44/2700` (`1.63%`) → `0/2700` (`0.00%`)**.
  - `in_accel_x_raw` (`n = 1200`, off-boundary bench pose `med = -486`, `min = -510`, `max = -458`): `0/1200` before → `0/1200` after.
- **Compiled-in driver flash-verify on `7.3.8-g869b5569379d` (`2026-12-15`, commit `869b55693` incl. `fe38dcdb7`, `boot.img` SHA-256 `7415e29410f858899b089e7e80077dd503295ab8c93480aae384429797089858`, `#73` CLOSED):**
  - **Before (`7.3.8-gcde57271e2cb`, single-read `sh5001_read_raw`):** `44/2700` (`1.63%`) torn samples at `in_anglvel_x_raw` `0x0000`/`0xFFFF` crossings (`min=-32515`, `max=+32517`; `18/18` = `100%` of sign crossings tore at `10.8 kHz`, `8/8` = `100%` at `100 Hz`).
  - **After (`7.3.8-g869b5569379d`, compiled-in `sh5001_read_stable_locked()` in both `sh5001_read_raw()` and `sh5001_trigger_handler()`, bench stand pose with `in_anglvel_x_raw` parked on `0x0000`/`0xFFFF`):**
    - **Sysfs `in_anglvel_x_raw` @ `200 Hz` (`n = 2000`, `10.00 s`):** `min = -5`, `max = +6`, `med = 0.0`, `neg = 524`, `pos = 1476`, **`727` `0x0000`/`0xFFFF` crossings** → **`0/2000` (`0.00%`)** (`delta > 256 = 0`, `hi_0x07..0xfc = 0`).
    - **Sysfs `in_anglvel_x_raw` unthrottled (`n = 2000`, `0.55 s`, `3659.5 Hz`):** `min = -3`, `max = +5`, `med = +1.0`, `neg = 410`, `pos = 1590`, **`66` `0x0000`/`0xFFFF` crossings** → **`0/2000` (`0.00%`)** (`delta > 256 = 0`, `hi_0x07..0xfc = 0`).
    - **Combined sysfs `in_anglvel_x_raw` boundary:** **`0/4000` (`0.00%`)** across `793` sign crossings (before: `44/2700` = `1.63%`).
    - **Sysfs `in_accel_x_raw` @ `200 Hz` (`n = 1200`, `6.00 s`, bench pose off-boundary):** `min = -509`, `max = -467`, `med = -488.0` → **`0/1200` (`0.00%`)** (`delta > 256 = 0`, `hi_0x07..0xfc = 0`).
    - **Buffer `iio-trig-hrtimer` 12-byte burst @ `200 Hz` (`n = 2000`, `10.00 s`, `199.99 Hz`, `dt = 4.984..5.013 ms`, med `5.000 ms`):** `gyro_x` `min = -5`, `max = +6`, `med = +1.0`, `neg = 377`, `pos = 1623`, **`601` `0x0000`/`0xFFFF` crossings** → **`0/2000` (`0.00%`)** (`delta > 256 = 0`, `hi_0x07..0xfc = 0`); all 6 axes (`accel_x = -509..-465`, `accel_y = 3840..3888`, `accel_z = 1721..1785`, `gyro_x = -5..+6`, `gyro_y = -108..-98`, `gyro_z = -24..-18`) had **`0/2000`** `delta > 256` tears.
  - **Non-regression:** `in_accel_scale = 0.002394202`, `in_anglvel_scale = 0.001065264`, `in_mount_matrix = -1, 0, 0; 0, -1, 0; 0, 0, 1`; `iio-sensor-proxy` `HasAccelerometer = true`, `AccelerometerOrientation = "normal"`, `AccelerometerTilt = "tilted-up"`; `mmc5603` (`iio:device2`) `in_magn_offset = -524288`, `in_mount_matrix = 0, -1, 0; 1, 0, 0; 0, 0, 1`; `0` new `dmesg` errors (`sh5001` probe `rc=0` in `225,191 µs`).
