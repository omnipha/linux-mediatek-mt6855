# Cubot KingKong 11 · Storage (UFS 3.1 + microSD / MSDC1, `#35`)

> **Status:** UFS 3.1 (256 GB, 6 LUNs) is live and verified (`ufshcd-mtk` `rc=0`, rootfs `ext4 rw`). microSD (`mmc1` / MSDC1): **live at UHS-I SDR104 (`200 MHz`, 4-bit, `1.80 V` signaling) on `7.3.8-g41d57ff2d1a8` (`41d57ff2d`, 2026-12-15)** after fixing `cd-gpios` `GPIO14` polarity to `GPIO_ACTIVE_HIGH` (matching stock FDT and `MT6369_LDO_VMCH_EINT=0x04`); `/dev/mmcblk0` (`SA16G`, `14.4 GiB`, `/dev/mmcblk0p1`) mount, `mkfs.vfat`, `mkfs.ext4`, 128 MiB cold-cache R/W integrity (`10.8 MB/s` write / `76.9 MB/s` read), and controller unbind/rebind re-enumeration all pass (`0` errors). `#35` stays OPEN only for physical tray eject/re-insert CD hot-plug transition (`GPIO14` `hi -> lo -> hi` IRQ).

## Stock Wiring (`vendor_boot_a` FDT + `mtk-mmc.ko`)

Verified from the archived stock `vendor_boot_a.bin` FDT (`mmc@11240000`) and stock `mtk-mmc.ko`:

| Property | Stock value | Notes |
|---|---|---|
| Controller | `mmc@11240000` (`host-index = 1`) | Base `0x11240000` (`0x1000`), top base `0x11c00000` (`0x1000`), GIC SPI `388` (`0x184`) |
| Compatible | `"mediatek,common-mmc-v2"` | Stock `mtk-mmc.ko` binds `common_v2_compat` |
| Clocks | `source` (`<&topckgen 21>`, `msdc30_1_sel` 200 MHz), `hclk` (`<&pericfg_ao 24>`), `source_cg` (`<&pericfg_ao 23>`) | `CLK_TOP_MSDC30_1_SEL`, `CLK_PERAO_MSDC1_HCLK`, `CLK_PERAO_MSDC1` |
| Pinmux (`mmc1default` / `mmc1@0`) | GPIO82 (`MSDC1_CLK`, func 1, `drive-strength = <3>`, pull-down `R1R0=10`), GPIO83..87 (`MSDC1_CMD`, `MSDC1_DAT0..3`, func 1, `input-enable`, `drive-strength = <3>`, pull-up `R1R0=01`) | Identical in `default` and `state_uhs` |
| Card detect | `cd-gpios = <&pio 14 GPIO_ACTIVE_HIGH>` | Stock FDT (`vendor_boot_a` & `beryl`) sets flag `0` (`GPIO_ACTIVE_HIGH`, no `cd-inverted`); hardware `MT6369_LDO_VMCH_EINT` (`0x1ca3`) = `0x04` (`EINT_HIGH`). Fixed from `GPIO_ACTIVE_LOW` in `41d57ff2d` after live physical card verification (`GPIO14` reads `in hi` with tray+card inserted). |
| Bus capabilities | `bus-width = <4>`, `max-frequency = <200000000>`, `cap-sd-highspeed`, `no-mmc`, `no-sdio` (removable, no `non-removable`) | Stock also lists `sd-uhs-sdr12/25/50/104` and `sd-uhs-ddr50` (UHS deferred until `vqmmc` 3.3→1.8 V switching is available) |
| Supplies | `vmmc-supply = <&mt6369_vmch>`, `vqmmc-supply = <&mt6369_vmc>` | MT6369 sub-PMIC (SPMI USID 5); **LIVE** in Stage A `mt6369-regulator` (`#45`: `vmch` `3000 mV`, `vmc` `1800 mV`) |

## Driver Compat Audit (`mtk-sd.c` vs Stock `mtk-mmc.ko`)

Comparing the 24-byte `struct mtk_mmc_compatible` tables in stock `mtk-mmc.ko` (`common_v2_compat` @ `.rodata+0x1f70` vs `mt8183_compat` @ `.rodata+0x1e38`) and disassembly of `msdc_set_mclk`:

| Field | Stock `mt8183_compat` | Stock `common_v2_compat` (MT6855) | Mainline `mt8183_compat` (`mtk-sd.c`) |
|---|---|---|---|
| `clk_div_bits` | `12` (`CKMOD_EXTRA` bit 20, `CKDIV_EXTRA` bit 8, mask `0xffc000ff`) | `12` (identical) | `12` |
| `recheck_sdio_irq` | `false` | `false` | `false` |
| `hs400_tune` | `false` | `false` | `false` |
| `pad_tune_reg` | `0xf0` (`MSDC_PAD_TUNE0`) | `0xf0` (`MSDC_PAD_TUNE0`) | `MSDC_PAD_TUNE0` (`0xf0`) |
| `needs_top_base` | `true` | `true` (`0x11c00000` 2nd `reg`) | `true` |
| `async_fifo` / `data_tune` / `busy_check` / `stop_clk_fix` / `enhance_rx` / `support_64g` | all `true` | all `true` | all `true` (`stop_dly_sel = 3`) |
| `use_internal_cd` | `false` | `false` | `false` |
| Downstream byte `+0xf` (`src_clk_cg` gate skip in `msdc_set_mclk`) | `1` (gate) | `0` (skip) | Not a mainline flag (mainline always gates `src_clk_cg`) |

Reference check against `beryl-mainline-linux` (same SoC, Xiaomi Redmi Note 14 5G): beryl's mainline `mt6855.dtsi` and `mt6855-xiaomi-beryl.dts` do not define or enable `mmc1`; beryl's archived stock DT uses the exact same `mmc@11240000` (`mediatek,common-mmc-v2`, `0x11240000` + `0x11c00000`, `clocks = <&topckgen 21>, <&pericfg_ao 24>, <&pericfg_ao 23>`).

**Verdict:** `mt8183_compat` matches MT6855 MSDC1's register layout and feature flags. Following upstream MediaTek precedent (`mt6893-mmc`, `mt8186-mmc`, `mt8188-mmc`, `mt8192-mmc`, `mt8195-mmc`, `mt8365-mmc` in `Documentation/devicetree/bindings/mmc/mtk-sd.yaml`), `mt6855.dtsi` keeps `compatible = "mediatek,mt6855-mmc", "mediatek,mt8183-mmc";` and binds directly to `mt8183_compat` without adding a duplicate entry to `msdc_of_ids[]` in `drivers/mmc/host/mtk-sd.c`.

## Live Host Binding Probe (`2026-12-14`, `7.3.8-g2ef2115ca73d`, `#48` Overlay Active, `#35` Partial)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g2ef2115ca73d` (`0be2afa6f` + `2ef2115ca`, `#48` boot-time DTBO overlay active):

- **Driver & host registration:** `mtk-msdc` bound `11240000.mmc` (`rc=0`, `36454 µs`, `Got CD GPIO`) and registered `/sys/class/mmc_host/mmc0`.
- **Card-detect GPIO (`GPIO14`):** `/sys/kernel/debug/gpio` reports `gpio-14 (|cd) in hi IRQ ACTIVE LOW`; with no card inserted, logical CD is absent and `/sys/kernel/debug/mmc0/ios` stays cleanly idle (`power mode: 0 (off)`, `clock: 0 Hz`, zero errors).
- **Pinmux (`pinctrl_paris`):** `GPIO82..87` muxed mode `1` (`MSDC1_CLK/CMD/DAT0..3`).
- **Regulator supplies (`regulator_summary`):** `mt6369_vmch` (`open=1, use=0`, consumer `11240000.mmc-vmmc`) and `mt6369_vmc` (`open=1, use=0`, consumer `11240000.mmc-vqmmc`).
- **Remaining gap (`#35` OPEN):** no microSD card is inserted on bench (`/dev/mmcblk*` absent); physical card insertion, `/dev/mmcblk0p1` mount + R/W integrity check, and CD insert/remove polarity transition remain pending a physical microSD card.

