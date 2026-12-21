# MT6855 post-reboot handoff (#111 / #88 USB-C OTG host fixes + auto-probe helper)

## Why
On `7.3.8-ge66c25f6df57`, `05e3:0756` (Genesys Logic USB Storage behind a non-PD `Rp=1.5A`
splitter) enumerated on the first `role=host` switch (`0.34 s`), proving `9d5b2db37` fixed
the `00056` IRQ-masking bug, but exposed three remaining kernel bugs plus the missing
auto-switch for non-PD powered splitters. Commit `0bf195b5479276d3f6c7f386fc53ba934c9a031c`
fixes all three kernel bugs and adds `kingkong-11-usb-otg.service`. Kernel `7.3.8-g0bf195b54792` is built, vermagic-verified (`113/113` `.ko`), backed up, and
flashed once to `boot_a` (readback verified). No further flash is performed; the supervisor
authorized one graceful `systemctl reboot` into `7.3.8-g0bf195b54792` (owner standing reboot
approval, `ownerRebootApproved=true`).

## Pre-reboot safety gate & evidence (2026-12-21, boot `d49c5542`)
- Ancestors of `09f04fad54feebb333c2502849f653f2b13eaca2`:
  - `#112` guard `49413585c8ec5de783e9b2ecff08dc5029a0727d` (ancestor: yes)
  - `#111` fix `0bf195b5479276d3f6c7f386fc53ba934c9a031c` (ancestor: yes)
- Running state at UTC `2026-12-21T14:58:24Z`:
  - `boot_id`: `d49c5542-ef90-4cf6-8655-9a62c05b6fae`
  - `uname -r`: `7.3.8-ge66c25f6df57` (`113` `.ko` modules present for rollback)
  - `uptime -s`: `2026-12-21 15:08:24`
  - `wwan0` `rx_bytes`: `2511104`, `tx_bytes`: `122990`
  - ModemManager state: `connected`
  - `pstore` archive count: `4` (`/sys/fs/pstore/` empty)
  - `usb_role`: `device`, `udc_state`: `not attached`
  - Services: `kingkong-11-modem`, `kingkong-11-speech`, `kingkong-11-watchdog`,
    `kingkong-11-early-setup`, `deck`, `ModemManager`, `NetworkManager` `enabled` + `active`;
    `kingkong-11-usb-otg`, `kingkong-11-reboot-verify`, `kingkong-11-phase-c-112` `enabled`
    (`inactive` pre-reboot).
- Pre-boot gate (all passed, no flash executed):
  - `boot_a` (`/dev/sdc30`) embedded release reads `7.3.8-g0bf195b54792` and matches
    `out/dist/boot.img` byte-for-byte (`67108864 B`, header v4).
  - `kingkong-11-kernel-update --verify-only --boot out/dist/boot.img --modules out/dist/modules.tar.gz --expected-release 7.3.8-g0bf195b54792` passed (`113/113` `.ko`, `mod_unload` present, GPU modules verified).
  - `/lib/modules/7.3.8-g0bf195b54792/` holds `113/113` vermagic-verified `.ko` files
    incl. `wwan.ko` and `pvrsrvkm_mt6855.ko`, plus `modules.dep`/`modules.alias`.
  - Restored canonical stock rollback filename `/root/boot_a-rollback-7.3.8-g76551e4c9508.img`:
    verified embedded release of `/root/boot_a.prev.img` is `7.3.8-g76551e4c9508`, copied
    with `cp -p` and verified byte-identical via `cmp` (kept `.prev` and all other rollbacks).
  - Rollback images present on `/root`:
    - `/root/boot_a-rollback-7.3.8-g76551e4c9508.img` (restored copy of `.prev`)
    - `/root/boot_a.prev.img`
    - `/root/boot_a-rollback-7.3.8-ge66c25f6df57.img`
    - `/root/boot_a-rollback-7.3.8-00056-g845a69a53e29.img`
    - `/root/boot_a-rollback-pre-111-reflash-7.3.8-00056-g845a69a53e29.img`
  - `boot_b` (`/dev/sdc55`) check: read-only scan shows `0` non-zero `1 MiB` chunks (empty/zeroed).
    Not written here because this assignment forbids flashing, `kingkong-11-kernel-update`
    locks `--slot a`, and companion `*_b` partitions are zeroed on this unit (`status-details.md`).
  - Known monitor issue: `/usr/local/sbin/kingkong-11-phase-c-112` currently hardcodes
    `7.3.8-ge66c25f6df57` for `rel_ok`, so its initial automatic run on `7.3.8-g0bf195b54792`
    will report `rel_ok:false` / `pass:false` even if mobile data is green.
  - All `6` stashes (`stash@{0}..stash@{5}`) preserved.

## Post-reboot continuation plan (after session restart on new `boot_id`)
0. Idempotence: confirm `uname -r == 7.3.8-g0bf195b54792` and
   `boot_id != d49c5542-ef90-4cf6-8655-9a62c05b6fae`. Skip all pre-reboot and reboot steps.
   Do not flash.
