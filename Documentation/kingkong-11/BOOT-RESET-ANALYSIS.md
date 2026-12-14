# Cubot KingKong 11 (`kingkong-11`, MT6855) — `0ce64c879` Boot-Reset Root Cause Analysis

- **Unit:** Cubot KingKong 11 (`KINGKONG_11`, MT6855 / Dimensity 7025, 256 GB UFS)
- **Tested kernel:** `7.3.8-g0ce64c879855` (commit `0ce64c879`, `boot.img` SHA-256 `e66a07942df1ecaa97b0ad916147c701df4faebfe7bc86d9cce10a33e6ef8733`)
- **Last-known-good baseline:** `7.3.8-g4906f547ef70` (`boot_a` SHA-256 `db07f4e9f757848615b496b3d5c18bed7e1e0d0d021da0704a1710e9de192a5a`)
- **Measured:** 2026-12-14 (6/6 identical reproductions across `journalctl` boots `-8..-5`, `-2`, `-1`; full USB CDC-ACM serial capture + rolled-back `journalctl` harvest)

## Executive Summary

The ~30 s hard reset on `7.3.8-g0ce64c879855` is **not** a watchdog bite and **not** a Chipone touch SRAM failure. It is a deterministic **two-stage CONNSYS Wi-Fi bring-up crash** caused by a partial SPMI PMIC regulator/CONNSYS handoff after `mtk-spmi-pmic` and `mt6363-regulator` began binding on the stock `vendor_boot_a` DTB:

1. **Root cause (trigger):** `mtk-spmi-pmic` populated the stock DT child `pmic@4/mt6363-consys` (`compatible = "mediatek,mt6363-consys"`), and `mt6363-regulator` bound the stock `VRFIO18` node (`regulator-name = "mt6363_vrfio18"`). When out-of-tree `wmt_drv` loaded, `consys_pmic_mt6363_probe()` succeeded (`g_regmap_mt6363 != NULL`, `reg_VCN18 != NULL`), causing `consys_hw_vcn18_ctrl()` to take its `if (reg_VCN18)` branch and **skip the entire MT6855 raw-SPMI fallback `else` block** that enables **MT6685 CONCK (`0x1c92`) + MT6369 `VCN33_2_VOSEL` (`0x1db5: 0x0d -> 0x09`) + MT6369 `VCN33_1` (`0x1c3f`) + MT6369 `VCN33_2` (`0x1c4d`) + PMIC RC6/7/8/9 init**. Because the kernel has no `mt6369-regulator` driver and `wmt_drv` has no `mt6369-consys` driver (`consys_hw_vcn33_primary_rc_mode_enable()` only checks `mt6368`/`mt6377` and fails with `regmap is NULL`), the MT6631 A-die RF rails (`VCN33_1`/`VCN33_2`) remained powered OFF. As soon as WMT issued `start RF calibration data` (`~15.46 s`), CONNSYS firmware asserted (`<ASSERT> , rc=*, id=0x1 BT  , isr=0x0, irq=0x9, swid=0x6721, lr=0xF017D5AA`).
2. **Fatal escalation (hard reset):** `wmt_ctrl_rx` waited `2000 ms` (`RX waiting [2016..2040] ms`) for the RF calibration reply, timed out, and called `wmt_lib_cmd_pre_rx_timeout_dump()` -> `dump_peri_bus_log+0xa8/0x3c4 [wmt_drv]`. Writing to `PERI_PAR_AO_BUS` (`0x11037000`) / `DEBUG0_DATA_EXCHANGE` (`0x0D0A0000`) raised an unrecoverable **Asynchronous SError Interrupt** (`code 0x00000000be000411` / `0x00000000be000011`) -> `Kernel panic - not syncing: Asynchronous SError Interrupt`. With `panic=10` on the command line, USB gadget TX froze at panic (`~17.5 s` kernel time / `+14.0 s` after gadget attach) and the SoC hard-reset exactly `10.0 s` later (`+25.020 s` after gadget attach -> `/dev/ttyACM0` EOF).
3. **Latent secondary bug discovered during analysis (`t + 30 s` rail drop):** Even after preventing `mt6363-consys` from binding, `mt6363-regulator` registers `VRFIO18` and `VCN13` with `always_on = 0` because neither has `regulator-always-on` in the stock DT and both are OFF in hardware at `12.83 s` when `mt6363-regulator` probes. Once `wmt_drv` enables `VRFIO18` (`0x1bcd`) via raw SPMI at `~15 s` (`rdev->use_count == 0`), Linux's `regulator_init_complete_work_function()` (`regulator_late_cleanup()`, 30 s after `late_initcall_sync`) would see `VRFIO18` enabled with `use_count == 0` and disable it underneath live Wi-Fi.

