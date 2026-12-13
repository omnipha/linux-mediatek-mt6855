# kingkong-11 status

Cubot KingKong 11 (KINGKONG_11, mb017), MT6855 / Dimensity 7025.

Rule: only measured results land here, with model, kernel version, commit and date. A device tree present does not mean the hardware works.

## Measured

- **2026-12-12, Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8` bring-up test #1:**
  - Flashed header v4 `boot.img` (`Image.gz` + BusyBox LZ4 initramfs) to `boot_a` via `fastbootd` (`18d1:4ee0`, `unlocked: yes`, `current-slot: a`).
  - Device passed Preloader (`0e8d:2000`) and stayed silent on USB (no reboot/enumeration).
  - Root causes identified from MT6855 bring-up reference (`beryl-mainline-linux`) and stock DTB analysis:
    1. `earlycon=uart8250,mmio32,0x11001000` in cmdline: MT6855 LK gates UART0 clocks, so early MMIO access to `0x11001000` triggers an immediate synchronous SError before console/USB init.
    2. `phy-mtk-tphy.c` requires the MT6855 USB2 PHY wake toggle (`U3P_U2PHYDTM0`) and forced B-device `VBUS/BVALID/AVALID/IDDIG` (`U3P_U2PHYDTM1`) for MUSB gadget enumeration.
    3. Stock `vendor_boot_a` DTB `usb0@11210000` lists PHY MEM `0x11e40000` as `resource[1]`, colliding with `phy-mtk-tphy` (`-EBUSY`) in `mtk_musb_probe`.
    4. Defconfig used `CONFIG_USB_MUSB_PIO_ONLY` (typo) instead of `CONFIG_MUSB_PIO_ONLY=y`, and `VA_BITS_39` instead of `VA_BITS_48`.
  - Serial/screen console output is not yet confirmed on-device; physical power reset (10 s hold) was required to re-enter Preloader (`0e8d:2000`).
- **2026-12-13, Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8` (`4fb43ed39`) bring-up test #2:**
  - Host flash watcher caught Preloader (`0e8d:2000`) at `09:57:58`, flashed `boot_a` (`out/dist/boot.img`, SHA-256 `10789417c9f0...`, `antumbra download boot_a` exit 0 at `09:58:06`) and rebooted (`antumbra reboot normal` exit 0 at `09:58:10`).
  - Result: no USB CDC-ACM (`18d1:4ee7`) enumeration and 0 bytes captured on `/dev/ttyACM0`; device entered a repeatable ~19–20 s reboot loop with paired Preloader pulses ~5 s apart (`10:08:51` + `10:08:56`, `10:09:19` + `10:09:24`, `10:09:47` + `10:09:52`, `10:10:14`), indicating LK/AEE `kedump` + kernel reboot/WDT reset after passing early boot.
  - At `10:10:14`, USB stayed wedged on `0e8d:2000` (`cdc_acm` probe failed `-16`, `antumbra upload expdb` handshake timed out after 5 attempts at `10:18`); physical power reset (10 s Power hold) is required before next operation (read `expdb` first, then flash updated `boot.img`).
- **2026-12-13 `12:19:14`–`12:19:19`, Cubot KingKong 11 (`KINGKONG_11`), `707e50a1b` (`boot.img` SHA-256 `c9e4a38ff559...`) flash attempt via `flash-kingkong11.sh` (`-b libusb -v --usb-log`):**
  - Preloader enumerated as `Bus 001 Device 009` (`0e8d:2000`) at `12:19:14`. `flash-kingkong11.sh --slot a` ran `antumbra -b libusb -v --usb-log download boot_a` at `12:19:16`.
  - Handshake, `Unfused` DA2 patch, XML DA1 (`CMD:NOTIFY-INIT-HW`, `bat is exist`, `aicr=400`, `dram_size: 0xc0000000`), and XML DA2 upload (`0x573AC` bytes, `DA hash validation OK`) all succeeded.
  - Live DA2 log (`/tmp/mt6855-flash/da.log`, 4,658 B) captured the exact failure point inside DA2: `[PMIF] ULPOSC1 K done: 261M` -> `[SPMI] [CALI PASS]` -> `arm_mmu_lpae_init` -> `timer_init` -> `8.Enter bootstrap2` -> `interface_ufs_init` -> **`[UFS] ufs_aio_init_mphy: ufs res0 value=0x801c5403`**, immediately followed at `12:19:19` by `usb 1-1: USB disconnect, device number 9` and `Error: I/O Error: No such device (it may have been disconnected)`.
  - `boot_a` was **not** written (`flash-kingkong11.sh` exited non-zero; `rc=0` in `/tmp/mt6855-autoflash.log` was a watcher logging bug where `$(date -Is)` overwrote `$?`). Device stayed completely off afterwards (no re-enumeration), indicating either battery UVLO brownout during UFS M-PHY power-up (after ~13 h on 500 mA USB) or Power button held past ~13–15 s into PMIC hard power-off. Charge on a wall charger (15–30 min) and release Power promptly at ~10 s before the next flash attempt.
