# Issue #119 — Owner-approved next-cycle flash & rollback runbook (`kingkong-11`)

> **OWNER APPROVAL REQUIRED — DO NOT EXECUTE DURING THE ACTIVE `#119` SOAK.**
>
> - **Flash:** **OWNER APPROVAL REQUIRED** before running any write to `boot_a` or `/lib/modules`.
> - **Reboot:** **OWNER APPROVAL REQUIRED** as a separate explicit decision after the flash command verifies readback.
> - This document is read-only. Nothing in stage 10 or stage 11 flashed, rebooted, loaded/unloaded any kernel module, installed into `/usr/local/sbin` or `/etc/systemd`, or unpacked into `/lib/modules`.

## 1. Staged next-cycle bundle (scratch-only, never installed)

- **Active bundle directory:** `out/dist-next-119-stage11/` (gitignored scratch dir; `out/dist-next-119-stage10/`, `out/wifi-modules/`, `out/dist/`, and `out/dist-7422c7393/` left untouched).
- **Contents:**
  - `boot.img` (`67108864 B`, byte-identical copy from `out/dist-next-119-stage10/`, `ANDROID!` v4 + AVB 1.0 footer, kernel release `7.3.8-g7422c739310e`, deduped single `ramoops.*` cmdline key set with `ramoops.record_size=0x10000 ramoops.console_size=0x80000 ramoops.pmsg_size=0x20000 ramoops.ftrace_size=0 ramoops.max_reason=4 ramoops.ecc=1`, zero `ramoops.mem_address` / `ramoops.mem_size` duplicates).
  - `modules.tar.gz` (byte-identical copy from `out/dist-next-119-stage10/`: `117/117` `.ko` with unanimous `7.3.8-g7422c739310e SMP preempt mod_unload aarch64` vermagic and required GPU modules; carries the **pre-patch** Wi-Fi module, unchanged from live).
  - `wifi-modules-stage11/` (all `6/6` out-of-tree Wi-Fi/BT `.ko` rebuilt with `WLAN_QUIET_RX_REPLAY=1` from `out/wifi-modules-stage11/`, mode `0644`, unanimous `7.3.8-g7422c739310e SMP preempt mod_unload aarch64`, verified via `build-kingkong11.sh` `verify_module_vermagic`): `btif_drv.ko`, `hci_mtk_stp.ko`, `mtk_wifi_shim.ko`, `wlan_drv_gen4m_6855.ko` (`5188416 B`, single-byte `.text` change at `qmHandleRxReplay+0x242` `tbz w8, #0x1` → `#0x4` and `(QM WARN)` → `(QM TRACE)` in `.rodata`), `wmt_chrdev_wifi.ko`, `wmt_drv.ko`. The other `5` `.ko` differ from live only in `.note.gnu.build-id`.
  - `kernel-release` (`7.3.8-g7422c739310e`), `initramfs.cpio.lz4`, `Image`, `Image.gz`, `SHA256SUMS` (covers all 12 bundle files; hashes omitted from repo/docs).
- **Scope note:**
  - `mt6855-cubot-kingkong-11.dts` cleanup (`chosen/bootargs` + `ramoops@48090000` `ecc-size=<16>`) takes effect on a full kernel/DTB rebuild; Android boot header v4 does not embed a DTB in `boot.img`. The `boot.img` cmdline already applies the deduped `ramoops.*` key set and `ramoops.ecc=1` via `kernel/params.c` last-wins on boot (cleanly zapping the prior `ecc=0` buffer on the first boot).
  - `Documentation/kingkong-11/wlan-quiet-rx-replay.diff` (`WLAN_QUIET_RX_REPLAY=1`) **is built and vermagic-verified** in `out/dist-next-119-stage11/wifi-modules-stage11/wlan_drv_gen4m_6855.ko`, but is intentionally **NOT** packed inside `modules.tar.gz`, **NOT** installed into `/lib/modules`, and **NOT** loaded.
  - `Documentation/kingkong-11/journald-persistent-next.conf` is **NOT** installed into `/etc/systemd/journald.conf.d/` (live remains `SystemMaxUse=512M`, byte-identical to `Documentation/kingkong-11/journald-persistent.conf`). As of `#119` stage 12, `Documentation/kingkong-11/kingkong-11-rootfs-sync` carries the matching `SystemMaxUse=2G` heredoc **in-repo only** — do **not** run `kingkong-11-rootfs-sync` against `/` during the active soak. Applying the drop-in requires owner sign-off on `SystemMaxUse=2G` / `SyncIntervalSec=5s` and a post-soak `systemd-journald` restart (see section 8 step (a)).