## Measured Timeline (`7.3.8-g0ce64c879855`, 2026-12-14)

Captured simultaneously via host timestamped CDC-ACM capture (gadget symlink `usb-Omnipha_KingKong_11__MT6855__mt6855-bringup-if02`) and persistent `journalctl -b -2` / `journalctl -b -1` harvested after Preloader rollback to `7.3.8-g4906f547ef70`:

| Host `+t` (post-attach) | Kernel `t` | Event |
|---|---|---|
| `+0.000 s` | `~2.5 s` | USB gadget `ttyGS0` attaches (`PHASE 2 ATTACHED`) |
| `+10.070 s` | `12.660 s` | `spmi-mtk 1c804000.spmi` probes (`0`); `mt6685` (`0-09`, `CID=0x2800`) binds |
| `+10.104 s` | `12.691 s` | `mt6375-battery` (`DEV_INFO=0x72`, `VBAT=4360 mV`, `93%`) & `mt6375-tcpc` (`irq 22`) probe cleanly |
| `+10.203 s` | `12.793 s` | `mt6363` (`0-04`, `CID=0x6340`), `mt6363-auxadc`, `mt6363-keys` (`input0`), `mt6369` (`0-05`, `CID=0x6921`) bind |
| `+10.262 s` | `12.830 s` | `mt6363-regulator` probes cleanly (`0` after `23565 µs`); `mt6685-rtc` registers `rtc0` |
| `+10.265 s` | `12.857 s` | `ufshcd-mtk 112b0000.ufshci` probes cleanly (UFS `VEMC` `-517` fixed!); `sdc` attaches |
| `+11.155 s` | `13.738 s` | `EXT4-fs (sdc66)` mounted `rw`; `switch_root` -> `systemd` starts |
| `+12.185 s` | `14.758 s` | `wmt_drv` loads -> **`consys_pmic_mt6363_probe: get regmap_mt6363 success!!`** (`1c804000.spmi:pmic@4:mt6363-consys` and `mt6685_consys` bind) |
| `+12.513 s` | `15.093 s` | `consys_hw_vcn18_ctrl()` takes `if (reg_VCN18)` -> **skips `mt6855_spmi_*` fallback**; `consys_hw_vcn33_primary_rc_mode_enable: failed due to regmap is NULL.` |
| `+12.913 s` | `15.459 s` | `wmt_core_init_script_retry: start RF calibration data tx done (iRet=0)` |
| `+13.3 s` | `~15.85 s` | **`[STP] set f/w assert (1)`** — `<ASSERT> , rc=*, id=0x1 BT  , isr=0x0, irq=0x9, swid=0x6721, lr=0xF017D5AA, asr_t=12042` |
| `+13.9–14.0 s` | `16.47–16.59 s` | `kingkong-11-watchdog` arms `60 s` timeout; GPU `mt6855-mfg-pwr` + `pvrsrvkm` probe cleanly; `chipone-icnl9922c` uploads `72816 B` SRAM (`crc32=0xdd24d47e`) and brings `IRQ 37` online cleanly |
| `~+15.0 s` | `~17.5 s` | `wmt_ctrl_rx: RX waiting [2016] ms` -> `wmt_lib_cmd_pre_rx_timeout_dump` -> **`SError Interrupt on CPU7, code 0x00000000be000411`** in `dump_peri_bus_log+0xa8/0x3c4 [wmt_drv]` -> **`Kernel panic - not syncing: Asynchronous SError Interrupt`** (USB gadget TX halts) |
| `+25.020 s` | `~27.5 s` | `panic=10` expires (10.0 s after panic) -> SoC hard reset -> `/dev/ttyACM0` EOF |

