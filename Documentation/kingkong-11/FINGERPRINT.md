# Cubot KingKong 11 · Fingerprint Sensor Audit (`#37`)

> **Status:** Read-only repo-side audit from this unit's stock `vendor_boot_a.bin` FDT and `dtbo_a.bin` overlay. No flash writes, no reboots, no device state change.

## Stock Wiring

| Item | Stock source | Value |
|---|---|---|
| Controller | `vendor_boot_a` `spi1@11011000` | `reg = <0 0x11011000 ...>`, GIC SPI `460` (`0x1cc`), clocks `CLK_TOP_SPI_PARENT` / `CLK_TOP_SPI_SEL` / `CLK_PERAO_SPI1_BCLK`, `dtbo_a` fragment@2 sets `tee-only;` |
| SPI1 pins | `dtbo_a` fragment@3 (`fp_spi`) | GPIO65 `SPI1_CLK`, GPIO66 `SPI1_CSB`, GPIO67 `SPI1_MO`, GPIO68 `SPI1_MI` (all func 2: `0x4102..0x4402`) |
| Sensor node | `dtbo_a` fragment@2 (target `spi1`) | `fingerprint-spi@ { compatible = "mediatek,finger-spi"; reg = <0>; spi-max-frequency = 24000000; vfpldo-supply = <&mt6369_vfp>; fingerprint,touch-int-gpio = <&pio 15 GPIO_ACTIVE_LOW>; }` |
| Device node | `dtbo_a` fragment@3/4 (target `finger`) | `goodix_optical_G3S { oplus,fp-id = 0x00; vendor-chip = 0x0b; chip-name = "G_OPTICAL_G3S"; }` |
| Reset | fragment@4 | `fpreset-gpio = <&pio 157 GPIO_ACTIVE_LOW>` |
| Interrupt | fragment@4 | `fpint-gpio = <&pio 15>`, `interrupts = <EINT 15>` |
| Power | fragment@4 | `fppower-gpio = <&pio 12>` |
| Supply | fragment@2/4 | `vfpldo-supply = <&mt6369_vfp>` (MT6369 sub-PMIC `VFP` rail) |
| Driver hooks | fragment@4 | `focaltech_fp,use-regulator`, `focaltech_fp,use-pinctrl`, `focaltech_fp,read-chip` |
| Pinctrl | fragment@3 | `fp_spi_default`, `fp_miso_output_high/low`, `fp_reset_output_high/low`, `fp_int_default`, `finger_power_2v8_high/low` |

Stock Android runtime (`rom-meta`):

- `MTK_FINGER_KO = goodix_tee` (Trusted Execution Environment based driver).
- `/vendor/lib64/libgoodixhwfingerprint.so`, `/vendor/lib64/libvendor.goodix.hardware.biometrics.fingerprint@2.1.so`, `/vendor/bin/hw/android.hardware.biometrics.fingerprint@2.1-service`.
- `ro.vendor.build.fingerprint=CUBOT/KINGKONG_11_EEA/...`, `android.hardware.fingerprint.xml` present.

## Mainline Verdict

- Upstream `v7.3.8` has **no** `goodix_fp` / optical fingerprint driver and **no** generic fingerprint SPI framework (`drivers/input/fingerprint/` does not exist).
- **Exact blockers:**
  1. **TEE-owned SPI bus (`tee-only;`):** Stock `dtbo_a` fragment@2 explicitly marks `spi1` as `tee-only` and fragment@0 reserves `16 MiB` `trustkernel,shared_mem` (`tkcore`, driven by `tkcore_drv.ko`). The SPI1 bus is mediated/protected for TrustKernel secure world (DevAPC / TEE isolation).
  2. **Closed-source Goodix optical G3S TA (`goodix_tee`):** Optical sensor initialization, dark/bright calibration, template enrollment, and cryptographic matching live inside the signed vendor TA paired with `libgoodixhwfingerprint.so` and `android.hardware.biometrics.fingerprint@2.1-service`.
  3. **Vendor-only DT/kernel ABI:** Stock DT properties (`mediatek,finger-spi`, `focaltech_fp,*`, `oplus,fp-id`) have no upstream binding or driver.
- Even if SPI1 is unlocked in non-secure world for raw `spidev` reads, it yields no enrolled-template matching and no Linux `fprintd` / `libfprint` biometric authentication without a full open driver and calibration flow for the Goodix G3S optical ASIC.

**Conclusion:** 🔴 blocked on vendor TEE/TA (`goodix_tee` + `tkcore`, `tee-only` SPI1) — **not mainline-feasible without the vendor TA**. Repo-side value is limited to defining `spi1` in `mt6855.dtsi` and documenting the board wiring (kept `status = "disabled"`) so the controller is ready for other MT6855 boards or future upstream work.

## Our Tree Today

- `arch/arm64/boot/dts/mediatek/mt6855.dtsi`: `spi1: spi@11011000` (`mediatek,mt6983-spi`, `mediatek,mt6855-spi`, GIC SPI `460`, `CLK_PERAO_SPI1_BCLK`, `status = "disabled"`).
- `arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts`: `spi1_pins` (GPIO65..68 func 2) and disabled `&spi1` / `fingerprint@0` placeholder documenting GPIO15 (IRQ) and GPIO157 (reset), kept `status = "disabled"` to avoid contending with secure-world `tee-only` ownership.
- `CONFIG_INPUT_FINGERPRINT` does not exist in this tree; nothing to configure in `omnipha_mt6855_defconfig`.

## Next Steps (see `#37`)

1. Repo-side done: `spi1` added to `mt6855.dtsi`, `spi1_pins` + disabled `fingerprint@0` added to board DTS, mainline verdict & blockers documented here.
2. Optional post-soak read-only check (non-destructive, no TEE bypass or secure-world tampering): verify `mt6369_vfp` / SPI1 clock gate state from Linux.
3. Keep the verdict **🔴 blocked on vendor TA** unless an open upstream Goodix G3S optical driver appears.
