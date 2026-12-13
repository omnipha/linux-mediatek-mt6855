# AGENTS.md — linux-mediatek-mt6855

Kernel source tree for the MediaTek MT6855 platform (Dimensity 7025). Measured target: Cubot KingKong 11 (`KINGKONG_11`, device `kingkong-11`, internal codename `mb017`). This is source, not a bootable image.

## Source policy

- Changes that apply to all MT6855 devices belong in shared files: `arch/arm64/boot/dts/mediatek/mt6855.dtsi`, a shared defconfig `arch/arm64/configs/omnipha_mt6855_defconfig`, and shared drivers.
- Device-specific device-tree wiring belongs only in the device or device-family device tree (KingKong 11: `mt6855-cubot-*`), never in SoC-wide files.
- Check upstream precedent first: if upstream Linux keeps something device-specific in the device DT or family DT, keep it there here too.
- Upstream carries no MT6855 support (verified 2026-12-12 against `v7.4-rc6` and `linux-next`). The SoC base, pinctrl, clocks and eint wiring are written in this tree; use `mt6893.dtsi` (same DynamIQ A78/A55 generation) as the closest structural reference and the stock DTB for register values.
- Base is vanilla `v7.3.8` from kernel.org, imported without upstream history. Do not re-import or rebase onto other bases without an explicit owner decision.
- Reuse what the sister trees already solved: check [linux-qualcomm-sm8350](https://github.com/omnipha/linux-qualcomm-sm8350), [linux-qualcomm-sm8450](https://github.com/omnipha/linux-qualcomm-sm8450) and [linux-qualcomm-sm8250](https://github.com/omnipha/linux-qualcomm-sm8250) (defconfig layout, USB gadget, packaging, fastboot return path) before building something new.
- Beryl reference port (same SoC, Xiaomi Redmi Note 14 5G): full clone at `~/github_repos/beryl-mainline-linux` (upstream `No-22-Github/beryl-mainline-linux`, read-only). Read its kernel/, drivers/, dts/, patches/ freely; never push there (no push rights) and never commit into it. Cherry-pick or copy what helps, then land it in this repo. Also in `phone-second-life` at `devices/mb017/reference/mt6855-beryl-mainline/` (patches only).

## Device facts (do not re-measure, use these)

- SoC: MT6855 (Dimensity 7025), 6x 2.0 GHz + 2x 2.5 GHz, arm64
- Device: Cubot KingKong 11, `KINGKONG_11` / `KINGKONG_11_EEA`
- Bootloader: unlocked (2026-12-12; `ro.boot.flash.locked=0`, `verifiedbootstate=orange`, `vbmeta.device_state=unlocked`, fastbootd `unlocked: yes`)
- Stock OS: Android 15 `CUBOT_F041_KINGKONG_11_V1.0_20250724`, stock kernel `5.10.218-android12-9` (GKI)
- Fastboot: only userspace fastboot (fastbootd) is reachable over USB (`18d1:4ee0`). `adb reboot bootloader` reaches the LK fastboot menu on screen but the device does not enumerate as a USB fastboot device. `adb reboot fastboot` works and reaches fastbootd after ~18 s, passing through `0e8d:2000` (preloader).
- Slot layout: A/B (`current-slot = a`, `slot-count 2`), `super` partition present, boot chain has **no separate recovery partition**; recovery lives in the boot/vendor-boot ramdisk.
- Never relock the bootloader. The worker may flash, boot and run recovery experiments itself (owner decision 2026-12-12). Calibration/modem partitions (`persist`, `nvcfg`, `nvdata`, `protect1/2`, `seccfg`, `otp`, `frp`, `para`) and the boot-chain partitions are backed up on the build host with SHA-256 sums; keep a way back to fastboot before every flash.
- Do not run `Clear Storage` in factory mode and do not run `wipe data/factory reset` in recovery.

## Feedback channels (owner steering 2026-12-13: focus beats breadth)

The device has no screen output and no working USB console during bring-up, so development is blind until feedback works. Treat feedback channels as the top priority and work them in this order before any other feature:

1. **DA RAM readback**: `antumbra peek` reads device RAM directly from the DA (needs DA extensions). This is the fastest path to a kernel crash log: boot with the ramoops image, after crash/reboot `antumbra peek 0x48090000 0x40000 /tmp/ramoops-dump.bin` to read the panic text out of DRAM. Verify the mechanism first (`peek` a known RAM region and confirm real data). Check how much DRAM survives a warm reset (poke a magic value, reboot, read back).
2. **Storage as feedback**: dump pstore/dmesg to a log partition (check MTK `expdb`) from the initramfs, read it back with `antumbra read-flash`/`upload`. Full logs without any console.
3. **Screen** (issue #6): four color blocks via DSI. Needs a kernel that survives; RAM/storage feedback comes first.
4. **USB CDC-ACM console**: weakest channel, gadget never binds. Keep the code, do not invest more for now.

Track this in the open issue `omnipha/linux-mediatek-mt6855#7`. Do not start unrelated work until the first real kernel log has been read back from the device.

## Userspace roadmap (owner goal: Debian + Omnipha deck/keel/rudder on the device)

End goal: persistent Debian arm64 rootfs on UFS (`PARTLABEL=linux`), systemd session, Omnipha `keel` (Wayland compositor) + `deck` (shell) + `rudder` (OSK). Tracked in issues #12 (rootfs/session), #13 (WiFi MT6631), #14 (touch input).

- Reference implementation: sister tree `linux-qualcomm-sm8350`, `Documentation/oneplus-lemonadep/ROOTFS.md` (persistent UFS layout, switch_root initramfs, seatd session, OTA kernel update). Reuse its structure; write `Documentation/kingkong-11/ROOTFS.md` in this repo.
- UI-stack repos are cloned locally and current: `~/github_repos/deck` (`0598b9f`), `~/github_repos/keel` (`59e110d`), `~/github_repos/rudder` (`1e1107e`). All three build Debian packages through their `debian/` trees (`dpkg-buildpackage`).
- Kernel-side prerequisites already met or in flight: UFS block device (#9 done), USB gadget with SSH (#2 done), fbcon (#11 done), native DRM modeset for keel (#10 in progress).
- Owner priority (2026-12-13): **WiFi (#13) and touch input (#14) are part of the first usable Debian session**; both gate #12 acceptance. Bluetooth, camera and sensors are explicitly deferred by the owner; file them only when someone needs them.
- Beryl reference (`~/github_repos/beryl-mainline-linux`, read-only) has the same MT6855 WiFi hardware working: MT6631 CONNAC 1.x via `wmt_drv` + `wlan_drv_gen4m_6855` ported to 7.4-rc6, NVRAM from the stock `nvram` partition, NetworkManager-managed wlan0. See `docs/WIFI_L1_PROGRESS.md` in that repo. KK11 touch controller must be identified from the KK11 stock DTB/modules first (beryl uses FocalTech FT3519 on I2C0 0x38, KK11 may differ).
- Never wipe userdata or relock; the full 66-partition backup with SHA-256 sums is on the build host.

## Issue hygiene

- Open an issue yourself whenever you find a gap, a bug or a new idea; do not wait for the supervisor. English, no prose: measured state + task + acceptance.
- Search open issues before filing; never file a duplicate. Never file an umbrella/tracker issue; file concrete, independently closable work items.
- Close an issue yourself as soon as its acceptance is met, with the measured evidence in the closing comment.
- Keep ASSIGNMENT state consistent with the issue state: the shift state file at `~/.config/sprintcx/shift/mt6855.json` lists the active issue.

## Reporting results

- Claim measurements only for the exact device and unit they were measured on, and state model, kernel version, commit and date. Never present untested hardware as working.
- Keep a `Documentation/<device>/STATUS.md` per device once first boot data exists.
- A device tree does not prove working hardware. Mark DT present, built and measured separately.

## Device access

- The Cubot KingKong 11 test unit runs Android 15 with USB debugging; adb is authorized to the VMWARE007 host.
- Stock DT sources, DTB, module set and kernel config: `phone-second-life` repository, `devices/mb017/kernel-dev/` (private).
- After every Antumbra run the device needs a power reset (hold power 10 s); one operation per power cycle.

## Contributing

- Follow the organization-wide [CONTRIBUTING](https://github.com/omnipha/.github/blob/main/CONTRIBUTING.md).
- Sign commits (`git commit -s`), English commit messages.
- Never commit or log secrets.

## Branches

- Develop directly on `main`. No long-lived branches.
- A short-lived feature branch only for a larger, separate issue; merge it into `main` and delete it.

## UI stack naming

- The UI is Omnipha `deck` (shell), `keel` (compositor), `rudder` (on-screen keyboard); repos `omnipha/deck`, `omnipha/keel`, `omnipha/rudder`. Never call it Phosh/Phoc/Stevia/squeekboard in docs, issues or commits; never install Debian `phosh`/`phoc`/`squeekboard`.
- Upstream names only for origin/credits and kept ABI IDs (`mobi.phosh.*`, `sm.puri.OSK0`).