## Exact Captured Log Evidence

### 1. LKG `7.3.8-g4906f547ef70` (`journalctl -b 0 -k`, working)

On LKG, `spmi-mtk` / `mtk-spmi-pmic` / `mt6363-regulator` were not bound, so `mt6363-consys` never probed, `reg_VCN18` was `NULL`, and `wmt_drv` ran the MT6855 SPMI fallback enabling MT6685 CONCK + MT6363 `VRFIO18` + MT6369 `VCN33_1`/`VCN33_2`:

```text
kernel: [WMT-CONSYS-HW][I]mt6855_spmi_ldo_ctrl:[SPMI] VRFIO18 (sid=4 reg=0x1bcd) en=1: 0x00 -> 0x01 (rb=0x01)
kernel: [WMT-CONSYS-HW][I]mt6855_spmi_ldo_ctrl:[SPMI] VRFIO18 (sid=4 reg=0x1bcd) en=0: 0x01 -> 0x00 (rb=0x00)
kernel: [WMT-CONSYS-HW][I]mt6855_spmi_mt6685_conck_ctrl:[SPMI] MT6685 BBCK2=0x31 RFCK1B=0x01; VCN33_2_VOSEL(0x1db5):0x0d->0x09
kernel: [WMT-CONSYS-HW][I]mt6855_spmi_ldo_ctrl:[SPMI] VRFIO18 (sid=4 reg=0x1bcd) en=1: 0x00 -> 0x01 (rb=0x01)
kernel: [WMT-CONSYS-HW][I]mt6855_spmi_ldo_ctrl:[SPMI] VCN33_1 (sid=5 reg=0x1c3f) en=1: 0x00 -> 0x01 (rb=0x01)
kernel: [WMT-CONSYS-HW][I]mt6855_spmi_ldo_ctrl:[SPMI] VCN33_2 (sid=5 reg=0x1c4d) en=1: 0x00 -> 0x01 (rb=0x01)
kernel: [WMT-CONSYS-HW][I]consys_hw_vcn33_primary_rc_mode_enable:failed due to regmap is NULL.
kernel: [WMT-IC][I]mtk_wcn_soc_do_calibration:Calibration start
kernel: [WMT-CORE][I]wmt_core_init_script_retry:WMT-CORE: init_script [0/1] start RF calibration data tx done (iRet=0)
kernel: [WMT-CORE][I]wmt_core_init_script_retry:WMT-CORE: init_script [0/1] start RF calibration data rx done (iRet=0)
kernel: [WMT-IC][I]mtk_wcn_soc_do_calibration:Calibration end
```

### 2. Failing `7.3.8-g0ce64c879855` (`journalctl -b -2` + CDC-ACM capture)

On `0ce64c879`, `mt6363-consys` bound and resolved `mt6363_vrfio18`, skipping `mt6855_spmi_mt6685_conck_ctrl`, `VCN33_1`, `VCN33_2`, and `mt6855_spmi_pmic_rc_init`:

```text
[12.792805] mtk-spmi-pmic 0-04: mt6363 (USID 0x4): SPMI bound, CID=0x6340
[12.811991] mtk-spmi-pmic 0-05: mt6369 (USID 0x5): SPMI bound, CID=0x6921
[12.830440] probe of mt6363-regulator with driver mt6363-regulator returned 0 after 23565 usecs
[14.757744] [WMT-CONSYS-HW][I]consys_pmic_mt6363_probe:get regmap_mt6363 success!!
[14.757899] probe of 1c804000.spmi:pmic@4:mt6363-consys with driver mt6363-consys returned 0 after 213 usecs
[14.785435] probe of 1c804000.spmi:mt6685_mfd:mt6685_consys with driver mt6685-consys returned 0 after 68 usecs
[15.093391] [WMT-CONSYS-HW][I]consys_hw_vcn33_primary_rc_mode_enable:failed due to regmap is NULL.
[15.458902] [WMT-IC][I]mtk_wcn_soc_do_calibration:Calibration start
[15.458911] [WMT-CORE][I]wmt_core_init_script_retry:WMT-CORE: init_script [0/1] start RF calibration data tx done (iRet=0)
kernel: [STP] mtk_wcn_stp_coredump_start_ctrl:[I] set f/w assert (1)
kernel: [STP] stp_trace32_dump:[I] [len=88][type=5]<ASSERT> , rc=*, id=0x1 BT  , isr=0x0, irq=0x9, swid=0x6721, lr=0xF017D5AA, asr_t=12042
kernel: chipone-icnl9922c spi3.0: downloaded & verified 72816 bytes to SRAM (crc32=0xdd24d47e, base=0x2bff0)
kernel: chipone-icnl9922c spi3.0: ICNL9922C online: fw_id=0x9965 fw_ver=0x0000 (1080x2400, 10 slots)
kernel: chipone-icnl9922c spi3.0: ICNL9922C IRQ 37 active
kernel: [HIF-SDIO][E]wmt_dev_rx_timeout(431):gRxCount != 0 (-1), reset it!
kernel: [HIF-SDIO][I]wmt_ctrl_rx:RX waiting [2016] ms ===========
kernel: [HIF-SDIO][I]wmt_lib_cmd_pre_rx_timeout_dump:========================
kernel: SError Interrupt on CPU7, code 0x00000000be000411 -- SError
kernel: CPU: 7 UID: 0 PID: 518 Comm: mtk_wmtd Tainted: G   M    W  O        7.3.8-g0ce64c879855 #1 PREEMPT
kernel: pc : dump_peri_bus_log+0xa8/0x3c4 [wmt_drv]
kernel: lr : dump_peri_bus_log+0x70/0x3c4 [wmt_drv]
kernel: x2 : 000000000d0a1000 x1 : ffff0003e9b93778 x0 : ffff0000c4f14900
kernel: Kernel panic - not syncing: Asynchronous SError Interrupt
```

## Ruled-Out Hypotheses

- **Watchdog bite:** Ruled out. `kingkong-11-watchdog` armed a `60 s` timeout at `~16 s`, and the kernel panicked `~1.5 s` later on `SError` before resetting via `panic=10`.
- **Chipone `ICNL9922C` touch SRAM write failure:** Ruled out. In 4/6 failing boots (`-7`, `-5`, `-2`, `-1`), `chipone-icnl9922c` completed SRAM download (`72816 B`, `crc32=0xdd24d47e`) and registered `IRQ 37` cleanly before the `wmt_drv` SError panic occurred; in the other 2/6 boots (`-8`, `-6`), the `wmt_drv` SError interrupted touch probe mid-transfer.
- **UFS regulator deferral (`#26`):** Fixed by `0ce64c879`. `mt6363-regulator` probed cleanly in `23565 µs` and `ufshcd-mtk` mounted `/dev/sdc66` `rw` on every boot.
- **ramoops / pstore:** `/sys/fs/pstore` was empty after Preloader/Antumbra rollback (normal for DA2 download/reset), while persistent `journald` captured the full pre-panic and panic records in boots `-2` and `-1`.

## Candidate Fix (In-Tree, Smallest Evidence-Backed Change)

1. **`drivers/mfd/mtk-spmi-pmic.c`:** Populate available DT child nodes explicitly while skipping `mediatek,mt6363-consys`, `mediatek,mt6369-consys`, and `mediatek,mt6685-consys` until MT6369 regulator + full CONNSYS PMIC/clock bindings are implemented. Keeps `mt6363-auxadc`, `mt6363-keys`, `mt6363-regulator` (UFS `VEMC`), and `mt6685-rtc` fully active while keeping `wmt_drv` on its proven MT6855 full-rail SPMI bring-up path (`MT6685 CONCK` + `VRFIO18` + `MT6369 VCN33_1/VCN33_2` + `RC6/7/8/9`).
2. **`drivers/regulator/mt6363-regulator.c`:** When probing against the stock `vendor_boot` DTB (`!dev->of_node`), skip registering `MT6363_ID_VRFIO18` and `MT6363_ID_VCN13` (zero non-CONNSYS `-supply` references in the stock DT). This prevents `regulator_init_complete_work_function()` (`regulator_late_cleanup()`, 30 s post-boot) from disabling `VRFIO18` underneath live MT6631 Wi-Fi when `wmt_drv` enables `VRFIO18` via SPMI.
3. **Defense-in-depth follow-up (out-of-tree `wmt_drv`):** `dump_peri_bus_log()` in `wmt_drv` (`mt6835.c:3329`) accesses `0x0D0A0000` (`DEBUG0_DATA_EXCHANGE`) and triggers an Asynchronous SError on MT6855 whenever a WMT RX timeout occurs. Guarding or stubbing `dump_peri_bus_log()` during `scripts/build-mt6855-wifi.sh` staging is recommended as a follow-up so any future CONNSYS timeout degrades gracefully instead of panicking the kernel.

