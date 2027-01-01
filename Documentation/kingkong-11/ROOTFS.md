# Cubot KingKong 11 (`kingkong-11`, MT6855) Persistent Debian Rootfs

Target hardware: Cubot KingKong 11 (`KINGKONG_11` / `KINGKONG_11_EEA`, internal
codename `mb017`, MediaTek MT6855 / Dimensity 7025, 256 GB UFS).

Reference pattern: `linux-qualcomm-sm8350/Documentation/oneplus-lemonadep/ROOTFS.md`.

## Partition Layout

Stock UFS LUN2 (`/dev/sdc`, `logical_block_size = 4096`, `62,480,384` 4 KiB
LBAs = `499,843,072` 512 B sectors) ships with 65 GPT entries:

| Partition | GPT Name | Start (4 KiB LBA) | Size | Notes |
|---|---|---|---|---|
| `sdc63` | `super` | `358400` | 12 GiB | Stock Android dynamic partitions (untouched) |
| `sdc64` | `userdata` | `3504128` | ~225 GiB -> ~209 GiB -> **~17 GiB** (`16.957 GiB`) | Stock Android userdata; **never wiped**, tail shrunk 4 MiB aligned (`LBA 3504128..7949311`) |
| `sdc66` | `linux` | `7949312` | 16 GiB -> **208 GiB** (`208.004 GiB`) | Persistent Debian arm64 `ext4` rootfs (`PARTLABEL=linux`, `LBA 7949312..62476279`, 4 MiB aligned) |
| `sdc65` | `flashinfo` | `62476280` | 16 MiB | Stock MTK flashinfo tail partition (untouched, `LBA 62476280..62480375`) |

Notes:
- Stock GPT header sets `num_partition_entries = 65` while `first_usable_lba = 34`
  (LBAs `2..33` hold 131,072 bytes = room for 1024 entries). Expanding the GPT
  entry count from `65` to `128` adds slot 66 (`PARTLABEL=linux`, Linux
  filesystem type GUID `0FC63DAF-8483-4772-8E79-3D69D8477DE4`) in-place without
  moving any existing partition.
- Raw primary GPT (LBAs `0..33`) and backup GPT (last 33 LBAs) are backed up on
  the build host with SHA-256 sums before any GPT modification.
- `userdata` (`sdc64`) is NEVER formatted or wiped; only its GPT tail is trimmed
  (4 MiB aligned), leaving `sdc64` non-zero and non-overlapping `sdc66`.
- Because `sdc65` (`flashinfo`) occupies the final 16 MiB before the backup GPT
  (`LBA 62476280..62480375`), zero unallocated LBAs exist after `sdc66`. Growing
  `sdc66` beyond its initial 16 GiB allocation is handled offline via
  [kingkong-11-rootfs-grow](kingkong-11-rootfs-grow) (see below).

## Boot Flow (`boot_a` + `switch_root`)

`boot_a` packs the mainline MT6855 kernel (`Image.gz`) and the BusyBox
bring-up/rescue initramfs (`initramfs.cpio.lz4`) with a 64 MiB AVB 1.0 hash
footer (Android header v4), booting against untouched stock `vendor_boot_a` +
`dtbo_a`.

Build with persistent rootfs enabled:

```sh
./build-kingkong11.sh \
  --authorized-keys ~/.ssh/id_ed25519.pub \
  --root PARTLABEL=linux
```

This appends `root=PARTLABEL=linux rootfstype=ext4 rw rootwait` to the `boot.img`
command line (after the stock LK-injected `root=/dev/ram`, which `/init.omnipha`
explicitly ignores).

### Runtime sequence in `/init.omnipha`

1. Mounts `/proc`, `/sys`, `/dev`, `/dev/pts`, `/run` (`tmpfs`),
   `/sys/kernel/config`, and `/sys/fs/pstore` (copying any pstore records into
   `/run/pstore/`).
