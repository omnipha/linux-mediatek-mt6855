# MT6855 post-reboot handoff (#111 / #88 USB-C OTG host fixes + auto-probe helper)

## Why
On `7.3.8-ge66c25f6df57`, `05e3:0756` (Genesys Logic USB Storage behind a non-PD `Rp=1.5A`
splitter) enumerated on the first `role=host` switch (`0.34 s`), proving `9d5b2db37` fixed
the `00056` IRQ-masking bug, but exposed three remaining kernel bugs plus the missing
auto-switch for non-PD powered splitters. Commit `0bf195b5479276d3f6c7f386fc53ba934c9a031c`
fixes all three kernel bugs and adds `kingkong-11-usb-otg.service`. Kernel
`7.3.8-g0bf195b54792` is built, vermagic-verified (`113/113` `.ko`), backed up, and
flashed once to `boot_a` (readback verified). The single reboot cannot be executed from
inside the on-device `agy` session; the supervisor performs the reboot.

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

## Constraints carried forward
- Keep all rollback images and all 6 stashes untouched.
- Never force-push.
- Never put secrets, IMEI, IMSI, ICCID, serials, calibration data, APN, PLMN, partition
  contents, backup checksums, IPs, MACs, or phone numbers into chat, issues, logs, or git.
