# kingkong-11 status

Cubot KingKong 11 (KINGKONG_11, mb017), MT6855 / Dimensity 7025.

Rule: only measured results land here, with model, kernel version, commit and date. A device tree present does not mean the hardware works.

## Measured

- (nothing yet, no mainline image has been booted)

## Verified off-device

- Stock DTB extracted from vendor_boot (233347 bytes) and archived in the device file; register layout reference for mt6855.dtsi work.
- Bootloader unlocked 2026-12-12 (fastbootd getvar unlocked=yes); boot images flashable via fastbootd, USB 18d1:4ee0.
- Full partition backup with SHA-256 sums exists (66 partitions).