2. Runs `/sbin/gadget-setup.sh` to bind the composite USB-C gadget
   (`musb-hdrc.1.auto`: CDC-ECM `usb0` at `172.16.42.1/24` + CDC-ACM `/dev/ttyGS0`).
   This link stays up seamlessly across `switch_root`.
3. Parses `/proc/cmdline` for the last `root=` token (ignoring `root=/dev/ram`).
4. When a persistent root (`PARTLABEL=linux`, `PARTUUID=...`, or `/dev/...`) is
   present:
   - Arms `/dev/watchdog0` (`mtk_wdt`, `timeout=600s`) as a mount-time failsafe.
   - Polls `/sys/class/block/*/uevent` for `PARTNAME=linux` (up to 15 s when
     `rootwait` is set).
   - Mounts the partition `rw` on `/mnt` and verifies `/mnt/sbin/init` (or
     `/mnt/init`) is executable.
   - Disarms `/dev/watchdog0` cleanly via magic close (`'V'`, returning
     `mtk_wdt` to `state=inactive`) and closes the watchdog fd before
     `switch_root`.
   - Saves `dmesg` to `/run/pstore/live-dmesg.txt`, moves `/run`, `/proc`,
     `/sys`, `/dev` into `/mnt`, and executes `exec switch_root /mnt /sbin/init`.
5. **Failed-mount fallback:** If `PARTLABEL=linux` is absent, fails to mount, or
   lacks an executable `init`, `/init.omnipha` logs the exact reason to
   `/dev/kmsg`, `/dev/tty0`, and `/run/pstore/root-mount.log`, unmounts `/mnt`,
   starts `udhcpd` + Dropbear SSH (`172.16.42.1:22`), disarms the watchdog once
   rescue USB networking/serial is up, dumps `expdb` + `/tmp/boot-snapshot.txt`,
   and drops into the rescue shell on `/dev/ttyGS0` + SSH.

## Userspace Stack (Debian arm64 + Omnipha `keel` / `deck` / `rudder`)