## Live microSD Enumeration, Format & R/W Integrity Verification (`2026-12-15`, `7.3.8-g41d57ff2d1a8`, `#35` OPEN for physical tray hot-plug)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g41d57ff2d1a8` (`41d57ff2d`), with a physical 16 GB microSDHC card (`SA16G`, `manfid=0x000002`, `oemid=0x544d`, `14.4 GiB`) inserted in the tray:

- **CD polarity fix (`41d57ff2d`):**
  - Pre-flash on `7.3.8-gda4f8d1ad6cc` (`GPIO_ACTIVE_LOW`), `GPIO14` read `in hi` (`pin 14: 0001001111`, `din=1`), so `mmc_gpio_get_cd()` returned `0` (absent) and kept `mmc0` powered off.
  - Matching stock `vendor_boot_a` FDT (`cd-gpios = <&pio 14 0>`) and live PMIC register `MT6369_LDO_VMCH_EINT` (`0x1ca3=0x04`, `EINT_HIGH`), switched `cd-gpios` to `GPIO_ACTIVE_HIGH` in both `drivers/soc/mediatek/mt6855-cubot-kingkong-11-overlay.dtso` and `arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts`.
- **Cold-boot UHS-I SDR104 enumeration:**
  - `mtk-msdc 11240000.mmc: Got CD GPIO` (`rc=0`, `57,472 µs`), `mmc0: Host Software Queue enabled`, `mmc0: new UHS-I speed SDR104 SDHC card at address 1234`, `mmcblk0: mmc0:1234 SA16G 14.4 GiB`, `mmcblk0: p1` (`probe returned 0 after 19,798 µs`).
  - `/sys/kernel/debug/mmc0/ios`: `clock = 200000000 Hz` (`actual = 200000000 Hz`), `bus width = 4 bits`, `timing spec = 6 (sd uhs SDR104)`, `signal voltage = 1 (1.80 V)`, `power mode = 2 (on)`.
  - Regulators live: `mt6369_vmch` (`use=1`, `3500 mV`), `mt6369_vmc` (`use=1`, `1800 mV` after UHS 1.8 V voltage switch).
  - CD GPIO & IRQ: `gpio-14 (|cd) in hi IRQ`, IRQ `29` (`mt-eint 14 Edge 11240000.mmc cd`), IRQ `194` (`GICv3 420 Level 11240000.mmc`).
- **Full format & cold-cache R/W integrity (`0` MMC/DMA/CRC errors in `dmesg`):**
  - Installed `dosfstools` (`4.2-1.2+b1`) on rootfs for `mkfs.vfat`.
  - **`vfat` path:** `mkfs.vfat -F 32 -n KK11SD /dev/mmcblk0p1` → mounted `-t vfat` → wrote 16 MiB `/dev/urandom` (`conv=fsync`, `5.1 MB/s`) → `sync` + `drop_caches=3` → SHA-256 readback matched (`ab79cffa09df2997e7e5f39c194168497655d7da120596009c0bd58260a8ca6d`) → unmounted cleanly.
  - **`ext4` path (128 MiB cold-cache R/W):** `mkfs.ext4 -F -L KK11SD /dev/mmcblk0p1` (discarded all 3,781,376 4 KiB blocks cleanly) → mounted `-t ext4` → wrote 128 MiB random reference file (`conv=fsync`, **`10.8 MB/s`**) → `sync` + `drop_caches=3` → cold-cache readback (**`76.9 MB/s`**) + SHA-256 matched (`021488c162dcfef71f01e2666fd5a255b0cbef29cac79c37f0f40df337047aad`) → unmounted cleanly.
- **Controller unbind/rebind re-enumeration:** `11240000.mmc` unbind cleanly removed `mmc0: card 1234` (`/dev/mmcblk*` absent); rebind cleanly re-enumerated `/dev/mmcblk0` + `/dev/mmcblk0p1` at SDR104 `200 MHz` / `1.80 V` and re-mounted `ext4` cleanly (`0` errors).
- **Remaining physical step (`#35` kept OPEN):** Physical tray eject and re-insertion (`GPIO14` `in hi -> in lo -> in hi` edge IRQ on `mt-eint 14` with live card remove/re-insert) cannot be actuated remotely and remains pending an owner physical tray pull test.