## 2. Pre-conditions (all read-only, must hold before flash)

1. **Issue #119 soak gate closed or owner explicitly opens a maintenance window:**
   - Default soak milestone: `>= 48 h` uninterrupted uptime (`>= 2027-01-01T07:16:32Z`).
   - Check live state: `cut -c1-8 /proc/sys/kernel/random/boot_id`, `cat /proc/uptime`, `sudo -n ls -la /sys/fs/pstore`, `sudo -n tail -n 5 /var/lib/kingkong-11/soak-monitor.log`.
2. **Owner approval granted explicitly for the flash** (and separately for module reload / reboot).
3. **Active rollback dump present for the running release (`7.3.8-g7422c739310e`):**
   - `/root/boot_a-rollback-7.3.8-g7422c739310e.img` (`67108864 B`, mode `600`, `ANDROID!` v4, release `7.3.8-g7422c739310e`; checksums omitted).
   - Confirm pre-existing `/root/boot_a-rollback-*.img` files remain untouched.
4. **Pre-flight gate dry-run exits `0` (`PREFLIGHT_RESULT=PASS failed_gates=none`, `8/8` incl. `journald_dropin`):**
   ```sh
   sudo -n env PYTHONDONTWRITEBYTECODE=1 python3 Documentation/kingkong-11/kingkong-11-preflight-gate \
     --dry-run \
     --dist-dir out/dist-next-119-stage11 \
     --out-dir out \
     --modules-dir /lib/modules/7.3.8-g7422c739310e \
     --rollback-dir /root \
     --slot a
   ```
   (Do **not** pass `wifi-modules-stage11/` as `--modules-dir`: that Wi-Fi-only directory intentionally omits the required GPU modules `mt6855-mfg-pwr.ko` and `pvrsrvkm_mt6855.ko`, so `modules_dir` fails loudly as expected. On a host/CI tree where `/etc/systemd/journald.conf.d/99-kingkong11-persistent.conf` is absent, `journald_dropin` reports the explicit non-fatal state `MISSING_INSTALLED` instead of crashing, while still enforcing `journald-persistent-next.conf` vs `kingkong-11-rootfs-sync` consistency.)
5. **Bundle manifest integrity:** `(cd out/dist-next-119-stage11 && sha256sum -c SHA256SUMS)` exits `0` (`12/12` `OK`, incl. `wifi-modules-stage11/*.ko`; do not paste raw hashes into logs or docs).
6. **Updater integrity:** `/usr/local/sbin/kingkong-11-kernel-update` matches `Documentation/kingkong-11/kingkong-11-kernel-update` (`diff -q`).
7. **Power & connectivity:** battery adequately charged or external power connected; WLAN SSH shell open (plus non-Wi-Fi fallback such as `usb0` or local console before any standalone WLAN module reload); no background process holding `/dev/watchdog0` outside `kingkong-11-watchdog.service` (the updater stops and re-arms it automatically).
8. **Target slot safety:** never touch `vendor_boot_a`, `dtbo_a`, `vbmeta_a`, `nvdata`, `protect_f`, `protect_s`, `md1img_a`, or `nvcfg`, and never relock the bootloader.

## 3. Single flash command (**OWNER APPROVAL REQUIRED**)