- **2026-12-13 `12:20`–`12:25`, Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8-g707e50a1b69f` (`707e50a1b`) bring-up test #3:**
  - `flash-kingkong11.sh` (`antumbra -b libusb -v --usb-log`) succeeded on four consecutive attempts (`12:20:36`, `12:22:02`, `12:23:29`, `12:24:55`: `Download to partition 'boot_a' completed.` + `Rebooting device into Normal mode...`).
  - Screen displayed LK Cubot logo then transitioned to black (confirming LK handed control to our kernel).
  - No USB CDC-ACM (`18d1:4ee7`) enumerated and no console bytes appeared on `/dev/ttyACM0`; the unit looped back to Preloader (`0e8d:2000`) every ~20–30 s.
  - Root causes identified from stock `vendor_boot_a` DTB + stock `.ko` binary verification:
    1. `# CONFIG_MEDIATEK_WATCHDOG is not set` in `4fb43ed39`: stock `mtk_wdt.ko` matches mainline `drivers/watchdog/mtk_wdt.c` (`WDT_MODE=0x00`, `WDT_MODE_KEY=0x22000000`, `WDT_SWRST=0x14`, `WDT_SWRST_KEY=0x1209`); without `mtk_wdt` + `WATCHDOG_HANDLE_BOOT_ENABLED`, nothing kicks the Preloader/LK boot-armed hardware watchdog.
    2. `CONFIG_ARM_PSCI_CPUIDLE=y` in `4fb43ed39`: stock `vendor_boot_a` DTB exposes 8 deep `arm,idle-state` nodes (`mcusysoff`, `system_mem`, `system_pll`, `system_bus`, `s2idle`) that require SPM/PMIC drivers absent during early bring-up.
    3. `CONFIG_SCSI_UFS_MEDIATEK=y` and `CONFIG_CPUFREQ_DT=y` bound to stock DTB nodes without `topckgen`/`scpsys`/PMIC prerequisites.
    4. `console=` cmdline only listed `tty0` (omitted `ttyS0,921600n8` and `ttyGS0,115200n8`), `clk-mt6855-peri` registered at `device_initcall` instead of `arch_initcall`, `8250_mtk` had `SERIAL_8250_DMA=y` against missing `mt6779-uart-dma`, and `/init.omnipha` did not mount `/sys/fs/pstore` or actively stream `dmesg`/pstore on `/dev/ttyGS0`.

## Verified off-device

- Stock DTB extracted from `vendor_boot_a` (`dt_table` magic `0xd7b7ab1e`, 64-byte header + 233,283-byte FDT) and decompiled; MT6855 SoC register map (6x A55 `0x000..0x500` + 2x A78 `0x600..0x700`, GICv3 `#interrupt-cells = <3>`, 13 MHz arch timer, systimer `0x1c011000`, UART0/1, UFSHCI `0x112b0000`, MUSB `0x11210000` + T-PHY `0x11e40000`, efuse `0x11c10000`, `pericfg_ao` clock gates) verified against stock KK11 DTB, stock `clk-mt6855-peri.ko`/`clk-common.ko`/`mtk_wdt.ko`, and `lk_a.bin`.
- `arch/arm64/boot/dts/mediatek/mt6855.dtsi` and `arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts` compile cleanly via `dtc` with zero errors/warnings (`&uart0` and `&watchdog` enabled without `earlycon`/`stdout-path`).
- `make O=out ARCH=arm64 LLVM=1 omnipha_mt6855_defconfig` succeeds (`CONFIG_ARM64_VA_BITS=48`, `CONFIG_MEDIATEK_WATCHDOG=y`, `CONFIG_WATCHDOG_HANDLE_BOOT_ENABLED=y`, `# CONFIG_CPU_IDLE is not set`, `# CONFIG_SCSI_UFS_MEDIATEK is not set`, `# CONFIG_SERIAL_8250_DMA is not set`, `CONFIG_COMMON_CLK_MT6855=y`, `CONFIG_MUSB_PIO_ONLY=y`, `CONFIG_USB_MUSB_MEDIATEK=y`, `CONFIG_PHY_MTK_TPHY=y`, `CONFIG_U_SERIAL_CONSOLE=y`, `CONFIG_PSTORE_RAM=y`, `CONFIG_PSTORE_CONSOLE=y`, `CONFIG_PSTORE_PMSG=y`, `CONFIG_MTK_VIDEOLFB_SIMPLEFB=y`, `# CONFIG_EFI is not set`).
- Console/stability fixes (`clk-mt6855-peri` `arch_initcall`, `8250_mtk` PIO + `console=ttyS0,921600n8 console=ttyGS0,115200n8 console=tty0`, `CONFIG_U_SERIAL_CONSOLE=y` (`gs_console_init`) for live kernel `printk` over `ttyGS0`, `mtk_wdt` enabled with hardware `WDT_LENGTH` clamped to `WDT_MAX_TIMEOUT=31s` for `600s` software timeout via `max_hw_heartbeat_ms`, `CONFIG_WATCHDOG_SYSFS=y`, `mtk_wdt.timeout=600` + unfed `/dev/watchdog` fd 9 safety net in `/init.omnipha`, `CPU_IDLE`/`UFS`/`CPUFREQ_DT` disabled, `pstore` mount + `/dev/ttyGS0` snapshot streaming) built and verified via `./build-kingkong11.sh` (`out/dist/SHA256SUMS` all OK).
- Display bring-up milestone tracked in issue `#6` (first visible output = 4 solid RGBW color blocks for owner photo; stock `dtbo_a` + `panel-hl-icnl9922c-vdo-hf.ko` confirm Chipone `ICNL9922C` `1080x2400` VDO panel `hf,icnl9922c,dphy,vdo`, `mipi_tx_config@11e50000`, `dsi0@14017000`, `ovl0@14002000`, `rdma0@14006000`).
- UART0 binary verification (`lk_a.bin` + `preloader_g3331vmq_v1_ga_cq_f041_v.bin`):
  - Both Preloader (`0x751c4`/`0x75228`) and LK (`0xa31b8`/`0xa31bc`) configure UART0 (`0x11001000`) at **921600 baud** (`0x000e1000`) from the 26 MHz (`0x18cba80`) clock (`uart_init_port` at `0x28a70`, called unconditionally at `0x27cc`); neither Preloader nor LK references `0x11036000` (`pericfg_ao`).
  - LK's `platform_dputc` (`0x1631c`) checks `g_log_enable` (`[0xa31c4]`, populated from Preloader `pl_boot_arg` at `0x29b8`) and returns immediately (`cbz w0, 0x16360`) when `0`; `set_uart_cmdline` (`0x2900`) likewise appends only `mtk_printk_ctrl.disable_uart=1` when `g_log_enable == 0`. Thus on production builds LK itself emits 0 bytes on UART0, while mainline kernel emits at 921600 8N1 after `clk-mt6855-peri` (`arch_initcall`) ungates `CLK_PERAO_UART0` and `8250_mtk` (PIO) probes.
  - Host check (2026-12-13): no USB-serial UART adapter (`/dev/ttyUSB*`) is attached to the build host.
