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
  - Serial/screen console output is not yet confirmed on-device; physical power reset (10 s hold) is required to re-enter Preloader (`0e8d:2000`) and flash the updated `boot.img` (or stock rollback `boot_a.bin`).

## Verified off-device

- Stock DTB extracted from `vendor_boot_a` (`dt_table` magic `0xd7b7ab1e`, 64-byte header + 233,283-byte FDT) and decompiled; MT6855 SoC register map (6x A55 `0x000..0x500` + 2x A78 `0x600..0x700`, GICv3 `#interrupt-cells = <3>`, 13 MHz arch timer, systimer `0x1c011000`, UART0/1, UFSHCI `0x112b0000`, MUSB `0x11210000` + T-PHY `0x11e40000`, efuse `0x11c10000`, `pericfg_ao` clock gates) verified against stock KK11 DTB and MT6855 reference.
- `arch/arm64/boot/dts/mediatek/mt6855.dtsi` and `arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts` compile cleanly via `dtc` with zero errors/warnings.
- `make O=out ARCH=arm64 LLVM=1 omnipha_mt6855_defconfig` succeeds (`CONFIG_ARM64_VA_BITS=48`, `CONFIG_MUSB_PIO_ONLY=y`, `CONFIG_USB_MUSB_MEDIATEK=y`, `CONFIG_PHY_MTK_TPHY=y`, `CONFIG_SCSI_UFS_MEDIATEK=y`, `CONFIG_MTK_VIDEOLFB_SIMPLEFB=y`, `# CONFIG_EFI is not set`, `# CONFIG_MEDIATEK_WATCHDOG is not set`).
- All four bring-up fixes (removal of `earlycon` from cmdline, MT6855 T-PHY wake/force-B-device quirk, `musb` resource[1] filtering, dynamic `atag,videolfb` `memblock_reserve`/`memblock_mark_nomap` in `arm64_memblock_init`, plus 60 s no-UDC auto-reboot safety path) committed and built into `out/dist/boot.img` (not yet flashed on-device).
- Bootloader unlocked 2026-12-12 (`fastbootd` `unlocked=yes`); full 66-partition backup with SHA-256 sums exists.