Do **not** pass `--reboot` on this command so flashing, staging the optional Wi-Fi module, and reloading/rebooting remain separately approved actions. `kingkong-11-kernel-update` automatically verifies `SHA256SUMS`, AVB v4, real `root=`, `panic=`, and `117/117` `.ko` vermagics; backs up `boot_a` to `/var/backups/kingkong11-ota/boot_a.prev.img` with byte comparison; stops `kingkong-11-watchdog.service` during the write; writes only `PARTLABEL=boot_a`; verifies `BLKFLSBUF+O_DIRECT` byte-identical readback plus embedded kernel release; and re-arms `kingkong-11-watchdog.service`.

```sh
# OWNER APPROVAL REQUIRED: flash boot_a and unpack verified stage-10 modules.tar.gz
sudo /usr/local/sbin/kingkong-11-kernel-update \
  --boot /home/user/github_repos/linux-mediatek-mt6855/out/dist-next-119-stage11/boot.img \
  --modules /home/user/github_repos/linux-mediatek-mt6855/out/dist-next-119-stage11/modules.tar.gz \
  --sha256sums /home/user/github_repos/linux-mediatek-mt6855/out/dist-next-119-stage11/SHA256SUMS \
  --slot a
```

Abort immediately and **do not reboot** if this command exits non-zero or fails to print `Flashed and readback-verified`. Follow the rollback section below before any reboot if `write_started` occurred.

### 3b. Optional: stage rebuilt `WLAN_QUIET_RX_REPLAY=1` module (**OWNER APPROVAL REQUIRED**)

Run only after section 3 succeeds (or in its own owner-approved maintenance window when `boot_a` is unchanged). Only `wlan_drv_gen4m_6855.ko` has a functional change (the other `5` rebuilt `.ko` differ only in `.note.gnu.build-id`); back up the live module first, install, refresh `depmod`, and re-verify all `117/117` staged `.ko` against `boot.img`:

```sh
# OWNER APPROVAL REQUIRED: back up pre-patch wlan_drv_gen4m_6855.ko and stage stage-11 build
sudo install -d -m 0700 /var/backups/kingkong11-ota && \
sudo cp -a /lib/modules/7.3.8-g7422c739310e/extra/wlan_drv_gen4m_6855.ko \
  /var/backups/kingkong11-ota/wlan_drv_gen4m_6855.ko.pre-stage11 && \
sudo install -m 0644 \
  /home/user/github_repos/linux-mediatek-mt6855/out/dist-next-119-stage11/wifi-modules-stage11/wlan_drv_gen4m_6855.ko \
  /lib/modules/7.3.8-g7422c739310e/extra/wlan_drv_gen4m_6855.ko && \
sudo depmod -a 7.3.8-g7422c739310e && \
sudo /usr/local/sbin/kingkong-11-kernel-update \
  --verify-only \
  --boot /home/user/github_repos/linux-mediatek-mt6855/out/dist-next-119-stage11/boot.img \
  --modules-root /lib/modules \
  --slot a
```

(If you intentionally want to stage all `6` rebuilt `.ko` together, back up all `6` under `/var/backups/kingkong11-ota/` and install all `6` from `out/dist-next-119-stage11/wifi-modules-stage11/` before `depmod -a`.)

## 4. Reload or Reboot (**SEPARATE OWNER APPROVAL REQUIRED**)

- **Does the rebuilt Wi-Fi module need a reboot or only a module reload?**
  - **Paired with `boot_a` flash (`ramoops.ecc=1`):** **reboot required** for `boot.img`; the reboot also cleanly loads the staged `wlan_drv_gen4m_6855.ko` (recommended path, avoids dropping WLAN SSH mid-reload).
  - **Standalone `wlan_drv_gen4m_6855.ko` only (no `boot_a` change):** **module reload only** is technically sufficient — `wlan_drv_gen4m_6855.ko` (loaded as `wlan_6855_axi`, `refcnt=0` when idle) keeps identical size (`5188416 B`), symbols, `.modinfo`, and vermagic, changing only 1 byte at `qmHandleRxReplay+0x242` (`tbz w8, #0x1` → `#0x4`) and `(QM WARN)` → `(QM TRACE)`. Because unloading `wlan_6855_axi` drops live Wi-Fi (and `hci_mtk_stp` declares `softdep pre: wlan_drv_gen4m_6855`), ensure non-Wi-Fi fallback access (`usb0` or local console) before running a reload.
  - **Both** reboot and standalone module reload are **separate explicit owner decisions** after verified staging.