1. Kernel & vermagic gate: confirm `uname -r == 7.3.8-g0bf195b54792 == staged .ko vermagic`
   (`113/113`, `mod_unload` present, `wwan.ko` present), `0` panics, `pstore` count stays `4`.
2. Mobile data FIRST: inspect `/var/lib/kingkong-11/phase-c-112.json` subfields directly
   (`modem_active`, `wwan0_ip`, `ko_ok`, `wwan_ko`, `mm_ok`, `deck_ok`, `burst_ok`,
   `rx_bytes_delta`, `panics`), ignoring hardcoded `rel_ok`/`pass=false` on the initial run,
   and confirm `wwan0` `rx_bytes` advance. If mobile data regressed, diagnose and fix first.
3. Fix `/usr/local/sbin/kingkong-11-phase-c-112` to compute `rel_ok` against the staged/flashed
   release instead of hardcoded `7.3.8-ge66c25f6df57` (keep output schema, path, and behavior
   otherwise identical; keep `#112` closed — monitor infra only). Re-run it once on
   `7.3.8-g0bf195b54792` and confirm `rel_ok:true` and `pass:true`.
4. OTG automated checks on `7.3.8-g0bf195b54792` (no physical media assumed):
   - `kingkong-11-usb-otg.service` enabled and runs cleanly; check logs for splitter detection
     if attached.
   - Exercise `device <-> host <-> device` transitions as far as verifiable without physical
     media attach; confirm no `BDEVICE timeout`, clean root disconnect, and gadget (`ecm+acm`)
     returns cleanly.
   - Confirm zero `dma_direct_map_phys` / `DMA addr ... overflow` warnings in `dmesg`.
   - Confirm `#112` musb probe guard `49413585c8ec5de783e9b2ecff08dc5029a0727d` stays in lineage.
   - Check charging UI / power supply properties do not regress during host mode as far as
     verifiable without a physical stick (`#69` tracks the display itself).
5. Evidence & issue tracking:
   - Comment on `#111` with full SHAs, both `boot_id`s, the kernel-safety chain (one flash
     consumed pre-block, readback verified, ONE boot, release equality, vermagic gate),
     mobile-data results verbatim, OTG check results, `boot_b` untouched note, and rollback-image
     presence by filename. Reference `#88` in the same comment; do not close `#88`.
   - Keep `#111` open if the physical OTG media read (owner plugs stick/card reader) is still
     pending; close only if automated acceptance fully passes and no physical step remains.
   - Update at most one short row in `Documentation/kingkong-11/STATUS.md`.
   - Keep all 6 stashes, all rollback images, and a clean worktree. Never force-push.

## Verified before reboot (2026-12-21, boot `d49c5542`)
- Commit: `0bf195b5479276d3f6c7f386fc53ba934c9a031c` (`#112` guard
  `49413585c8ec5de783e9b2ecff08dc5029a0727d` verified ancestor).
- Host tests: `51/51 OK` (`test_usb_otg_role_switch.py`, `test_usb_otg_helper.py`,
  `test_mt6375_battery_kunit.py`, `test_kernel_update_gpu_verify.py`,
  `test_build_script_staging.py`).
- Build: `./build-kingkong11.sh --with-wifi-modules --root PARTLABEL=linux --jobs 4`
  (`rc=0`, `5m26s`, release `7.3.8-g0bf195b54792`, `113/113` `.ko` full vermagic).
- Backups (untouched): `/root/boot_a-rollback-7.3.8-ge66c25f6df57.img` (new verified
  `O_DIRECT` backup of live `ge66c25f6df57`, `67108864 B`),
  `/root/boot_a-rollback-7.3.8-00056-g845a69a53e29.img`, `/root/boot_a.prev.img`.
  Note: `/root/boot_a-rollback-7.3.8-g76551e4c9508.img` was already absent pre-run.
- Single flash via `kingkong-11-kernel-update --expected-release 7.3.8-g0bf195b54792 --slot a --backup-dir /var/backups/kingkong11-ota` (no `--reboot`; watchdog re-armed `active`).
- Independent `--verify-only` readback on `/dev/sdc30` (`BLKFLSBUF+O_DIRECT`): byte-identical
  `67108864 B`, embedded release `7.3.8-g0bf195b54792`, `113/113` installed `.ko` incl.
  `wwan.ko`.
- Installed and enabled `kingkong-11-usb-otg.service` (`/usr/local/sbin/kingkong-11-usb-otg`,
  not started on old kernel). `kingkong-11-reboot-verify.service` and
  `kingkong-11-phase-c-112.service` remain `enabled`.
- All 8 runtime services remain `active`; `usb_role=device`, `UDC=musb-hdrc.2.auto`,
  `pstore=4`, all 6 stashes preserved.

