# MT6855 post-reboot handoff #5 (#111 / #88 USB-C OTG kernel fix)

## Why
Worker commit `9d5b2db37` fixed the #111 MUSB host-mode role switch, gadget host guards,
TCPC OTG disable ordering + `mt6375-usb` psy notification, and MT6375 OTG `online=0` /
`Discharging` charging state. Kernel `7.3.8-00071-g9d5b2db374d1` and all `113/113`
vermagic-matched modules are installed and flashed to `boot_a`, verified on readback.
The reboot itself cannot be executed from inside the on-device `agy` session; the
supervisor performs the reboot.

## Verified before reboot (2026-12-20 ~19:46Z, boot `230fbb80`)
- Driver/test commit: `9d5b2db37` (ancestor includes `70a0e9485` `#107` DPMAIF fix).
- Build: `./build-kingkong11.sh --with-wifi-modules --root PARTLABEL=linux --jobs 4`
  (`rc=0`, `5m38s`, clean release `7.3.8-00071-g9d5b2db374d1`, `LLVM=1 W=1` 0 warnings).
- Vermagic gate: `113/113` `.ko` modules match
  `'7.3.8-00071-g9d5b2db374d1 SMP preempt mod_unload aarch64'` (incl. `pvrsrvkm_mt6855.ko`,
  `mt6855-mfg-pwr.ko`, all 6 Wi-Fi/BT modules, `mtk-dpmaif-*`, `mtk-md1-boot.ko`,
  `mtk-at-bridge.ko`, `wwan.ko`).
- `boot_a` rollback backup: `/root/boot_a-rollback-7.3.8-00056-g845a69a53e29.img`
  (`67108864 B`, `cmp -s` verified; note `/root/boot_a-rollback-7.3.8-g76551e4c9508.img`
  was already absent pre-run; `/root/rollback/` and all pre-existing backups untouched).
- `boot_a` flashed via `kingkong-11-kernel-update` (watchdog disarmed during write and
  re-armed `active` after); readback release `7.3.8-00071-g9d5b2db374d1`,
  `cmp -s /dev/disk/by-partlabel/boot_a out/dist/boot.img` OK.
- `kingkong-11-reboot-verify`: `rc=0`, `pass=true`, `HTTP 204`, `wwan0 rx_bytes 224->396`.
- `gadget-setup.sh`: unchanged, packed directly into `initramfs.cpio.lz4` in `boot.img`
  (byte-identical).
- All 6 existing stashes untouched.

## What the supervisor must check after reboot
1. `boot_id != 230fbb80-4dbc-4c08-8bc3-d14fd4d6e81f` and
   `uname -r == 7.3.8-00071-g9d5b2db374d1`.
2. `/var/lib/kingkong-11/reboot-verify.json`: `pass:true`, `mmcli` connected, `wwan0`
   `rx_bytes` advancing over HTTP fetch; GPU (`pvrsrvkm_mt6855`), `deck`, `upower`,
   `kingkong-11-modem`, `kingkong-11-speech`, `kingkong-11-watchdog` all `active`.
3. With no peripheral attached (or charger attached — do NOT force OTG boost against a
   live charger): verify `UDC=""` -> `role=host` logs `role 2->host: devctl=... power=0xa0->0x.. intrusbe=0xf7 intrtxe=0x00ff intrrxe=0x00fe l1intm=0x0000000f` and
   `role host->device` restores `gadget=1 softconn=1 intrusbe=0xf7` and `usb0`.
4. Physical `#88` / `#111` owner step (once charger is unplugged and a USB-C OTG stick,
   card reader, or keyboard is plugged in):
   - Auto-switch without manual sysfs writes: `role=host`, `data_role=[host]`,
     `power_role=[source] sink`, `mt6375-usb/voltage_now ~ 5000000`,
     `mt6375-usb/online=0`, `battery/online=0`, `battery/status=Discharging`.
   - `lsusb` shows the peripheral and a read or keystroke succeeds.
   - Deck does not show charging.
   - Unplug returns `role=device` and gadget ECM/ACM (`usb0` / `ttyGS0`) works on next
     PC attach.
   - Record `dmesg`, `tcpm-5-004e/log`, `data_role`, `power_role`, and VBUS on #111/#88.
   - Note: `power_wr -> power_rd` in dmesg also answers whether `MUSB_POWER` bit 6 is
     hardware-read-1 in host mode.

## Constraints carried forward
- Keep all rollback images and all 6 stashes untouched.
- Never force-push.
- Never put secrets, IMEI, IMSI, ICCID, serials, calibration data, APN, PLMN, partition
  contents, backup checksums, IPs, MACs, or phone numbers into chat, issues, logs, or git.
