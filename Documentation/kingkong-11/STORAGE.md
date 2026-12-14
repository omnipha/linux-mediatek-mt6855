# Cubot KingKong 11 · Storage (UFS 3.1 + microSD / MSDC1, `#35`)

> **Status:** UFS 3.1 (256 GB, 6 LUNs) is live and verified (`ufshcd-mtk` `rc=0`, rootfs `ext4 rw`). microSD (`mmc1` / MSDC1): mainline DTS wired and `mt6369_vmch`/`mt6369_vmc` supply rails + `MSDC1` pinmux verified live on `7.3.8-gff47de154272` (2026-12-14), but stock `11240000.mmc` (`mediatek,common-mmc-v2`) stays UNBOUND on stock FDT and no microSD card is inserted (`#35` reopened, `#48`).

## Stock Wiring (`vendor_boot_a` FDT + `mtk-mmc.ko`)

Verified from the archived stock `vendor_boot_a.bin` FDT (`mmc@11240000`) and stock `mtk-mmc.ko`:

| Property | Stock value | Notes |
|---|---|---|
| Controller | `mmc@11240000` (`host-index = 1`) | Base `0x11240000` (`0x1000`), top base `0x11c00000` (`0x1000`), GIC SPI `388` (`0x184`) |
| Compatible | `"mediatek,common-mmc-v2"` | Stock `mtk-mmc.ko` binds `common_v2_compat` |
| Clocks | `source` (`<&topckgen 21>`, `msdc30_1_sel` 200 MHz), `hclk` (`<&pericfg_ao 24>`), `source_cg` (`<&pericfg_ao 23>`) | `CLK_TOP_MSDC30_1_SEL`, `CLK_PERAO_MSDC1_HCLK`, `CLK_PERAO_MSDC1` |
| Pinmux (`mmc1default` / `mmc1@0`) | GPIO82 (`MSDC1_CLK`, func 1, `drive-strength = <3>`, pull-down `R1R0=10`), GPIO83..87 (`MSDC1_CMD`, `MSDC1_DAT0..3`, func 1, `input-enable`, `drive-strength = <3>`, pull-up `R1R0=01`) | Identical in `default` and `state_uhs` |
| Card detect | `cd-gpios = <&pio 14 ...>` | Stock FDT sets flag `0` (`GPIO_ACTIVE_HIGH`), board DTS wires `GPIO_ACTIVE_LOW` per `#35` — verify actual tray switch polarity post-soak |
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

## Live Read-Only Probe (`2026-12-14`, `7.3.8-gff47de154272`, `#35` Reopened)

Measured on Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-gff47de154272` (running stock `vendor_boot_a` + `dtbo_a` FDT):

- Live DT `/soc/mmc@11240000`: `status = "okay"`, `compatible = "mediatek,common-mmc-v2"`, `bus-width = 4`, `max-frequency = 200000000`, `cap-sd-highspeed`, `sd-uhs-sdr12/25/50/104/ddr50`, `no-mmc`, `no-sdio`, `cd-gpios = <&pio 14 0>` (no `cd-inverted`), `vmmc-supply` -> `second_pmic@5/regulators/VMCH`, `vqmmc-supply` -> `second_pmic@5/regulators/VMC`.
- Live `pinctrl_paris`: `GPIO82..87` already muxed mode `1` (`MSDC1_CLK/CMD/DAT0..3`); `GPIO14` (CD) mode `0`, input HIGH (`in=1`).
- Live supplies (`/sys/kernel/debug/regulator/regulator_summary`): `mt6369_vmch` (`3000 mV`, disabled, `1200..3500 mV`) and `mt6369_vmc` (`1800 mV`, disabled, `1200..3500 mV`).
- Binding gap: `11240000.mmc` is **UNBOUND** (`/sys/class/mmc_host/` empty, no `/dev/mmcblk*`) because `CONFIG_MMC_MTK=y` (`mtk-sd.c`) does not match stock compatible `"mediatek,common-mmc-v2"`. No microSD card inserted on bench.
- **Remaining gap:** bind `11240000.mmc` on live device (`#35`, `#48`), confirm CD GPIO14 polarity with a physical microSD card, and verify `/dev/mmcblk0p1` mount + R/W + hot-plug.
