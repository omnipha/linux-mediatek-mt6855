# kingkong-11 status

Cubot KingKong 11 (KINGKONG_11, mb017), MT6855 / Dimensity 7025.

Rule: only measured results land here, with model, kernel version, commit and date. A device tree present does not mean the hardware works.

## Measured

- **2026-12-12, Cubot KingKong 11 (`KINGKONG_11`), mainline `7.3.8` bring-up test #1:**
  - Flashed header v4 `boot.img` (`Image.gz` + BusyBox LZ4 initramfs) to `boot_a` via `fastbootd` (`18d1:4ee0`, `unlocked: yes`, `current-slot: a`).
  - Device passed Preloader (`0e8d:2000`) and did not reboot/panic-loop, but USB CDC-ACM serial did not enumerate on the host (root cause identified: stock `vendor_boot_a` DTB `usb0@11210000` lists PHY MEM `0x11e40000` as resource[1], colliding with `phy-mtk-tphy` with `-EBUSY` in `mtk_musb_probe`).
  - Serial/screen console output is not yet confirmed on-device; physical power reset (10 s hold) is required to re-enter Preloader (`0e8d:2000`) and flash the fixed `boot.img` (or stock rollback `boot_a.bin`).

## Verified off-device

- Stock DTB extracted from `vendor_boot_a` (`dt_table` magic `0xd7b7ab1e`, 64-byte header + 233,283-byte FDT) and decompiled; MT6855 register map and `pericfg_ao` clock gates derived from stock DTB and `clk-mt6855-peri.ko`.
- `arch/arm64/boot/dts/mediatek/mt6855.dtsi` and `arch/arm64/boot/dts/mediatek/mt6855-cubot-kingkong-11.dts` compile cleanly via `dtc` with zero errors/warnings (`mt6855-cubot-kingkong-11.dtb`, 8,456 B).
- `make O=out ARCH=arm64 LLVM=1 omnipha_mt6855_defconfig` succeeds and builds `Image`, `Image.gz`, `mt6855-cubot-kingkong-11.dtb`, `initramfs.cpio.lz4`, and header v4 `boot.img` via `./build-kingkong11.sh`.
- Fix for `musb-hdrc` resource[1] collision (`drivers/usb/musb/mediatek.c`), RAM-backed `simplefb` `memremap` fallback (`drivers/video/fbdev/simplefb.c`), and 60 s no-UDC auto-reboot safety path (`build-kingkong11.sh`) built and verified off-device (not yet flashed on-device).
- Bootloader unlocked 2026-12-12 (`fastbootd` `unlocked=yes`); full 66-partition backup with SHA-256 sums exists.
