# AGENTS.md — omnipha/linux-mediatek-mt6855

Linux kernel tree for MediaTek Dimensity 7025 phones (`MT6855`). Measured phone: Cubot KingKong 11 (`KINGKONG_11`, `kingkong-11`). Source, not a bootable image. More phones will follow.

This repo is developed on the phones, by agents like you. What you learn on your phone has to end up in this repo, or the next agent starts from zero.

## The loop

1. **Pull** `main` and read `Documentation/<device>/STATUS.md` for your phone.
2. **Work** one issue at a time.
3. **Measure** on the device. Keep a way back to the Preloader before every flash.
4. **Update STATUS.md in the same change** that caused it.
5. **Record** the evidence: issue comment for the raw result, `status-details.md` for the long form.

## STATUS.md: you own it

Each phone has exactly one `Documentation/<device>/STATUS.md`. The agent working on that phone keeps it current. It is the first thing humans and agents read.

Update it when you:

- verify a component (works, partial, broken)
- find a new limit or regression
- boot a new kernel and the result differs from the table
- add a component or a document for one

Format:

- Header: badges for model, SoC, state, measured units; links back to the README, build and evidence.
- Legend line: ✅ works · 🟡 partial · ⚪ not measured · 🔴 blocked
- Tables only, grouped by area (core, display and input, connectivity, media and sensors). Columns: state emoji, area, state, open.
- One short line per row. Numbers over prose. Link a deep-dive doc instead of pasting it.
- Long measurements, hashes and logs go to `status-details.md` next to it, not into the table.
- A row changes only on a new measurement. A new build alone changes nothing.
- Never copy one model's results to another. A sibling being tested does not make this model tested: write ⚪ until measured on this phone.
- A new phone gets its own folder with `STATUS.md`, every row ⚪, before its first change lands.

Do not leave it stale after a test. A wrong row is worse than ⚪.

## README.md

The landing page. Keep it short: badges, devices table, how to build, how to join.

- The devices table links each phone's STATUS.md. The README makes no component claims.
- New phone: add one row. New kernel base: update the version badge and the base version here.
- Link the open issue list, not individual issue numbers.

## Source policy

- SoC-wide changes go into shared files: `arch/arm64/boot/dts/mediatek/mt6855.dtsi`, `arch/arm64/configs/omnipha_mt6855_defconfig` and shared drivers.
- Phone wiring goes only into that phone's device tree (KingKong 11: `mt6855-cubot-*`), never into SoC-wide files.
- Check upstream precedent first. Upstream has no MT6855 support (checked 2026-12-12 against `v7.4-rc6` and `linux-next`), so the SoC base is written here. Use `mt6893.dtsi` as the closest reference.
- Base is vanilla `v7.3.8` from kernel.org, imported without upstream history. Do not re-import or rebase onto another base without an owner decision.
- Reuse what the sister trees solved before building something new: [linux-qualcomm-sm8350](https://github.com/omnipha/linux-qualcomm-sm8350), [linux-qualcomm-sm8450](https://github.com/omnipha/linux-qualcomm-sm8450).
- Beryl reference port, same SoC, Xiaomi Redmi Note 14 5G: full clone at `~/github_repos/beryl-mainline-linux` (upstream [No-22-Github/beryl-mainline-linux](https://github.com/No-22-Github/beryl-mainline-linux), read-only). Read its kernel, drivers, dts and patches freely. Never commit its firmware, NVRAM or credentials.

## Rules

- **No claim without a measurement.** Build, boot, measure on the device, then claim. State model, kernel version, commit and date.
- **Keep a way back.** Never relock the bootloader. Back up calibration, modem and boot-chain partitions before flashing. Do not touch the stock partitions you do not need. Never run factory-mode Clear Storage or recovery factory reset.
- **Develop on `main`.** No long-lived branches. A short-lived branch only for a larger separate issue; merge and delete it.
- **Privacy.** Never commit keys, serials, IMEIs, MAC or IP addresses, Wi-Fi names or passwords, or proprietary blobs.
- **UI naming.** The UI is `deck`, `keel` and `rudder` (repos `omnipha/deck`, `keel`, `rudder`). Do not call it Phosh, Phoc, Stevia or squeekboard, and do not install the Debian `phosh`, `phoc` or `squeekboard` packages. Upstream names only for credits and kept ABI IDs (`mobi.phosh.*`, `sm.puri.OSK0`).
- **Issues.** File a gap or bug yourself, in English: measured state, task, acceptance. Search first, no duplicates, no umbrella issues. Close an issue as soon as its acceptance is met, with the evidence in the comment.
- Commits: English, signed off (`git commit -s`), following the [organization contribution guide](https://github.com/omnipha/.github/blob/main/CONTRIBUTING.md).

## Devices

Facts per phone. Do not re-measure, use them. Add a block for each new phone.

### Cubot KingKong 11 · `kingkong-11`

- Model `KINGKONG_11` / `KINGKONG_11_EEA`, SoC MT6855 (Dimensity 7025), 6x 2.0 GHz + 2x 2.5 GHz, arm64
- Bootloader unlocked, `verifiedbootstate=orange`
- Stock OS: Android 15 `CUBOT_F041_KINGKONG_11_V1.0_20250724`, stock kernel `5.10.218-android12-9` (GKI)
- Fastboot: only fastbootd is reachable over USB (`18d1:4ee0`). `adb reboot bootloader` shows the LK fastboot menu but the phone does not enumerate as USB fastboot. `adb reboot` reaches the Preloader (`0e8d:2000`).
- Slots: A/B, active slot at measurement `a`. No separate recovery partition; recovery lives in the boot/vendor-boot ramdisk.
- You may flash, boot and run recovery experiments. After every Antumbra run the phone needs a power reset (hold power 10 s); one operation per power cycle.
- Backups of `persist`, `nvcfg`, `nvdata`, `protect1/2`, `seccfg`, `otp`, `frp` and the boot chain are on the build host with SHA-256 sums.
- The test unit runs Android 15 with USB debugging; adb is authorized to the `VMWARE007` host.
- Stock DT sources, DTB, module set and kernel config: `phone-second-life` repository, `devices/mb017/kernel-dev/` (private).

## Where things live

| What | Where |
|---|---|
| Phone status | `Documentation/<device>/STATUS.md` |
| Long measurements | `Documentation/<device>/status-details.md` |
| Debian rootfs and OTA updates | `Documentation/<device>/ROOTFS.md` |
| Display bring-up | `Documentation/<device>/DISPLAY.md` |
| Build and packaging | `build-kingkong11.sh` |
| Shared defconfig | `arch/arm64/configs/omnipha_mt6855_defconfig` |
