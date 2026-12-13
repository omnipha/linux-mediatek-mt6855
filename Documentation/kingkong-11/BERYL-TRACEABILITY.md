# Beryl Reference Traceability (`No-22-Github/beryl-mainline-linux`)

Source reference: `No-22-Github/beryl-mainline-linux`, commit `57ec1af` (Xiaomi Redmi Note 14 5G, codename `beryl`, MediaTek MT6855 / Dimensity 7025). Read-only reference clone; all changes landed directly in `omnipha/linux-mediatek-mt6855`.

Board-specific wiring does **not** transfer between Xiaomi `beryl` and Cubot KingKong 11 (`kingkong-11`, `mb017`); only SoC-wide register maps, drivers, and generic initramfs patterns are ported after cross-checking against the archived Cubot KingKong 11 stock `vendor_boot_a` DTB and `lk_a.bin`.

## Adopted into `omnipha/linux-mediatek-mt6855`

| Beryl source file / patch | Target in `linux-mediatek-mt6855` | Status / Notes |
| --- | --- | --- |
| `kernel/dts/mt6855.dtsi` | `arch/arm64/boot/dts/mediatek/mt6855.dtsi` | Verified against KK11 stock DTB: 6x A55 (`Aff1=0..5`) + 2x A78 (`Aff1=6..7`), GICv3 (`0x0c000000`/`0x0c040000`, `#interrupt-cells=3`), 13 MHz arch timer, PSCI 1.0 `smc`, oscillators (`clk32k`/`clk13m`/`clk26m`/`ulposc`), `topckgen`/`infracfg_ao`/`apmixedsys`/`pericfg_ao`/`vlpcfg_bus`/`vlp_cksys`, UART0/1, MUSB+T-PHY, `watchdog`+`reboot-mode`, `systimer`. |
| `kernel/dts/fragments/scpsys/dts.fragment` | `arch/arm64/boot/dts/mediatek/mt6855.dtsi` (`&scpsys`) | Added only the four safe MT6855 power-domain child nodes (`MM_INFRA=13`, `DISP=12`, `MFG1=16`, `MFG2=17`); `MD`/`CONN`/`UFS0` intentionally omitted. |
| `kernel/dts/fragments/cpufreq/dts.fragment` & `kernel/dts/fragments/thermal/dts.fragment` | `arch/arm64/boot/dts/mediatek/mt6855.dtsi` (`performance@11bc00`, `lvts@10315000`, `efuse@11c10000` calib cells) | Register addresses (`0x11bc10`/`0x11bd30`, `0x10315000`/`0x10316000`), SPI 218/219, and efuse calib offsets (`0x1d0/0x10`, `0x2f8/0x50`) verified 1:1 against KK11 stock DTB. Nodes kept `status = "disabled"` until drivers are ported. |
| `kernel/dts/fragments-wip/kms/dts.fragment` | `arch/arm64/boot/dts/mediatek/mt6855.dtsi` (`dispsys_config`, `disp_mutex0`, `disp_ovl0`, `disp_rdma0`, `disp_dsc_wrap0`, `disp_wdma0`) | SoC display block base addresses and GIC SPIs (`302`/`304`/`308`/`323`/`326`) verified 1:1 against KK11 stock DTB; kept `status = "disabled"` for Stage 2 native DRM bring-up. |
| `kernel/patches/0001-mt6855-beryl-mainline-7.4.patch` (subset) | `drivers/clk/mediatek/clk-mt6855-peri.c`, `drivers/usb/musb/mediatek.c`, `drivers/phy/mediatek/phy-mtk-tphy.c`, `drivers/video/fbdev/mtk-videolfb-simplefb.c` | Adapted for vanilla `v7.3.8`: `pericfg_ao` clock gates, `mediatek,mt6855-usb20` MUSB bulk clocks, `mediatek,mt6855-tphy` wake, and LK `atag,videolfb` -> `simplefb` bridge (verified live on KK11). |
| `kernel/patches/0022-phy-mipi-dsi-add-mt6855.patch` | `drivers/phy/mediatek/phy-mtk-mipi-dsi-mt6855.c` | Ported in `61ef633ea`; probed OK on KK11 (`11e50000.mipi_tx_config`, `93 usecs`). |
| `kernel/patches/0023-drm-mediatek-mt6855-dsi-lk-handover.patch` | `drivers/gpu/drm/mediatek/mtk_dsi.c` | Ported in `61ef633ea`; adds `mediatek,mt6855-dsi` + `mediatek,lk-handover` so LK-initialized DSI stays live without blanking. |
| `kernel/patches/0026`–`0031`, `0034`, `0037`, `0039` + `kernel/dts/fragments-wip/kms/dts.fragment` | `drivers/soc/mediatek/{mt6855-mmsys.h,mtk-mmsys.c,mtk-mmsys.h,mtk-mutex.c}`, `drivers/gpu/drm/mediatek/{mtk_drm_drv.c,mtk_drm_drv.h,mtk_crtc.c,mtk_ddp_comp.c,mtk_ddp_comp.h,mtk_disp_ovl.c,mtk_disp_rdma.c,mtk_disp_dsc_mt6855.c,mtk_disp_dsc_mt6855.h,mtk_dsi.c}`, `arch/arm64/boot/dts/mediatek/{mt6855.dtsi,mt6855-cubot-kingkong-11.dts}` | Ported in `7264ffab8` (issue `#10`, **compile-only, not yet tested on-device**). Added `[DDP_COMPONENT_DSC0] = MT6855_MUTEX_MOD_DISP_DSC_WRAP0` in `mtk-mutex.c`; wired to KK11's `panel-chipone-icnl9922c.c` (`540x12` DSC 1.1). Intentionally skipped `wip/0003-soc-mediatek-mmsys-mt6855-enable-disp-gates.patch` (writes CG_SET = gates clocks off). |
| `rootfs/initramfs/init` (USB CDC-ECM + `udhcpd` pattern) | `build-kingkong11.sh` (`/init.omnipha`) | Reused CDC-ECM (`0x1d6b:0x0104`, `usb0` `172.16.42.1/24`) + BusyBox `udhcpd` (`172.16.42.2..20`), combined with sister tree `linux-qualcomm-sm8350` composite `ecm + acm` + Dropbear SSH pattern for issue `#2`. |

