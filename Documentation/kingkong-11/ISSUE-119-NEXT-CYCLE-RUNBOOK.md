# Issue #119 — Owner-approved next-cycle flash & rollback runbook (`kingkong-11`)

> **OWNER APPROVAL REQUIRED — DO NOT EXECUTE DURING THE ACTIVE `#119` SOAK.**
>
> - **Flash:** **OWNER APPROVAL REQUIRED** before running any write to `boot_a` or `/lib/modules`.
> - **Reboot:** **OWNER APPROVAL REQUIRED** as a separate explicit decision after the flash command verifies readback.
> - This document is read-only. Nothing in stage 10 flashed, rebooted, installed into `/usr/local/sbin` or `/etc/systemd`, or unpacked into `/lib/modules`.

## 1. Staged next-cycle bundle (scratch-only, never installed)

- **Bundle directory:** `out/dist-next-119-stage10/` (gitignored scratch dir; `out/dist/` and `out/dist-7422c7393/` left untouched).
- **Contents:**
  - `boot.img` (`67108864 B`, `ANDROID!` v4 + AVB 1.0 footer, kernel release `7.3.8-g7422c739310e`, freshly packed `initramfs.cpio.lz4` + existing `Image.gz` via `--skip-kernel --skip-dtb`, deduped single `ramoops.*` cmdline key set with `ramoops.record_size=0x10000 ramoops.console_size=0x80000 ramoops.pmsg_size=0x20000 ramoops.ftrace_size=0 ramoops.max_reason=4 ramoops.ecc=1`, zero `ramoops.mem_address` / `ramoops.mem_size` duplicates).
  - `modules.tar.gz` (read-only copy of the verified `7.3.8-g7422c739310e` `117/117` `.ko` tarball with unanimous `SMP preempt mod_unload aarch64` vermagic and required GPU modules).
  - `kernel-release` (`7.3.8-g7422c739310e`), `initramfs.cpio.lz4`, `Image`, `Image.gz`, `SHA256SUMS` (hashes omitted from repo/docs).
- **Scope note (what is NOT inside this boot-only bundle):**
  - `mt6855-cubot-kingkong-11.dts` cleanup (`chosen/bootargs` + `ramoops@48090000` `ecc-size=<16>`) takes effect on a full kernel/DTB rebuild; Android boot header v4 does not embed a DTB in `boot.img`. The `boot.img` cmdline already applies the deduped `ramoops.*` key set and `ramoops.ecc=1` via `kernel/params.c` last-wins on boot (cleanly zapping the prior `ecc=0` buffer on the first boot).
  - `Documentation/kingkong-11/wlan-quiet-rx-replay.diff` (`WLAN_QUIET_RX_REPLAY=1`) is **NOT** compiled into `modules.tar.gz` yet; activating it requires rebuilding the Wi-Fi module stack with `scripts/build-mt6855-wifi.sh` and repackaging `modules.tar.gz` during the owner-approved flash window.
  - `Documentation/kingkong-11/journald-persistent-next.conf` is **NOT** installed into `/etc/systemd/journald.conf.d/`; applying it requires owner sign-off on `SyncIntervalSec` and a post-soak `systemd-journald` restart.

## 2. Pre-conditions (all read-only, must hold before flash)

1. **Issue #119 soak gate closed or owner explicitly opens a maintenance window:**
   - Default soak milestone: `>= 48 h` uninterrupted uptime (`>= 2027-01-01T07:16:32Z`).
   - Check live state: `cut -c1-8 /proc/sys/kernel/random/boot_id`, `cat /proc/uptime`, `sudo -n ls -la /sys/fs/pstore`, `sudo -n tail -n 5 /var/lib/kingkong-11/soak-monitor.log`.
2. **Owner approval granted explicitly for the flash** (and separately for the reboot).
3. **Active rollback dump present for the running release (`7.3.8-g7422c739310e`):**
   - `/root/boot_a-rollback-7.3.8-g7422c739310e.img` (`67108864 B`, mode `600`, `ANDROID!` v4, release `7.3.8-g7422c739310e`; checksums omitted).
   - Confirm pre-existing `/root/boot_a-rollback-*.img` files remain untouched.
4. **Pre-flight gate dry-run exits `0` (`PREFLIGHT_RESULT=PASS failed_gates=none`):**
   ```sh
   sudo -n env PYTHONDONTWRITEBYTECODE=1 python3 Documentation/kingkong-11/kingkong-11-preflight-gate \
     --dry-run \
     --dist-dir out/dist-next-119-stage10 \
     --out-dir out \
     --modules-dir /lib/modules/7.3.8-g7422c739310e \
     --rollback-dir /root \
     --slot a
   ```
5. **Updater integrity:** `/usr/local/sbin/kingkong-11-kernel-update` matches `Documentation/kingkong-11/kingkong-11-kernel-update` (`diff -q`).
6. **Power & connectivity:** battery adequately charged or external power connected; WLAN SSH shell open; no background process holding `/dev/watchdog0` outside `kingkong-11-watchdog.service` (the updater stops and re-arms it automatically).
7. **Target slot safety:** never touch `vendor_boot_a`, `dtbo_a`, `vbmeta_a`, `nvdata`, `protect_f`, `protect_s`, `md1img_a`, or `nvcfg`, and never relock the bootloader.

## 3. Single flash command (**OWNER APPROVAL REQUIRED**)

