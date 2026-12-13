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
| `sdc64` | `userdata` | `3504128` | ~225 GiB -> ~209 GiB | Stock Android userdata; **never wiped**, tail shrunk by 16 GiB |
| `sdc66` | `linux` | `58280960` | **16 GiB** | Persistent Debian arm64 `ext4` rootfs (`PARTLABEL=linux`, 4 MiB aligned) |
| `sdc65` | `flashinfo` | `62476280` | 16 MiB | Stock MTK flashinfo tail partition (untouched) |

Notes:
- Stock GPT header sets `num_partition_entries = 65` while `first_usable_lba = 34`
  (LBAs `2..33` hold 131,072 bytes = room for 1024 entries). Expanding the GPT
  entry count from `65` to `128` adds slot 66 (`PARTLABEL=linux`, Linux
  filesystem type GUID `0FC63DAF-8483-4772-8E79-3D69D8477DE4`) in-place without
  moving any existing partition.
- Raw primary GPT (LBAs `0..33`) and backup GPT (last 33 LBAs) are backed up on
  the build host with SHA-256 sums before any GPT modification.
- `userdata` (`sdc64`) is NEVER formatted or wiped; only its GPT tail is trimmed
  by 16 GiB (4 MiB aligned).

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
- Init & networking: `systemd-sysv`, `dbus`, `udev`, `systemd-networkd`
  (managing `usb0` `172.16.42.1/24` + built-in DHCP server `.2..20`, no
  router/DNS advertised), `openssh-server` (key-only), `sudo`, `seatd`.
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
  - [kingkong-11-ufs-verify](kingkong-11-ufs-verify) (read-only session, UFS,
    watchdog, RNG, display, touch, WiFi, and `journald` verification).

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
3. Installs `/usr/lib/modules/<krel>` (including `extra/mtk-wifi/*.ko`) and
   runs `depmod -a <krel>` when `--modules` is supplied.
4. Writes **ONLY `boot_a`** (`/dev/disk/by-partlabel/boot_a`, leaving stock
   `vendor_boot_a` and `dtbo_a` untouched), verifies readback SHA-256 directly
   from UFS, records `/boot/SHA256SUMS`, and reboots cleanly when `--reboot` is
   set.

Verify persistent rootfs, watchdog, entropy, display, touch, WiFi, `journald`
boots, and `deck.service` state at any time with:

```sh
/usr/local/sbin/kingkong-11-ufs-verify
```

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