- `pstore`/crash-log retrieval paths verified:
  - Mainline `/init.omnipha` mounts `/sys/fs/pstore` and streams all `/sys/fs/pstore/*` entries + `dmesg` over `/dev/ttyGS0` every 15 s (aligned with the host watcher's 12 s/5 s `/dev/ttyACM0` capture loop).
  - Stock `fastbootd` (`18d1:4ee0`) does not expose `/sys/fs/pstore` or `expdb` in `getvar all`; for crashes before userspace, LK's AEE `kedump` (`pstore_raw`) saves `ramoops` to the `expdb` partition, readable via `antumbra upload expdb` on a clean Preloader window.
- Antumbra post-DA2 stall analysis (`2026-12-13 11:04:08`, Device 55 `0e8d:2000`):
  - Traced `penumbra/core/src/da/xml/protocol.rs` (lines 624–643) against `da.log` and `DA_BR.bin`: after `Successfully uploaded and booted to XML DA2`, DA2 initializes ULPOSC1, SPMI, MMU, UFS 3.10 HS-G4, and GPT, then `antumbra` sends `CMD:HOST-SUPPORTED-COMMANDS` (DA2 returns `ERR!UNSUPPORTED`), `CMD:NOTIFY-INIT-HW` (`CMD:PROGRESS-REPORT` -> `OK!EOT`), `CMD:GET-SYS-PROPERTY` (`DA.SLA`), and `CMD:BOOT-TO` (`0x68000000` DA extensions).
  - Three root causes identified for the > 5 min post-DA2 hang: (1) default `-b auto` picks `nusb-0.2.7` (`io/read.rs:254` does not cancel pending URBs on timeout), combined with `protocol.rs:192` swallowing `Error::Timeout` in `check_lifetime` and unbounded wait loops in `read_next_flow_header` (`protocol.rs:151`) / `process_progress_report` (`protocol.rs:552`); (2) root `/tmp/mt6855-console-cap.sh` opened `/dev/ttyACM0` every 1 s indiscriminately, racing with `0e8d:2000` `cdc_acm`; (3) watcher invoked `antumbra` without `-b libusb`, `-v --usb-log`, or `timeout`.
  - Added guarded single-attempt `flash-kingkong11.sh` using `timeout 90 antumbra -b libusb -v --usb-log` (synchronous `rusb` with `libusb_cancel_transfer` + full `antumbra.log`/`da.log` diagnostics) and `SHA256SUMS` verification.
- Bootloader unlocked 2026-12-12 (`fastbootd` `unlocked=yes`); full 66-partition backup with SHA-256 sums exists.
