# Cubot KingKong 11 · Fingerprint Sensor Audit (`#37`)

> **Status:** Read-only repo-side audit from this unit's stock `vendor_boot_a.bin` FDT and `dtbo_a.bin` overlay. No flash writes, no reboots, no device state change.

## Stock Wiring

| Item | Stock source | Value |
|---|---|---|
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
- The sensor is bound to a vendor TEE application (`goodix_tee`); the secure-world side of the authentication flow is closed-source, and the DT bindings (`mediatek,finger-spi`, `focaltech_*`) are vendor-only.
- Enumerating the sensor over SPI1 and reading a raw image is technically possible with `spidev`, but it yields no enrolled-template matching and no `fingerprintd` integration without the vendor TA.

**Conclusion:** 🔴 blocked on vendor TA — not mainline-feasible. Repo-side value is limited to enabling `spi1` in the SoC DTS and documenting the wiring so the node can be reused by other boards or a future upstream driver.

## Our Tree Today

- `arch/arm64/boot/dts/mediatek/mt6855.dtsi` has **no `spi1` node** (only `spi2`/`spi3`).
- Board DTS has no fingerprint node, no `fppower`/`fpint`/`fpreset` GPIO usage, no `mt6369_vfp` regulator.
- `CONFIG_INPUT_FINGERPRINT` does not exist in this tree; nothing to configure.

## Next Steps (see `#37`)

1. Add `spi1` to `mt6855.dtsi` (`mediatek,mt6983-spi`, `mediatek,mt6855-spi`, GIC SPI for `0x11011000`) with the 8 pinctrl states from stock fragment@3.
2. Post-soak read-only probe: SPI1 transfer test via `spidev`, read `mt6369_vfp` state.
3. Keep the verdict "blocked on vendor TA" unless an upstream driver appears.