```sh
# Option A (RECOMMENDED after section 3 flash) — SEPARATE OWNER APPROVAL REQUIRED:
sudo systemctl reboot

# Option B (ONLY if boot_a was NOT flashed and non-Wi-Fi fallback access is open)
# — SEPARATE OWNER APPROVAL REQUIRED:
sudo nmcli radio wifi off && \
sudo modprobe -r wlan_6855_axi && \
sudo modprobe wlan_drv_gen4m_6855 && \
sudo nmcli radio wifi on
```

## 5. Post-flash verification (read-only after reboot/reload)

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
4. Module health (and optional stage-11 Wi-Fi check if section 3b ran): confirm `117/117` `.ko` under `/lib/modules/7.3.8-g7422c739310e`, `pvrsrvkm_mt6855` loaded, `/proc/pvr/status` healthy (`HWR=0`), and `wlan0` / `hci0` / `wwan0` up. If section 3b was installed:
   ```sh
   strings /lib/modules/7.3.8-g7422c739310e/extra/wlan_drv_gen4m_6855.ko | grep 'Drop BC replay packet'
   # Expect exactly 1 line containing "(QM TRACE)" and 0 containing "(QM WARN)"
   cat /proc/net/wlan/dbgLevel | grep -i 'QM'   # expect 0x17: 0x03 (TRACE masked off)
   ```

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

To roll back only the stage-11 Wi-Fi module (if section 3b was installed): restore `/var/backups/kingkong11-ota/wlan_drv_gen4m_6855.ko.pre-stage11` to `/lib/modules/7.3.8-g7422c739310e/extra/wlan_drv_gen4m_6855.ko`, run `sudo depmod -a 7.3.8-g7422c739310e`, and reload/reboot with separate owner approval. To re-enable the replay log temporarily without replacing the module, write `0x17:0x13` to `/proc/net/wlan/dbgLevel`.

If Linux is unreachable after a bad flash, recover out-of-band via the Preloader (`0e8d:2000`) using `flash-kingkong11.sh` / Antumbra (`-b libusb`, single operation per 10 s power reset) with a verified `boot_a` rollback image. Never relock the bootloader and never touch calibration or modem partitions.

## 7. Gated Wi-Fi patch rebuild reference

`Documentation/kingkong-11/wlan-quiet-rx-replay.diff` (`WLAN_QUIET_RX_REPLAY=1`) is already built and vermagic-verified in `out/dist-next-119-stage11/wifi-modules-stage11/` (scratch-only, never installed or loaded). To rebuild from scratch against a future kernel tree, run `scripts/build-mt6855-wifi.sh` with `WLAN_QUIET_RX_REPLAY=1` (opt-out: `WLAN_QUIET_RX_REPLAY=0`; runtime toggle without rebuilding: `/proc/net/wlan/dbgLevel` `0x17:0x13`).

## 8. Post-soak maintenance sequence (separate owner approvals)

> **DO NOT execute any step below during the active `#119` soak.** Each step requires its **own separate explicit owner approval**, must be executed in order `(a) -> (b) -> (c) -> (d)`, and must be verified before requesting approval for the next step. Never combine steps into a single unattended script and never pass `--reboot` to the updater.

### 8.0 One-command soak-milestone hand-off (read-only, no service/timer installed)

At or after `2027-01-01T07:16:32Z` (or earlier if an attributed reset fires), generate the combined soak verdict (`PASS` / `INCONCLUSIVE` / `RESET_ATTRIBUTED`) and `8/8` pre-flight gate result in one read-only command:

```sh
sudo -n env PYTHONDONTWRITEBYTECODE=1 python3 Documentation/kingkong-11/kingkong-11-soak-report \
  --dry-run \
  --with-preflight \
  --target-milestone-utc 2027-01-01T07:16:32Z \
  --preflight-dist-dir out/dist-next-119-stage11 \
  --preflight-out-dir out \
  --preflight-modules-dir /lib/modules/7.3.8-g7422c739310e \
  --preflight-rollback-dir /root \
  --preflight-slot a
```