## Post-reboot verification checklist
1. `boot_id != d49c5542-ef90-4cf6-8655-9a62c05b6fae` and
   `uname -r == 7.3.8-g0bf195b54792`; `0` panics, `pstore` count stays `4`.
2. Mobile data gate: `/var/lib/kingkong-11/phase-c-112.json` has `pass:true`, `rel_ok:true`,
   `ko_ok == 113`, `wwan_ko:true`, `mm_ok:true`, `deck_ok:true`, `rx_bytes_delta > 0`.
3. Auto host-mode switch (with the attached non-PD `Rp=1.5A` splitter + `05e3:0756`):
   - `systemctl status kingkong-11-usb-otg` shows `active` and logs probing `host` then
     `peripheral enumerated in host mode (no VBUS boost): 1-1 (05e3:0756)`.
   - `dmesg` shows **zero** `dma_direct_map_phys` / `DMA addr ... overflow` warnings and
     **zero** `usb 1-1: reset high-speed USB device` loops; `scsi_device` `1:0:0:0` probes.
   - If a card/stick is inserted, `/dev/sd[d-z]` appears and a real read succeeds.
4. Repeated role transitions (no reboot):
   - `echo device > /sys/class/usb_role/11210000.usb0-role-switch/role`: `usb 1-1`
     disconnects cleanly immediately (no zombie in `/sys/bus/usb/devices/`).
   - `echo host > /sys/class/usb_role/11210000.usb0-role-switch/role`: logs
     `role 2->host: devctl=0x19` (no `BDEVICE timeout`) and re-enumerates `1-1`.
5. Physical passive-OTG / unplug acceptance (`#111`, `#88`):
   - Unplug splitter -> `role` resets via `tcpm`; plug passive OTG (`Rd`) + stick/reader
     -> auto `host` with `power_role=[source] sink`, `mt6375-usb/online=0`,
     `battery/online=0`, `battery/status=Discharging`, ~5.0 V VBUS, enumeration + real read.
   - Unplug -> reconnect PC cable -> `role=device`, `usb0` / `ttyGS0` gadget returns.
   - Record results verbatim on `#111` (referencing `#88`, no serials/secrets/checksums)
     and close `#111` once acceptance passes.

## Post-reboot verification results (2026-12-21, boot `bd5e19de`)
- First boot attempt `86af565dc0fc45769d7704ae675e4367` (`16:00:19 CET`) hit an unrelated `seatd` / PowerVR `rgx.sh` `synchronous external abort` (`0x96000010`) + `SError` (`0xbe000011`) before USB-OTG probed, auto-recovered via `panic=10` (`pstore` archived, count `4`); filed separately as `#113`.
- Recovered live boot `bd5e19de-744a-4572-8c2a-6f98b7d29cd3` (`uptime -s 2026-12-21 16:01:10 CET`):
  - `uname -r == 7.3.8-g0bf195b54792 == boot_a` embedded release; `113/113` `.ko` vermagic match (`mod_unload=113`, `wwan.ko` present); `panics=0`; `#112` guard `49413585c8ec5de783e9b2ecff08dc5029a0727d` intact.
  - Initial `phase-c-112.json` (`15:05:08Z`): all functional subfields green (`burst 12/12` HTTP `206`, `rx_bytes_delta=2510563`, `mm_state=connected`, `deck_active=active`); only hardcoded `rel_ok`/`pass` were `false`.
  - Fixed `/usr/local/sbin/kingkong-11-phase-c-112` to resolve `expected_rel` dynamically from `/dev/disk/by-partlabel/boot_<slot>` + `/lib/modules/<rel>` check (`#112` stays closed). Re-run (`rc=0`, `15:09:13Z`): `rel_ok=true`, `pass=true`, `burst 12/12` HTTP `206`, `rx_bytes_delta=2507305`, `panics=0`, `pstore_count=4`, `reboot_verify_pass=true`.
  - `kingkong-11-usb-otg.service` `enabled` + `active`: auto-probed `host` (no VBUS boost) and enumerated `1-1 (05e3:0756)` → `sdd` (empty removable media). Two `host -> device -> host` cycles passed cleanly with immediate disconnect (no zombie `1-1`), `devctl=0x19` (no `BDEVICE timeout`), `0` `dma_direct_map_phys` / `overflow` warnings, `0` reset loops, and `acm.GS0` + `ecm.usb0` gadget intact. Power supply / `upower` remained consistent (`Full`/`100%`) with the powered splitter attached.
  - **Single remaining blocker (`#111` & `#88` stay open):** owner physical OTG media test (real read from inserted card/stick, passive `Rd` OTG adapter boost + non-charging UI, physical unplug/replug return to PC gadget mode).

## Constraints carried forward
- Keep all rollback images and all 6 stashes untouched.
- Never force-push.
- Never put secrets, IMEI, IMSI, ICCID, serials, calibration data, APN, PLMN, partition
  contents, backup checksums, IPs, MACs, or phone numbers into chat, issues, logs, or git.