## Fix Verification on Silicon (`2026-12-14`, `93fd2c380` / `7.3.8-g93fd2c380f7a-dirty`)

- **Final verified status:** **FIXED & SURVIVED** (extended continuous uptime **`>= 1087 s`** / `18 min` on `boot_id f9c3cdc7-bb2c-4b0e-a474-b316a3d08ce3`, `systemd` `running` with `0` failed units).
- **Fix applied:** Commit `93fd2c380` (`drivers/mfd/mtk-spmi-pmic.c` skips `mediatek,mt6363-consys`, `mediatek,mt6369-consys`, `mediatek,mt6685-consys`; `drivers/regulator/mt6363-regulator.c` skips `MT6363_ID_VRFIO18` and `MT6363_ID_VCN13` on stock `vendor_boot_a` DT).
- **Flashed once to `boot_a` (`/dev/sdc30`):** `boot.img` SHA-256 `874ab6907b7cd865568bc9e8fc85ec39a1ad163fb019183e2d91e13a86403fdd` via `kingkong-11-kernel-update` (readback-verified; rollback image preserved at `db07f4e9f757848615b496b3d5c18bed7e1e0d0d021da0704a1710e9de192a5a`; timestamped `/dev/ttyACM0` serial capture active across reboot and `> 150 s` post-login).
- **Measured gates passed (5/5):**
  1. **Boot survival & CONNSYS RF calibration:** Continuous uptime verified `>= 276.9 s` -> `>= 480 s` -> **`>= 1087.5 s`** (`0` `[STP] <ASSERT>`, `0` `SError`, `0` `dump_peri_bus_log`, `0` `panic=10` resets); `wmt_drv` ran its MT6855 SPMI fallback (`MT6685 BBCK2=0x31 RFCK1B=0x01`, `VRFIO18` `0x1bcd`, `VCN33_1` `0x1c3f`, `VCN33_2` `0x1c4d`) and completed RF calibration cleanly (`Calibration start` -> `Calibration end`, `Backup success`).
  2. **Storage & init:** `ufshcd-mtk` probed cleanly (`0`, `86563 µs`, UFS `VEMC`/`VUFS12`/`VUFS18` satisfied by `mt6363-regulator`), `/dev/sdc66` mounted `ext4 rw`, `systemd` reached `running` (`0` failed units).
  3. **Connectivity:** Key-only SSH verified live over both `wlan0` and USB gadget `usb0`.
  4. **PMIC deferral & `regulator_late_cleanup()` safety:** `mtk-spmi-pmic` skipped `mt6363-consys`, `mt6369-consys`, and `mt6685_consys`; `mt6363-regulator` probed cleanly (`0`, `23338 µs`) exposing 33 rails while leaving `VRFIO18`/`VCN13` unbound; `regulator_init_complete` disabled zero active rails across `t + 30 s` and beyond (`1087 s`).
  5. **Display, GPU & watchdog:** `deck.service` `active (running)` on VT7 (`NRestarts=0`, `wayland-0` live), PVR `HWR Event Count: 0`, `watchdog0` armed (`60 s`, `bootstatus=0`), backlight + `ICNL9922C` touch active.
- **Follow-up (`#45`):** `mt6369-regulator` driver and 18-rail DT map landed repo-side in commit `bfd389102` (0 warnings) with `pmic@5/regulators` kept `status = "disabled"` and stock-DT auto-spawn omitted so `VCN33_1`/`VCN33_2` remain safe from `regulator_late_cleanup()` until full CONNSYS PMIC handoff.