Add `--json` for machine parsing or `--exit-code` (`0=PASS`, `1=FAIL`/`RESET_ATTRIBUTED`/preflight-`FAIL`, `2=INCONCLUSIVE`). Proceed to step `(a)` only after reviewing `handoff_soak_outcome`, `handoff_preflight_result`, and `handoff_ready_for_owner_window=True`.

> **Default-bundle warning:** always pass the explicit `--preflight-dist-dir out/dist-next-119-stage11` flag (and `--preflight-modules-dir /lib/modules/7.3.8-g7422c739310e`). Omitting `--preflight-dist-dir` silently falls back to the stale `out/dist` bundle (`7.3.8-g207d2909935a` `modules.tar.gz`, `boot.img` carrying redundant `ramoops.mem_address` / `ramoops.mem_size`, and omits `modules_dir`), returning `handoff_preflight_result: FAIL failed_gates=boot_img` (`handoff_ready_for_owner_window: False`) even when the staged bundle passes `8/8`. `kingkong-11-soak-report` now prints a loud warning when `--preflight-dist-dir` is omitted or does not point to `out/dist-next-119-stage11`.

> **Milestone reached (`2027-01-01T07:16:32Z` passed; `#119` soak acceptance criterion met):**
>
> Re-verified read-only on `7.3.8-g7422c739310e` (boot id prefix `c0ec119f`) at `2027-01-01T07:28:01Z` (after supervisor verification at `2027-01-01T07:25Z`):
> - **Verdict:** `PASS` (`handoff_soak_outcome: PASS`, `handoff_milestone_target: 2027-01-01T07:16:32Z reached=True`, `remaining=0s`).
> - **Samples & uptime:** `190` (`stage4=3`, `stage5=187`, `parse_errors=0`, `out_of_order=0`), `distinct_boot_ids: 1 (c0ec119f)`, `longest_run: max_uptime_s=172869 (48.02h)`, `wall_span_s=172149 (47.82h)`, `2026-12-30T07:28:33Z..2027-01-01T07:17:42Z`, `gaps: large=0 drift=0`.
> - **Reset & alert counters:** `reset_detected=0`, `alert_samples=0`, `inline_alerts=0`, `external_alerts=0`, `wdt_nonzero=0`, `pstore_fs_nonzero=0`, `pstore_systemd_inc=0`, `boot_diag_alerts=0`, `boot_diag_stale=0`, `uptime_regressions=0`, `pstore_live: fs=0 systemd=3`.
> - **Health:** `failed_units_max=0`, `mm_not_ok=0`, `mm_unregistered=0`, `wwan0_rx=2507089->2507313` (`delta=224`, `rx_errors=0`), `wwan0_tx=37052->37452` (`delta=400`, `tx_errors=0`).
> - **Pre-flight (explicit §8.0 flags):** `handoff_preflight_result: PASS failed_gates=none` (`8/8`), `handoff_ready_for_owner_window: True`.
> - **Warning:** `journal_disk_crit(101.1%)` (`used=517.8MiB/512M`, `unclean=5`, `keep_free_ok=True`, `sync=5s`).
> - **Status:** the `>= 48 h` soak acceptance criterion of `#119` is **met**. Issue `#119` stays **OPEN** until the owner decides closure alongside the maintenance window. Steps `(a) -> (b) -> (c) -> (d)` below each remain a **separate explicit owner approval** and **must execute in order**.

### Step (a): `journald` drop-in install + `systemd-journald` restart