## Deferred (SoC-wide, tracked for follow-up issues)

| Beryl patches | Scope | Follow-up |
| --- | --- | --- |
| `0002` / `0013` / `0019` (I2C MT6855), `0003` / `0020` (pinctrl MT6855), `0004`–`0006` (LVTS thermal + efuse), `0007`–`0010` (cpufreq-hw MT6855), `0011` (mtk-kpd), `0012` / `0021` (scpsys MT6855), `0017`–`0018` (MUSB role switch) | SoC peripheral drivers for later bring-up milestones (after issue `#2` USB-C SSH and issue `#9` UFSHCI). | Port selectively as each subsystem issue opens. |

## Rejected (Xiaomi `beryl` board-specific — do NOT port to `kingkong-11`)

| Beryl patches / files | Reason |
| --- | --- |
| `0024`, `0032`, `0033`, `0035`, `0036`, `0038` (`xiaomi,o17-38-0c-0a` OLED panel) | Xiaomi Redmi Note 14 5G panel; KingKong 11 uses Chipone `ICNL9922C` (`drivers/gpu/drm/panel/panel-chipone-icnl9922c.c`) with `i2c_lcd_bias@3e` on I2C6 and `disp_pwm0` backlight. |
| `0014`, `0015` (FocalTech `ft3519` touchscreen), `kernel/dts/fragments-wip/touch-goodix.dts.fragment` | `beryl` touchscreen hardware; KingKong 11 touch controller must be verified from KK11 stock DTB/modules first. |
| `0016`, `0025` (`mt6375` Type-C / battery board glue) | Board-specific power/battery wiring; verify against KK11 stock DTB before enabling. |
| `kernel/dts/mt6855-xiaomi-beryl.dts`, `stock_mt6855_beryl_simplefb.dts`, `live_mt6855_beryl.dts` | Board DTs (e.g. hardcoded `0xfe0c0000` simplefb; KK11 dynamically receives `0xfe0d0000` from LK via `atag,videolfb`). |
