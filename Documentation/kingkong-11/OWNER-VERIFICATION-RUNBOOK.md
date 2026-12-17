# Owner verification runbook — Cubot KingKong 11 (2026-12-15)

One physical pass (~15–20 min) that optionally confirms the six issues closed on
2026-12-15 with repo-side + device-verifiable acceptance met (#61, #57, #35, #42,
#25, #69). Any FAIL outcome here is a real functional gap: file a **new** GitHub
issue referencing this runbook with the pasted evidence. Do not reopen the closed
issues unless the closing comment itself is wrong.

Ground rules for every check below:

- No flash, no reboot, no factory reset, no bootloader unlock changes.
- Everything runs over WLAN SSH (`ssh root@kingkong11`) or on the device terminal.
- Every command is read-only or immediately reversible (mount/umount, unplug).
- Evidence = plain text output. Paste it into a new issue comment, English only.

## 0. Preparation (1 min)

```sh
uname -a                       # expect 7.3.8-g<sha> mainline
cat /proc/uptime               # note it; include in evidence
```

Preinstalled tools on the device: `python3`, `evtest`, `busctl`,
`monitor-sensor`, `busybox`, `sha256sum`, `ip`, `upower`. Tools NOT installed
(`i2c-tools`, `mmc`, `usbutils`/`lsusb`, `gdbus`) are **not** required by the
commands below. Optional install only if you want `lsusb`:

```sh
apt install -y usbutils
```

## 1. #61 — SH5001 mount matrix, 4-pose rotation (~5 min)

Raw accel and orientation per pose. Hold each pose ~3 s before reading.
(`in_mount_matrix` is `-1, 0, 0; 0, -1, 0; 0, 0, 1`, so `iio-sensor-proxy`
negates raw `x` and `y` before computing orientation.)

```sh
cat /sys/bus/iio/devices/iio:device0/in_accel_{x,y,z}_raw
busctl get-property net.hadess.SensorProxy /net/hadess/SensorProxy \
  net.hadess.SensorProxy AccelerometerOrientation
busctl get-property net.hadess.SensorProxy /net/hadess/SensorProxy \
  net.hadess.SensorProxy AccelerometerTilt
# continuous view while rotating (Ctrl-C to stop):
monitor-sensor --accel
```

| Pose (screen up) | gravity on raw axis | expected `AccelerometerOrientation` / `Tilt` |
|---|---|---|
| Flat on table | `z_raw` ≈ +4096 dominant | tilt `face-up` (orientation unchanged / `undefined`) |
| Portrait, top edge up | `y_raw` ≈ +4096 | `normal` |
| Portrait, top edge down | `y_raw` ≈ −4096 | `bottom-up` |
| Landscape, right edge down (left edge up) | `x_raw` ≈ −4096 | `left-up` |
| Landscape, left edge down (right edge up) | `x_raw` ≈ +4096 | `right-up` |

PASS: orientation follows every pose. FAIL: paste raw samples + orientation pairs.

## 2. #57 — rear touchscreen touch test (~3 min)

```sh
grep -A5 -iE 'cst|hyn|icnl' /proc/bus/input/devices   # match by name; this boot: rear CST816x = event3, front ICNL9922C = event4
evtest /dev/input/event3                             # then slide a finger on the rear glass
```

PASS: `BTN_TOUCH` + `ABS_X`/`ABS_Y` (0..359) events while touching the rear
glass, and the front panel (ICNL9922C, `event4` on this boot) stays silent. FAIL: paste the
evtest dump and note any ghost input on the front.

## 3. #35 — microSD tray eject / re-insert hot-plug (~3 min)

```sh
mkdir -p /mnt/sd && mount /dev/mmcblk0p1 /mnt/sd
dd if=/dev/urandom of=/mnt/sd/hotplug-test bs=1M count=16 conv=fsync
sync && echo 3 > /proc/sys/vm/drop_caches
sha256sum /mnt/sd/hotplug-test          # note hash A
umount /mnt/sd                          # unmount BEFORE ejecting the tray
# watch kernel messages in a second terminal (or check dmesg -T | grep -i mmc after):
# now eject the tray (SIM tool), wait 3 s, then re-insert the tray with the card:
dmesg | grep -i mmc | tail -20          # expect clean card-remove + re-enumeration
mount /dev/mmcblk0p1 /mnt/sd
sha256sum /mnt/sd/hotplug-test          # must equal hash A
rm /mnt/sd/hotplug-test && umount /mnt/sd
```

PASS: clean remove message, re-enumeration as `/dev/mmcblk0p1`, hash unchanged.
FAIL: paste the `dmesg` mmc0 snippet (especially re-insert failures).

## 4. #42 + #25 — untethered USB-C OTG host (~4 min)

Untether from the PC (control channel = WLAN SSH). Use a **passive** USB-C OTG
adapter plus a USB stick or HID mouse.

```sh
cat /sys/class/typec/port0/data_role                 # expect "[host] device" with adapter attached
cat /sys/class/power_supply/mt6375-usb/voltage_now   # expect ~5000000 µV (OTG boost)
# enumerate attached USB devices (no usbutils/lsusb required):
grep -H . /sys/bus/usb/devices/*/idVendor /sys/bus/usb/devices/*/idProduct /sys/bus/usb/devices/*/product 2>/dev/null
dmesg | tail -30                                     # enumeration + driver probe lines
# throughput (USB stick):
mkdir -p /mnt/usb
mount /dev/sda1 /mnt/usb 2>/dev/null || mount /dev/sda /mnt/usb
dd if=/mnt/usb/<some 32MiB file> of=/dev/null bs=1M
umount /mnt/usb
# finish: unplug adapter, re-tether, confirm
ip addr show usb0                                    # gadget network returns
```

PASS: peripheral enumerates in `host` role with ~5 V VBUS boost, clean return to
`device` role and `usb0` gadget SSH. FAIL: paste `dmesg` tail + `data_role`.

## 5. #69 — cable unplug capacity hold (~2 min, optional confirmation)

Start from a tethered phone (`status = Full`, `capacity = 100`, or stable
`Charging`) over **WLAN SSH** (so unplugging USB-C does not drop your shell).
Run the bounded read-only logger (reads only
`/sys/class/power_supply/battery/{capacity,status,voltage_now,current_now}` with
`O_RDONLY`, recording monotonic and wall-clock timestamps; never writes sysfs,
I2C, debugfs, or charger controls):

```sh
python3 -B Documentation/kingkong-11/tests/battery_unplug_logger.py \
  --duration 90 --interval 1 --timeout 105 --progress
```

While it runs (`90 s`):

1. Leave the USB-C cable plugged in for the first `3–5 s` so the logger records a
   pre-unplug baseline (`Full` / `Charging`).
2. Physically unplug the USB-C cable and keep it unplugged until the `90 s` run
   completes (capturing both the `30 s` and `60 s` post-unplug checkpoints).

Exact PASS/FAIL criteria:

- **PASS:** exit code `0`, `passed=true`, `physical_unplug_proof=true`,
  `transition.detected=true` (`from_status != Discharging` → `Discharging`),
  `observed_duration_s >= 30.0` with `continuous_discharging_s >= 30.0` (no
  premature replug), `window_30s_within_1pct=true` (`max_drop <= 1%` and
  `largest_step <= 1%` in `0..30 s`), `window_60s_within_1pct=true`, and
  `no_step_gt_1pct=true` (at normal cell voltage `voltage_now > 3450000` µV, the
  driver holds capacity across the `60 s` window and steps down at most `1%`
  per `60 s` after hold expiry). Paste the printed summary and `JSON_SUMMARY`
  line into issue `#69`.
- **FAIL:** exit code `1` (or `2` on sysfs read/argument error) — any `> 1%`
  capacity drop within `30 s` of unplug (`window_30s_within_1pct=false`), any
  downward step `> 1%` (`no_step_gt_1pct=false`), missing pre-unplug baseline or
  no transition to `Discharging` (`transition.detected=false`), or `< 30 s`
  continuous `Discharging` observation. Paste the printed summary,
  `JSON_SUMMARY`, and `dmesg | grep -iE 'mt6375|tcpm|battery'` into `#69`.

## 6. #76 — optional ICNL9922C front-touch stress test (~2 min)

`#76` is resolved by the fix and the owner's real-use confirmation. Thresholds below are optional regression-stress parameters, not issue acceptance.

Run the bounded read-only logger (auto-selects `Chipone ICNL9922C Touchscreen`
with `EV_ABS` + `BTN_TOUCH` + `INPUT_PROP_DIRECT` + MT-B slots; opens
`O_RDONLY | O_NONBLOCK`, never calls `EVIOCGRAB`, and never writes to the
device):

```sh
python3 -B Documentation/kingkong-11/tests/front_touch_logger.py \
  --min-events 2000 --max-events 20000 --duration 60 --timeout 75 --progress
```

While it runs (up to `60 s`, or add `--stop-on-pass` to exit as soon as all
gates pass):

1. Sweep one finger smoothly across the front panel and touch inside all four
   corners (within `180 px` of each edge on the `1080×2400` panel: top-left,
   top-right, bottom-left, bottom-right).
2. Perform a 2-finger drag or pinch for at least `5` `SYN_REPORT` frames so
   multi-touch slots `[0, 1]` are exercised simultaneously.
3. Keep fingers moving while touching; lift fingers cleanly when pausing or
   when done.

Dead-window rule: a `SYN_REPORT` gap `> 2.00 s` **while at least one finger
slot is active** (or an active slot left unclosed `> 2.00 s` at capture end)
fails as a dead window. An idle interval after all fingers are released
(`active_slots == 0`) is excluded and does **not** fail.

- **Dropped-event rule:** any `SYN_DROPPED` event during the capture is an
  automatic FAIL and requires a retry; the `syn_dropped` count must be `0` for a
  valid run.

PASS: exit code `0`, `passed=true`, `physical_touch_proof=true`,
`input_events >= 2000`, `all_corners_covered=true`, `two_finger_frames >= 5`,
and `dead_window_detected=false`. Paste the printed summary and `JSON_SUMMARY`
into issue `#76`. FAIL: exit code `1` (or `2` on missing device); paste the
output and `dmesg | grep -iE 'icnl9922c|spi3'` into `#76`.

## 7. #79 — host-attached USB gadget, ttyGS0 getty, and usb0 SSH (~2 min)

Documentation and synthetic/unattached tests alone are **not** physical proof
that host-attached USB gadget SSH and `ttyGS0` getty work (`#79` stays open
until a physical USB host is attached and all live checks below pass).

Start from an untethered USB-C state (`UDC` = `not attached`) over **WLAN SSH**
(`ssh root@kingkong11`). First record a pre-attach read-only baseline, then
start the bounded read-only observer (`usb_host_attach_logger.py`, Python
stdlib only; reads `/sys/class/udc/*/state`, `/sys/class/net/usb0/operstate`,
`systemctl show serial-getty@ttyGS0.service`, `/proc/<MainPID>/{comm,cmdline}`,
and `lslocks --json` with `O_RDONLY` / read-only queries; never writes sysfs,
changes USB role, restarts services, opens or locks `/dev/console`, or attempts
SSH itself):

```sh
# 1. Pre-attach read-only snapshot (over WLAN SSH, USB-C unplugged):
cat /sys/class/udc/*/state                                  # expect "not attached"
cat /sys/class/net/usb0/operstate                           # expect "down"
systemctl show serial-getty@ttyGS0.service \
  -p ActiveState -p SubState -p MainPID -p NRestarts --no-pager
ps -p "$(systemctl show -p MainPID --value serial-getty@ttyGS0.service)" -o pid,ppid,comm,args
lslocks -o COMMAND,PID,TYPE,MODE,M,PATH,BLOCKER | grep -E 'COMMAND|/dev/console'

# 2. Start the bounded read-only observer BEFORE plugging in the USB host:
python3 -B Documentation/kingkong-11/tests/usb_host_attach_logger.py \
  --duration 30 --interval 1 --timeout 45 --require-transition --progress
```

While the observer runs (`30 s`, or add `--stop-on-pass` to exit as soon as
the host-attached transition completes):

1. Physically attach a USB host (PC/laptop) to the phone's USB-C port with a
   data-capable USB cable within the first `5–10 s`.
2. Wait for the observer to record `udc=configured`, `usb0=up`, and
   `serial-getty@ttyGS0.service` transitioning from `waiting_helper`
   (`kingkong-11-ttygs0-getty`) to `configured_agetty` (`agetty ... ttyGS0`).
3. Once attached, run the read-only post-attach checks on the phone and test
   `usb0` CDC-ECM SSH from the **attached USB host** (the observer never
   attempts SSH itself):

```sh
# 3. Post-attach read-only verification on the phone (WLAN SSH):
cat /sys/class/udc/*/state                                  # expect "configured"
cat /sys/class/net/usb0/operstate                           # expect "up"
ip -br addr show usb0                                       # expect UP 172.16.42.1/24
systemctl show serial-getty@ttyGS0.service \
  -p ActiveState -p SubState -p MainPID -p NRestarts --no-pager
ps -p "$(systemctl show -p MainPID --value serial-getty@ttyGS0.service)" -o pid,ppid,comm,args
lslocks -o COMMAND,PID,TYPE,MODE,M,PATH,BLOCKER | grep -E 'COMMAND|/dev/console'
cat /proc/1/wchan                                           # expect non-lock wait (e.g. 0 / ep_poll), NOT locks_lock_inode_wait

# 4. From the attached USB host (verify usb0 CDC-ECM SSH works):
ip -br addr show                                            # host USB Ethernet interface on 172.16.42.x/24
ssh -o ConnectTimeout=5 <user>@172.16.42.1 'uname -a; ip -br addr show usb0; ps -eo pid,comm,args | grep -E "ttyGS0|agetty" | grep -v grep'
```

Exact PASS/FAIL criteria:

- **PASS:** observer exits `0` with `passed=true`, `physical_host_proof=true`,
  `host_attachment_observed=true`, `udc_configured_observed=true`,
  `usb0_up_while_configured=true`, `service_configured_agetty_observed=true`,
  `service_transition_observed=true` (`waiting_helper` → `configured_agetty`),
  and `no_pid1_console_flock_blocked=true`; post-attach snapshots show UDC
  `configured`, `usb0` `up` (`172.16.42.1/24`), `serial-getty@ttyGS0.service`
  running `agetty` on `ttyGS0` (`NRestarts=0`), `lslocks` has `0` `/dev/console`
  locks blocked in PID 1; and `ssh <user>@172.16.42.1` over `usb0` CDC-ECM
  succeeds from the USB host. Paste the observer summary, `JSON_SUMMARY`,
  pre/post-attach outputs, and host `usb0` SSH output into issue `#79`.
- **FAIL:** observer exits `1` (or `2` on sysfs/`systemctl`/`lslocks` error) —
  `udc_configured_observed=false` (no host attachment observed), `usb0` fails to
  reach `up`, `serial-getty@ttyGS0.service` stays stuck in
  `kingkong-11-ttygs0-getty` or fails/restarts, `lslocks` shows a `/dev/console`
  `FLOCK` involving PID 1 (`BLOCKER=...`), or host-side `ssh <user>@172.16.42.1`
  fails. Paste the observer output, `JSON_SUMMARY`,
  `systemctl status serial-getty@ttyGS0.service --no-pager`, `lslocks`,
  `ip addr show usb0`, and `dmesg | grep -iE 'musb|gadget|ecm|acm|ttyGS0|tcpm'`
  into issue `#79`.

## 8. Hardening observations worth capturing in evidence

- SH5001: on `7.3.8-gcde57271e2cb`, direct reads across a 256-LSB byte
  boundary can tear (`#73`; convergent-read fix merged on `main`, pending the
  next scheduled `boot_a` image); note any orientation flutter while rotating.
- CST816x: note ghost points or stuck coordinates near the glass edges.
- microSD: note whether the stick/card re-enumerates as UAS or BOT after unplug.
- If anything wedges: `systemctl --failed`, `dmesg | tail -50`. The 60 s
  watchdog covers hangs; a power-button reset is safe (proven `0x48002000`
  warm-reset fingerprint, #71).

## Evidence routing

One GitHub comment per issue (new issue referencing the closed one) or a single
combined comment on a new tracking issue cross-referencing all results. English
only. Include `uname -a`, uptime, and the raw command outputs, no photos of the
terminal.