- **Why step (a) matters (journal pressure finding):** live persistent journal usage has reached critical pressure — `status=crit used=517.8MiB/512M (101.1%) source=journalctl unclean=5 keep_free_ok=True sync=5s`. The live drop-in is still `SystemMaxUse=512M`; the proposed `SystemMaxUse=2G` (`journald-persistent-next.conf`) is **not** installed. Evidence retention for any future reset is therefore capped at the current `512M` window until the owner approves step `(a)`.
- **Approval requirement:** **SEPARATE OWNER APPROVAL REQUIRED** for `SystemMaxUse=2G` / `SyncIntervalSec=5s` (UFS write wear) **and** restarting `systemd-journald`.
- **Apply commands:**
  ```sh
  # OWNER APPROVAL REQUIRED: back up live drop-in, install SystemMaxUse=2G, restart journald
  sudo install -d -m 0700 /var/backups/kingkong11-ota && \
  sudo cp -a /etc/systemd/journald.conf.d/99-kingkong11-persistent.conf \
    /var/backups/kingkong11-ota/99-kingkong11-persistent.conf.pre-stage12 && \
  awk '/99-kingkong11-persistent\.conf" <<'\''EOF'\''/{f=1; next} f && /^EOF$/{exit} f{print}' \
    Documentation/kingkong-11/kingkong-11-rootfs-sync \
    > Documentation/kingkong-11/journald-persistent.conf && \
  sudo install -m 0644 Documentation/kingkong-11/journald-persistent.conf \
    /etc/systemd/journald.conf.d/99-kingkong11-persistent.conf && \
  sudo systemctl restart systemd-journald
  ```
- **Verification command:**
  ```sh
  systemctl is-active systemd-journald && \
  sudo -n env PYTHONDONTWRITEBYTECODE=1 python3 Documentation/kingkong-11/kingkong-11-soak-report --dry-run | grep '^journal_pressure:' && \
  sudo -n env PYTHONDONTWRITEBYTECODE=1 python3 Documentation/kingkong-11/kingkong-11-preflight-gate \
    --dry-run \
    --dist-dir out/dist-next-119-stage11 \
    --out-dir out \
    --modules-dir /lib/modules/7.3.8-g7422c739310e \
    --rollback-dir /root \
    --slot a | grep 'journald_dropin:'
  # Expect journal_pressure status=ok (~22.9% of 2G) and PASS journald_dropin with pending_next_diff=none.
  ```
- **Rollback:**
  ```sh
  # OWNER APPROVAL REQUIRED: restore 512M drop-in and restart systemd-journald
  sudo install -m 0644 /var/backups/kingkong11-ota/99-kingkong11-persistent.conf.pre-stage12 \
    /etc/systemd/journald.conf.d/99-kingkong11-persistent.conf && \
  cp -a /var/backups/kingkong11-ota/99-kingkong11-persistent.conf.pre-stage12 \
    Documentation/kingkong-11/journald-persistent.conf && \
  sudo systemctl restart systemd-journald
  ```
  (Note: keep `kingkong-11-rootfs-sync` aligned with `journald-persistent-next.conf` in-repo if rolling back only temporarily, or revert both in git if abandoning `SystemMaxUse=2G`.)

### Step (b): Optional standalone `wlan_drv_gen4m_6855.ko` swap + module reload

- **Requirement:** **Non-Wi-Fi fallback access (`usb0` SSH or local console) MUST be open and verified** before unloading `wlan_6855_axi` (which drops live Wi-Fi; `hci_mtk_stp` also declares `softdep pre: wlan_drv_gen4m_6855`). Skip this step if you prefer loading the module during step `(d)`'s reboot instead.
- **Approval requirement:** **SEPARATE OWNER APPROVAL REQUIRED** for swapping `/lib/modules/7.3.8-g7422c739310e/extra/wlan_drv_gen4m_6855.ko` (section `3b`) **and** for the live module reload (section `4` Option B).
- **Apply commands:** run section `3b` first, then (with non-Wi-Fi fallback open) run section `4` Option B (`sudo nmcli radio wifi off && sudo modprobe -r wlan_6855_axi && sudo modprobe wlan_drv_gen4m_6855 && sudo nmcli radio wifi on`).
- **Verification command:**
  ```sh
  strings /lib/modules/7.3.8-g7422c739310e/extra/wlan_drv_gen4m_6855.ko | grep 'Drop BC replay packet' && \
  cat /proc/net/wlan/dbgLevel | grep -i 'QM' && \
  nmcli -f DEVICE,TYPE,STATE dev status && \
  sudo -n env PYTHONDONTWRITEBYTECODE=1 python3 Documentation/kingkong-11/kingkong-11-preflight-gate \
    --dry-run --dist-dir out/dist-next-119-stage11 --out-dir out \
    --modules-dir /lib/modules/7.3.8-g7422c739310e --rollback-dir /root --slot a | grep 'modules_dir:'
  # Expect 1x "(QM TRACE)", 0x "(QM WARN)", QM 0x17: 0x03, wlan0 connected, PASS modules_dir (117/117).
  ```
