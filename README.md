# Linux on MediaTek MT6855

Mainline-based Linux kernel tree for devices using the MediaTek MT6855 platform (Dimensity 7025, MT6855). First measured target: Cubot KingKong 11 (`KINGKONG_11`, device `kingkong-11`, internal codename `mb017`).

This is a kernel source tree, not a bootable image and not an installer.

## Source

- Upstream: [kernel.org stable Linux](https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git)
- Base tag: `v7.3.8`
- Linux version: 7.3.8
- Branch `main`: base plus measured device changes
- History note: imported shallow (no upstream commit history), developed forward from here

Upstream carries **no MT6855 support** (verified against `v7.4-rc6` and `linux-next`, 2026-12-12): no `mt6855.dtsi`, no MT6855 pinctrl, no MT6855 clocks, no MT6855 SoC helpers. The SoC base (`mt6855.dtsi`, pinctrl, clocks, eint wiring) must be written in this tree from the vendor sources and the stock DTB. The first device tree, `mt6855-cubot-kingkong-11.dts`, is the planned first board file.

## Devices

The table lists every device tree in this tree. A device tree does not by itself prove working hardware support.

| Device tree | Model | DT present | Measured |
|---|---|---|---|
| `mt6855-cubot-kingkong-11.dts` | `Cubot KingKong 11 (KINGKONG_11, kingkong-11)` | Planned (SoC base must be written first) | Not yet; stock kernel `5.10.218-android12-9` (GKI) |

SoC facts (measured on the KingKong 11 via adb, 2026-12-12):

- `ro.board.platform = mt6855`, CPU ABI `arm64-v8a`
- Stock OS: Android 15 `CUBOT_F041_KINGKONG_11_V1.0_20250724`, stock kernel `5.10.218-android12-9` (GKI)
- Bootloader: unlocked (`ro.boot.flash.locked = 0`, `verifiedbootstate = orange`, `vbmeta.device_state = unlocked`)
- Slot layout: A/B (`current-slot = a`), `super` partition present; boot chain has no separate recovery partition

## Status

Hardware bring-up status for the Cubot KingKong 11 (`kingkong-11`) will be tracked in `Documentation/kingkong-11/STATUS.md` once first boot data exists. Only results measured on the unit are reported (with model, kernel version, commit, and date).

Summary (`Cubot KingKong 11`, stock `5.10.218-android12-9`, 2026-12-12):

- SoC base not yet written. No mainline image has been built or flashed yet.
- Stock DTB extracted from `vendor_boot` and archived in `phone-second-life` (`devices/mb017/kernel-dev/`) as reference for the `mt6855.dtsi` work.
- Bootloader unlock done via `penumbra` / `antumbra` (unfused DA exploit, no token, no waiting); see the [XDA guide](https://xdaforums.com/t/guide-bootloader-unlock-cubot-kingkong-11-kk11-mt6855-android-15-no-token-no-waiting-unfused-da-exploit.4812587/).
- Full partition backup with SHA-256 sums exists (66 partitions, `phone-second-life`, `devices/mb017/`).
- Boot path for tests: `adb reboot fastboot` (fastbootd, USB `18d1:4ee0`); `adb reboot bootloader` shows the LK fastboot menu but enumerates no USB device.

## Related

- Device file (Geräteakte): `phone-second-life` repository, `devices/mb017/`
- Sister trees: [linux-qualcomm-sm8350](https://github.com/omnipha/linux-qualcomm-sm8350) (SM8350/lahaina), [linux-qualcomm-sm8450](https://github.com/omnipha/linux-qualcomm-sm8450) (SM8450/taro), [linux-qualcomm-sm8250](https://github.com/omnipha/linux-qualcomm-sm8250) (SM8250/kona), [linux-qualcomm-sm7635](https://github.com/omnipha/linux-qualcomm-sm7635), [linux-qualcomm-sm61x5](https://github.com/omnipha/linux-sm61x5)
- Unlock tool: [penumbra](https://github.com/shomykohai/penumbra) / [hacc](https://github.com/shomykohai/hacc), [mtkclient](https://github.com/bkerler/mtkclient)

## Contributing

- Follow the organization-wide [CONTRIBUTING](https://github.com/omnipha/.github/blob/main/CONTRIBUTING.md).
- Sign commits (`git commit -s`), English commit messages.
- Never commit or log secrets.