Do **not** pass `--reboot` on this command so flashing and rebooting remain two separately approved actions. `kingkong-11-kernel-update` automatically verifies `SHA256SUMS`, AVB v4, real `root=`, `panic=`, and `117/117` `.ko` vermagics; backs up `boot_a` to `/var/backups/kingkong11-ota/boot_a.prev.img` with byte comparison; stops `kingkong-11-watchdog.service` during the write; writes only `PARTLABEL=boot_a`; verifies `BLKFLSBUF+O_DIRECT` byte-identical readback plus embedded kernel release; and re-arms `kingkong-11-watchdog.service`.

```sh
# OWNER APPROVAL REQUIRED: flash boot_a and unpack verified modules.tar.gz
sudo /usr/local/sbin/kingkong-11-kernel-update \
  --boot /home/user/github_repos/linux-mediatek-mt6855/out/dist-next-119-stage10/boot.img \
  --modules /home/user/github_repos/linux-mediatek-mt6855/out/dist-next-119-stage10/modules.tar.gz \
  --sha256sums /home/user/github_repos/linux-mediatek-mt6855/out/dist-next-119-stage10/SHA256SUMS \
  --slot a
```

Abort immediately and **do not reboot** if this command exits non-zero or fails to print `Flashed and readback-verified`. Follow the rollback section below before any reboot if `write_started` occurred.

## 4. Reboot (**SEPARATE OWNER APPROVAL REQUIRED**)

Only after section 3 exits `0` with verified `BLKFLSBUF+O_DIRECT` readback and explicit owner approval for reboot:

```sh
# OWNER APPROVAL REQUIRED: reboot into the newly flashed boot_a
sudo systemctl reboot
```

## 5. Post-flash verification (read-only after reboot)

1. Boot identity & kernel release:
   ```sh
   cut -c1-8 /proc/sys/kernel/random/boot_id
   uname -r                                     # expect 7.3.8-g7422c739310e
   cat /proc/uptime
   ```
2. Deduped `ramoops.*` cmdline and clean `pstore` registration:
   ```sh
   tr ' ' '\n' < /proc/cmdline | grep -E '^(ramoops\.|root=|panic=|oops=|mtk_wdt\.)'
   # Expect boot.img tail to carry exactly 6 keys (record_size=0x10000,
   # console_size=0x80000, pmsg_size=0x20000, ftrace_size=0, max_reason=4,
   # ecc=1) with no boot.img mem_address/mem_size duplicate (stock vendor_boot_a
   # prefix remains expected).
   sudo dmesg | grep -iE 'ramoops|pstore|SError|pmif'
   sudo ls -la /sys/fs/pstore
   sudo cat /sys/kernel/debug/mtk-wdt/status    # expect boot_wdt_sta=0x0, live_wdt_sta=0x0
   ```
   On the first boot after switching `ramoops.ecc` from `0` to `1`, expect `ramoops` to cleanly zap the prior `ecc=0` buffer (`0` SErrors, `0` panics).
3. Services, modem & soak monitor:
   ```sh
   systemctl --failed --no-pager
   for s in kingkong-11-modem kingkong-11-speech ModemManager NetworkManager deck kingkong-11-soak-monitor.timer; do
     printf "%s=%s\n" "$s" "$(systemctl is-active "$s")"
   done
   systemctl --user is-active deck
   cat /sys/class/net/wwan0/statistics/rx_bytes /sys/class/net/wwan0/statistics/rx_errors
   sudo env PYTHONDONTWRITEBYTECODE=1 python3 Documentation/kingkong-11/kingkong-11-soak-report --dry-run
   ```
4. Module health: confirm `117/117` `.ko` under `/lib/modules/7.3.8-g7422c739310e`, `pvrsrvkm_mt6855` loaded, `/proc/pvr/status` healthy (`HWR=0`), and `wlan0` / `hci0` / `wwan0` up.

## 6. Rollback path (**OWNER APPROVAL REQUIRED** for flash and separately for reboot)

Use either the pre-existing read-only rollback dump `/root/boot_a-rollback-7.3.8-g7422c739310e.img` (preferred, verified `VERIFY-ONLY OK` against live `/lib/modules/7.3.8-g7422c739310e`) or the updater's automatic backup `/var/backups/kingkong11-ota/boot_a.prev.img`.

```sh
# 1. OWNER APPROVAL REQUIRED: restore prior verified boot_a image
sudo /usr/local/sbin/kingkong-11-kernel-update \
  --boot /root/boot_a-rollback-7.3.8-g7422c739310e.img \
  --modules-root /lib/modules \
  --slot a

# 2. SEPARATE OWNER APPROVAL REQUIRED: reboot into restored boot_a
sudo systemctl reboot
```

If Linux is unreachable after a bad flash, recover out-of-band via the Preloader (`0e8d:2000`) using `flash-kingkong11.sh` / Antumbra (`-b libusb`, single operation per 10 s power reset) with a verified `boot_a` rollback image. Never relock the bootloader and never touch calibration or modem partitions.

## 7. Optional Wi-Fi patch activation (separate future rebuild)

`Documentation/kingkong-11/wlan-quiet-rx-replay.diff` (`WLAN_QUIET_RX_REPLAY=1`) is source-only and gated. Activating it requires rebuilding the Wi-Fi module stack with `scripts/build-mt6855-wifi.sh` against the target kernel build tree during an owner-approved maintenance/flash window (build-time opt-out: `WLAN_QUIET_RX_REPLAY=0`; runtime toggle without rebuilding: `/proc/net/wlan/dbgLevel` `0x17:0x13`).