- Base: Debian arm64 (`forky`) bootstrapped on the build host via `mmdebstrap`.
- Init & networking: `systemd-sysv`, `dbus`, `udev`, `upower` (`upowerd`, required for `deck`'s top-panel battery percentage & charging icon via `org.freedesktop.UPower`, `#62`), `systemd-networkd`
  (managing `usb0` `172.16.42.1/24` + built-in DHCP server `.2..20`, no
  router/DNS advertised), `openssh-server` (key-only), `sudo`, `seatd`.
  - `kingkong-11-rootfs-sync` enables `upower.service`, orders `deck.service`
    after it via `/etc/systemd/system/deck.service.d/30-upower.conf`, and sets
    `show-battery-percentage=true` in `/etc/dconf/db/local.d/10-kingkong11-battery`.
- Omnipha UI stack (built from `omnipha/keel`, `omnipha/deck`,
  `omnipha/rudder`; never Debian `phosh`/`phoc`/`squeekboard`):
  - `keel` (Wayland compositor) configured in `/etc/deck/keel.ini` for
    `[output:DSI-1]` at `scale = 2` (logical `540x1200` on the `1080x2400`
    `ICNL9922C` panel).
  - `deck` (`deck.service` running as uid `1000` user `user` on `tty7` via
    `seatd`).
  - `rudder` (on-screen keyboard).
  - Because MT6855 currently has no mainline 3D GPU driver, `deck.service` runs
    with `WLR_RENDERER=pixman`, `WLR_NO_HARDWARE_CURSORS=1`,
    `LIBGL_ALWAYS_SOFTWARE=1`, and `GSK_RENDERER=cairo` on top of the native
    `mediatek-drm` `/dev/dri/card0` KMS output (`WLR_LIBINPUT_NO_DEVICES=1` is
    kept as a headless-boot fallback; with `chipone_icnl9922c` loaded, `keel`
    opens `/dev/input/event0` directly for live touch input).
- Onboard WiFi & touch (staged in `/vendor/firmware/` outside git):
  - MT6631 CONNAC 1.x (`#13`, closed): 5 out-of-tree modules built via
    `scripts/build-mt6855-wifi.sh`, auto-loaded at boot via
    `/etc/modules-load.d/kingkong11-wifi.conf` with board NVRAM from stock
    `nvram` (`WIFI_NVRAM.bin`), managed by `NetworkManager` + `wpa_supplicant`
    (`usb0`/`p2p0`/`p2p1` unmanaged, `wifi.scan-rand-mac-address=no`,
    `wifi.powersave=2`).
  - Chipone `ICNL9922C` TDDI touchscreen (`#14`): in-tree `chipone_icnl9922c.ko`
    uploads `/vendor/firmware/chipone_firmware.bin` (`72,816 B`) over SPI3 on
    cold boot and exposes `/dev/input/event0` (`1080x2400`, 10 MT-B slots).
- Reconciler & verification helpers:
  - [kingkong-11-rootfs-sync](kingkong-11-rootfs-sync) (reconciles rootfs
    config, installs helpers into `/usr/local/sbin/`).
  - [kingkong-11-kernel-update](kingkong-11-kernel-update) (on-device OTA
    `boot_a` updater with header v4 + 64 MiB AVB 1.0 verification).
  - [`tools/mt6855-extract-pvr-ddk.sh`](../../tools/mt6855-extract-pvr-ddk.sh)
    (installed at `/usr/local/sbin/mt6855-extract-pvr-ddk.sh`; read-only
    re-stage of the 11 PowerVR DDK `1.15@6133110` userspace blobs +
    `rgx.fw`/`rgx.sh` from `PARTLABEL=super` into `/opt/pvr-ddk-1.15/` +
    `/lib/firmware/powervr/` with SHA-256 and zero-write verification;
    `/usr/local/sbin/kingkong11-gpu-init` runs `--check` at boot and warns
    with the re-stage command if blobs are missing or mismatched after a
    rootfs rebuild/re-sync).
  - [kingkong-11-ufs-verify](kingkong-11-ufs-verify) (read-only session, UFS,
    watchdog, RNG, display, touch, WiFi, and `journald` verification).
  - [kingkong-11-rootfs-grow](kingkong-11-rootfs-grow) (offline GPT + `ext4`
    rootfs grower with primary/backup GPT backup, disjoint SHA-256 verified
    relocation, `e2fsck`, and `resize2fs`).

### Hostname (`KK11_HOSTNAME`, `#121`)

- Default: `mb017` (live device renamed from `kingkong-11` on `2027-01-01`).
- Single env var `KK11_HOSTNAME="${KK11_HOSTNAME:-mb017}"` in:
  - `build-kingkong11.sh`: initramfs `/etc/hostname` and `/init.omnipha` `hostname` call (validated against `^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$`).
  - [kingkong-11-rootfs-sync](kingkong-11-rootfs-sync): `/etc/hostname` and `/etc/hosts` loopback alias entry.
- Unchanged project names: `DTB_REL`, `DTB_BASENAME`, service names, package names, and `kingkong-11-*` unit/helper names.
- Verification: `python3 -B -m unittest Documentation/kingkong-11/tests/test_rootfs_sync.py -v`.

### Session Stability (PAM/logind Readiness & VT7 Recovery)

- Reconciled by [kingkong-11-rootfs-sync](kingkong-11-rootfs-sync) and checked
  by [kingkong-11-ufs-verify](kingkong-11-ufs-verify):
  - `/etc/systemd/system/systemd-logind.service.d/10-kingkong11-dbus.conf`:
    orders `systemd-logind` `After=dbus.service` with `PartOf=dbus.service` so
    a `dbus.service` restart cannot leave `logind` wedged on a closed D-Bus
    socket (`Transport endpoint is not connected`).
  - `/usr/local/sbin/kingkong-11-deck-prestart` (`ExecStartPre=+` in
    `deck.service.d/10-kingkong11.conf`): verifies `dbus.service` and
    `systemd-logind.service` over both Varlink and D-Bus with exponential
    backoff (restarting wedged `logind` if needed), verifies `/run/seatd.sock`,
    and switches the active VT to `tty7` (`chvt 7`) before `PAMName=login`
    and `keel` start.
  - `/usr/local/sbin/kingkong-11-deck-session` (`ExecStart` wrapper): checks
    `XDG_RUNTIME_DIR` ownership/writability, retries `/run/user/<uid>` with
    backoff if `pam_systemd` `CreateSession` failed transiently, and exits `75`
    without launching `keel` if unavailable.
  - `/usr/local/sbin/kingkong-11-deck-poststart` (`ExecStartPost=+`): keeps
    active VT on `tty7` until `keel` and `/run/user/1000/wayland-0` are live.
  - `deck.service.d/10-kingkong11.conf` uses exponential restart backoff
    (`RestartSec=2s`, `RestartSteps=5`, `RestartMaxDelaySec=30s`) instead of a
    tight 5 s crashloop.
  - `/etc/systemd/system/serial-getty@ttyGS0.service.d/10-kingkong11-udc.conf`
    and [kingkong-11-ttygs0-getty](kingkong-11-ttygs0-getty) (`/usr/local/sbin/kingkong-11-ttygs0-getty`,
    issue `#79`): clears `TTYPath=`, sets `TTYReset=no` / `TTYVHangup=no` /
    `StandardInput=null` / `StandardOutput=journal`, and waits on
    `/sys/class/udc/*/state` (`POLLPRI`) until a USB host reaches `configured`
    before `exec`ing `agetty` on `ttyGS0`. Keeps `console=ttyGS0,115200n8`,
    `ttyGS0` getty when attached, and `usb0` CDC-ECM SSH intact while
    preventing `/dev/console` `flock` deadlocks when UDC is `not attached`.
    - Isolated regression suite (mocked `unittest` + temporary-root `kingkong-11-rootfs-sync`
      idempotency in [tests/test_ttygs0_getty.py](tests/test_ttygs0_getty.py) and
      [tests/test_rootfs_sync.py](tests/test_rootfs_sync.py); no root, hardware, or live
      sysfs/tty/service access — not a substitute for physical host-attached USB testing):
      ```sh
      python3 -B -m unittest discover -s Documentation/kingkong-11/tests -v
      ```

### Unlock & Lockscreen (2026-12-13, no lock, no PIN)

- Owner policy: no lock, no PIN for development. Achieved by two dconf keys
  (no `deck -U` needed, `GDMSESSION=phosh` in `deck.service` makes
  `phosh_shell_started_by_display_manager()` return true at startup, skipping
  `phosh_shell_lock()`):
  - `/mobi/phosh/shell/lockscreen/require-unlock` = `false`
  - `/mobi/phosh/shell/lock-screen` = `false`
- Persisted via `/etc/systemd/system/deck.service.d/20-unlocked.conf`
  (`Environment=GDMSESSION=phosh`) + `~/.local/share/applications/
  mobi.phosh.Shell.desktop` (`Exec=/usr/libexec/deck -U`) so both the service
  start path and the gnome-session `mobi.phosh.Shell.desktop` path launch
  unlocked.
- Note: `phosh-pin-tool` requires `org.freedesktop.home1` (systemd-homed,
  not installed); direct `dconf write` under
  `DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus` is the working
  route.
- Verified: screenshot `images/screen-unlocked-session-2026-12-13.png`
  (grim `WAYLAND_DISPLAY=wayland-0` as `user`) shows the app-grid home, no
  lockscreen, no PIN pad. Preceded by `images/screen-lockscreen-time-correct-
  2026-12-13.png` (slide-up lockscreen only, no PIN, correct clock).

### Screen Idle Blank (2026-12-14, 5 min, black only, wake on input)

- Owner request: after 5 min of inactivity the panel goes **black** (no lock
  screen, no suspend, no power-save mode); touch or keypress turns it back on.
- Root cause of the first attempt failing: the `deck`/`keel` blanking path
  (`org.gnome.desktop.session idle-delay` → screensaver → power-save) does
  **DPMS-off** on the DRM output. `keel` ignores touch while the output is
  disabled ("Touch down ignored since output is disabled (activity notified)"),
  so the screen could not be woken by touch — only the power key had a wake
  path, and it was not delivered on this device.
- Solution: user-space daemon `kingkong11-screen-idle` (`/usr/local/sbin/`,
  systemd `kingkong11-screen-idle.service`) blanks via the **PWM backlight**
  (`brightness = 0`, `max 1023`) while the DRM output stays `On`, and restores
  the saved brightness on any input from `/dev/input/event*`. Input is read
  directly with `evdev`, so no `uinput` module is needed (not present).
  Timeout via `KINGKONG11_SCREEN_IDLE_S` (default `300`).
- Compositor blanking disabled so it cannot fight the daemon:
  `idle-delay = 0`, `idle-activation-enabled = false`, `lock-enabled = false`,
  `idle-dim = false`, `require-unlock = false` (all `dconf` in the `user`
  session; `sleep-inactive-*-type = nothing` was already set).
- Verified: `brightness 805 → 0` after the timeout with `dpms` still `On`;
  `SIGUSR1`/input restores `805`; `systemctl is-active` green.

### Time Sync

- MT6855 has a working PMIC RTC: `/dev/rtc0` (`mt6685-rtc`), kernel config
  `CONFIG_RTC_HCTOSYS=y` with `rtc0` — the clock is set from RTC at boot,
  before network. Measured 2026-12-21: time survived a reboot correctly;
  earlier `no RTC` notes from 2026-12-13 were wrong (the RTC driver was
  likely not yet up in that kernel).
- `chrony` (`4.9-3`, `chrony.service` enabled + active) does NTP sync
  (`NTPSynchronized=yes`, stratum 3); `systemd-timesyncd` removed (`rc`,
  `not-found`) because it stayed unsynced with `wlan0` managed by
  NetworkManager (`#120`). `kingkong-11-rootfs-sync` enables
  `chrony.service`/`chronyd.service` (`multi-user.target.wants`), falls back
  to `systemd-timesyncd.service` only if chrony is absent, and removes a
  dangling `sysinit.target.wants/systemd-timesyncd.service` symlink inside
  `${ROOT}`. No custom NTP server needed on the build host.
- Legacy on-device helper: `kingkong11-time-sync.service` (SNTP client with
  `last-epoch` cache, hosts `172.16.42.18:12323`/`192.168.178.173:12323`)
  is enabled but redundant; the host NTP server it depended on was removed
  2026-12-21. Safe to disable.
- Timezone: `Europe/Berlin` via `timedatectl`.

## On-Device OTA Kernel Updates (`kingkong-11-kernel-update`)

Once running from `PARTLABEL=linux`, kernel updates can be applied directly
on-device over USB-C (`usb0`) or WLAN (`wlan0`) without entering Preloader:

```sh
sudo /usr/local/sbin/kingkong-11-kernel-update \
  --boot /tmp/boot.img \
  --modules /tmp/modules.tar.gz \
  --sha256sums /tmp/SHA256SUMS \
  --reboot
```

`kingkong-11-kernel-update`:

1. Verifies SHA-256 against `SHA256SUMS`, validates Android Boot Image header
   v4, exact 64 MiB AVB 1.0 `AVBf`/`AVB0` hash footer (required by stock
   `vbmeta_a`), and `panic=` recovery safety (unless `--allow-no-panic`).
2. Backs up prior `boot_a` to `/var/backups/kingkong11-ota/boot_a.prev.img`.
3. **Watchdog flash-path guard:** stops `kingkong-11-watchdog.service` (sending
   magic close `'V'` to `/dev/watchdog0`) and verifies
   `/sys/class/watchdog/watchdog0/state == inactive` before touching
   `/usr/lib/modules` or `/dev/disk/by-partlabel/boot_a` (refusing to flash if
   the hardware watchdog remains active, unless `--allow-armed-watchdog` is
   explicitly passed). On completion without `--reboot` (or on error prior to
   reboot), automatically restarts `kingkong-11-watchdog.service` and verifies
   `state == active`. (Preloader/Antumbra USB flashing via `flash-kingkong11.sh`
   runs inside Preloader/DA2 outside Linux where DA2 manages TOPRGU directly.)
4. Installs `/usr/lib/modules/<krel>` (strictly below `modules/<krel>/` with
   normalized `root:root` `0755`/`0644` permissions so `/usr/lib` metadata is
   never touched) and runs `depmod -a <krel>` when `--modules` is supplied.
5. Writes **ONLY `boot_a`** (`/dev/disk/by-partlabel/boot_a`, leaving stock
   `vendor_boot_a` and `dtbo_a` untouched), verifies readback SHA-256 directly
   from UFS, records `/boot/SHA256SUMS`, and reboots cleanly when `--reboot` is
   set (systemd then re-arms `kingkong-11-watchdog.service` on the new boot).

### Hardware Watchdog Keepalive (`kingkong-11-watchdog.service`, Issue `#22`)

- Reconciled by [kingkong-11-rootfs-sync](kingkong-11-rootfs-sync) via
  [kingkong-11-watchdog](kingkong-11-watchdog) (`/usr/local/sbin/kingkong-11-watchdog`)
  and `/etc/systemd/system/kingkong-11-watchdog.service` (`WantedBy=sysinit.target`).
- Arms mainline `mtk_wdt` (`/dev/watchdog0`, TOPRGU `0x1c007000`, `WDT_MAX_TIMEOUT=31s`)
  with a `60 s` userspace timeout and `15 s` `WDIOC_KEEPALIVE` interval
  (`OOMScoreAdjust=-900`, `SCHED_RR` priority `50`):
  - **Kernel hang / hard lockup:** TOPRGU hardware counter expires in `<= 31 s`
    and resets the SoC cleanly back to Debian.
  - **Userspace / keepalive hang (`SIGSTOP` / `SIGKILL` without `'V'`):** kernel
    stops reloading TOPRGU after `60 s`, resetting the SoC back to Debian.
  - **Clean stop (`SIGTERM` / reboot / OTA flash):** daemon writes magic close
    `'V'` and closes `/dev/watchdog0`, disarming TOPRGU (`state=inactive`).

Verify persistent rootfs, watchdog, entropy, display, touch, WiFi, `journald`
boots, and `deck.service` state at any time with:

```sh
/usr/local/sbin/kingkong-11-ufs-verify
```

## Growing `PARTLABEL=linux` Offline (`kingkong-11-rootfs-grow`, Issue `#15`)

Because `sdc65` (`flashinfo`, 16 MiB) sits directly after `sdc66` (`linux`) at
the end of `/dev/sdc`, there is no free gap after `sdc66`.
[kingkong-11-rootfs-grow](kingkong-11-rootfs-grow) automates growing `sdc66`
offline from rescue initramfs:

1. Inspect the exact plan read-only on the live system:
   ```sh
   /usr/local/sbin/kingkong-11-rootfs-grow --dry-run
   ```
2. Back up raw primary (`LBAs 0..33`) and backup (last `33` LBAs) GPT to the
   build host with SHA-256 sums.
3. Boot rescue initramfs (a `boot_a` image built without `--root` using
   `./build-kingkong11.sh --skip-kernel --skip-dtb --no-modules --authorized-keys ~/.ssh/id_ed25519.pub`),
   stage `python3` + `e2fsck` + `resize2fs` + `dumpe2fs` + `partx` +
   `kingkong-11-rootfs-grow` from a read-only mount of `/dev/sdc66` into a
   tmpfs chroot (`/tmp/grow-root`), unmount `/dev/sdc66`, and run:
   ```sh
   chroot /tmp/grow-root /usr/local/sbin/kingkong-11-rootfs-grow \
     --apply --backup-dir /backup
   ```
   The helper refuses `--apply` if any `/dev/sdc*` partition is mounted, backs
   up raw primary/backup GPT, runs `e2fsck -f -p`, copies the existing `ext4`
   image to the new 4 MiB aligned start LBA (completely disjoint from the old
   image for `>= 16 GiB` growth) with full UFS readback SHA-256 verification
   **before** modifying the GPT, updates primary + backup GPT CRCs atomically,
   reloads kernel partitions (`BLKRRPART`), runs `e2fsck -f -p` ->
   `resize2fs` -> `e2fsck -f -p`, and verifies MBR, `userdata` head, and
   `flashinfo` SHA-256 sums are bit-identical before and after.
4. Restore the normal `--root PARTLABEL=linux` `boot_a` image, verify its
   readback SHA-256, and reboot cleanly into Debian.

### Measured Rootfs Growth (2026-12-13, Cubot KingKong 11, `7.3.8-g6fe0154f3170` / `6fe0154f3`)

- **Before (`16 GiB` `sdc66`):**
  - Primary GPT: `my_lba=1 alt_lba=62480383 ent_lba=2 num_ent=128 hdr_crc=0x9486da62 ent_crc=0xe5ed8bab`
  - Backup GPT: `my_lba=62480383 alt_lba=1 ent_lba=62480376 num_ent=128 hdr_crc=0x597315cb ent_crc=0xe5ed8bab`
  - `sdc64` (`userdata`): `LBA 3504128..58280959` (`54,776,832` 4 KiB LBAs = `208.957 GiB`; `partx`: `28033024..466247679`, `209G`)
  - `sdc66` (`linux`): `LBA 58280960..62476279` (`4,195,320` 4 KiB LBAs = `16.004 GiB`; `partx`: `466247680..499810239`, `16G`)
  - `df -h /`: `/dev/sdc66  16G  1.7G  14G  12% /`
- **Offline relocation & resize (`kingkong-11-rootfs-grow --apply --grow-gib 192`):**
  - Pre-move `e2fsck -f -p /dev/sdc66`: `29879/1050576 files (0.2% non-contiguous), 570144/4195320 blocks` (clean).
  - Disjoint copy (`17,184,030,720 B`, `LBA 58280960..62476279` -> `LBA 7949312..12144631`): `164.6 s` (`99.6 MiB/s`), true UFS readback SHA-256 verified bit-identical in `135.1 s` (`9d89042aaa58416ce3788d3e865928586e9b6b19942dbef0c4a720bec73b7296`).
  - `resize2fs /dev/sdc66`: `Resizing the filesystem on /dev/sdc66 to 54526968 (4k) blocks. The filesystem on /dev/sdc66 is now 54526968 (4k) blocks long.`
  - Post-resize `e2fsck -f -p /dev/sdc66`: `29879/13559760 files (0.2% non-contiguous), 1359152/54526968 blocks` (`Filesystem state: clean`).
  - Untouched sentinel SHA-256 prefixes verified bit-identical pre/post: MBR (`86cd90375b9b4066`), `userdata` first 1 MiB (`8c417903cf0a0f57`), `flashinfo` full 16 MiB (`e47890d6c0c1ec0d`).
- **After (`208 GiB` `sdc66`, verified after cold reboot back to `boot_a` `6fe0154f3`):**
  - Primary GPT: `my_lba=1 alt_lba=62480383 ent_lba=2 num_ent=128 hdr_crc=0xb28b8606 ent_crc=0xeaa43dfc` (`hdr_crc_ok=True`, `ent_crc_ok=True`)
  - Backup GPT: `my_lba=62480383 alt_lba=1 ent_lba=62480376 num_ent=128 hdr_crc=0x7f7e49af ent_crc=0xeaa43dfc` (`hdr_crc_ok=True`, `ent_crc_ok=True`, `Primary == Backup entry array: True`)
  - `partx -s /dev/sdc64`: `64 28033024 63594495 35561472 17G userdata` (`LBA 3504128..7949311`, `4,445,184` LBAs = `16.957 GiB`, non-zero, non-overlapping)
  - `partx -s /dev/sdc65`: `65 499810240 499843007 32768 16M flashinfo` (`LBA 62476280..62480375`, untouched)
  - `partx -s /dev/sdc66`: `66 63594496 499810239 436215744 208G linux` (`LBA 7949312..62476279`, `54,526,968` LBAs = `208.004 GiB`, 4 MiB aligned)
  - `df -h /`: `/dev/sdc66  205G  1.8G  193G  1% /` (`219,660,144,640 B` total usable, `1,886,679,040 B` used, `206,589,566,976 B` available)
  - Post-reboot `kingkong-11-ufs-verify`: `PID 1 = systemd`, `EXT4-fs (sdc66)` mounted cleanly with zero errors, `watchdog0 = inactive`, all 7 services `active`, `0` failed units, persistent `journald` boot recorded, `kingkong-11-kernel-update --boot /dev/disk/by-partlabel/boot_a --dry-run` passed (`DRY-RUN OK: would write ONLY /dev/sdc30`).

## Measured Bring-Up Status (2026-12-13, Cubot KingKong 11)

- Kernel/initramfs: `7.3.8-g6fe0154f3170` (`6fe0154f3`, building on `bd05c569d`
  initramfs and `8118fca64` touch), flashed to `boot_a` only (`--root PARTLABEL=linux`,
  SHA-256 `6644dd229600076c0f5be542449389c80cf564a918a348d98d9a842b5a07221e`).
- Failed-mount fallback verified on-device twice prior to rootfs sync (missing
  `PARTLABEL=linux` on `b6846008e`, unformatted `/dev/sdc66` on `bd05c569d` with
  `/dev/watchdog0` disarmed to `state=inactive` and Dropbear SSH live in
  `2.69 s`).
- Cold-boot verified on-device via `systemctl reboot`: `PID 1 = systemd`,
  `/ = /dev/sdc66` (`ext4 rw,noatime`), `watchdog0 = inactive`, `crng`
  initialized (`entropy_avail = 256`; stock DTB exposes no HW RNG node and TF-A
  does not expose SMCCC TRNG), `usb0` `172.16.42.1/24` up across `switch_root`,
  OpenSSH active for `root` and `user` (uid `1000`), `0` failed systemd units,
  persistent `journald` boots across reboots, `seatd` + `deck.service`
  (`keel` + `deck` + `rudder`) auto-started on `/dev/dri/card0` (`DSI-1`
  `1080x2400 @ 60 Hz`, `scale = 2`), `wlan0` auto-associated (`#13` closed),
  and `ICNL9922C` `/dev/input/event0` opened by `keel`.
- Wayland capture verified via `grim` (`images/deck-wayland-grim-2026-12-13.png`).
  Remaining owner checks gating `#12` closure: visual confirmation of crisp
  panel output on `6fe0154f3` (`#10`) and 2-finger multitouch slot verification
  (`#14`).

## Flashing & Recovery

- Flash `boot_a` only (`./flash-kingkong11.sh --slot a` via Antumbra over
  Preloader `0e8d:2000`).
- To force rescue initramfs without touching `PARTLABEL=linux`, build `boot_a`
  without `--root` (uses stock LK `root=/dev/ram` and stays in Dropbear/BusyBox
  initramfs).
- Never relock the bootloader, never wipe `userdata`, never run factory reset.