- **Rollback:**
  ```sh
  # OWNER APPROVAL REQUIRED (over non-Wi-Fi fallback): restore pre-stage11 module and reload
  sudo install -m 0644 /var/backups/kingkong11-ota/wlan_drv_gen4m_6855.ko.pre-stage11 \
    /lib/modules/7.3.8-g7422c739310e/extra/wlan_drv_gen4m_6855.ko && \
  sudo depmod -a 7.3.8-g7422c739310e && \
  sudo nmcli radio wifi off && \
  sudo modprobe -r wlan_6855_axi && \
  sudo modprobe wlan_drv_gen4m_6855 && \
  sudo nmcli radio wifi on
  ```
  (Runtime logging toggle without replacing the module: write `0x17:0x13` to `/proc/net/wlan/dbgLevel`.)

### Step (c): `boot_a` flash of the stage-11 bundle

- **Approval requirement:** **SEPARATE OWNER APPROVAL REQUIRED** before running the section `3` `kingkong-11-kernel-update` write to `PARTLABEL=boot_a` (without `--reboot`).
- **Important step `(b)` interaction:** `out/dist-next-119-stage11/modules.tar.gz` intentionally carries the **pre-patch** `wlan_drv_gen4m_6855.ko`. If step `(b)` ran earlier and you want to keep the quiet-RX-replay module across the upcoming reboot, re-run section `3b` (stage only, no reload needed) **after** section `3` and **before** step `(d)`'s reboot.
- **Apply command:** run the exact section `3` command (no `--reboot`).
- **Verification command:**
  ```sh
  sudo -n /usr/local/sbin/kingkong-11-kernel-update \
    --verify-only \
    --boot /home/user/github_repos/linux-mediatek-mt6855/out/dist-next-119-stage11/boot.img \
    --modules-root /lib/modules \
    --slot a && \
  sudo -n ls -la /var/backups/kingkong11-ota/boot_a.prev.img
  # Expect "VERIFY-ONLY OK" and readable boot_a.prev.img (do not print checksums).
  ```
- **Rollback:** follow section `6` verbatim (restore `/root/boot_a-rollback-7.3.8-g7422c739310e.img`, preferred, or `/var/backups/kingkong11-ota/boot_a.prev.img` via `kingkong-11-kernel-update` without `--reboot`; separate owner approval for the restore flash and for any reboot).

### Step (d): Separate reboot decision

- **Approval requirement:** **SEPARATE OWNER APPROVAL REQUIRED** for `sudo systemctl reboot` (section `4` Option A).
- **Verification command:** execute all read-only checks in section `5` (`boot_id`, `uname -r`, `/proc/cmdline` single 6-key `ramoops.*` tail with `ecc=1`, `dmesg`, `/sys/fs/pstore`, `mtk-wdt/status`, `systemctl --failed`, core services, `wwan0`, `kingkong-11-soak-report --dry-run`, `117/117` `.ko` + `/proc/pvr/status`, and the `Drop BC replay packet` check if stage-11 Wi-Fi is staged).
- **Rollback:** if the reboot regresses or fails to stabilise, follow section `6` to restore `/root/boot_a-rollback-7.3.8-g7422c739310e.img` (in-OS if Linux is reachable, or out-of-band via Preloader `0e8d:2000` / Antumbra if unreachable), then reboot with separate owner approval. Never relock the bootloader and never touch calibration or modem partitions.
