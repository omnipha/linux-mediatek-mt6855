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

Optional tools (`evtest` is preinstalled; `i2c-tools`/`mmc` are NOT installed —
checks below do not need them):

```sh
apt install -y i2c-tools usbutils   # only if lsusb is missing
```

## 1. #61 — SH5001 mount matrix, 4-pose rotation (~5 min)

Raw accel and orientation per pose. Hold each pose ~3 s before reading.

```sh
cat /sys/bus/iio/devices/iio:device0/in_accel_{x,y,z}_raw
gdbus call --system --dest net.hadess.SensorProxy --object-path /net/hadess/SensorProxy \
  --method org.freedesktop.DBus.Properties.Get net.hadess.SensorProxy AccelerometerOrientation
# continuous view while rotating:
gdbus monitor -y --system -d net.hadess.SensorProxy
```

| Pose (screen up) | gravity on raw axis | expected `AccelerometerOrientation` |
|---|---|---|
| Flat on table | `z_raw` ≈ ±4096 dominant | `face-up` |
| Portrait, top edge up | `y_raw` ≈ −4096 | `normal` |
| Portrait, top edge down | `y_raw` ≈ +4096 | `bottom-up` |
| Landscape, right edge down | `x_raw` sign per matrix | `left-up` or `right-up` |

PASS: orientation follows every pose. FAIL: paste raw samples + orientation pairs.

## 2. #57 — rear touchscreen touch test (~3 min)

```sh
cat /proc/bus/input/devices | grep -A3 -iE 'cst|hyn'   # find the rear touch eventN
evtest /dev/input/eventN    # then slide a finger on the rear glass
```

PASS: `BTN_TOUCH` + `ABS_X`/`ABS_Y` (0..359) events while touching the rear
glass, and the front panel (`event5`, ICNL9922C) stays silent. FAIL: paste the
evtest dump and note any ghost input on the front.

## 3. #35 — microSD tray eject / re-insert hot-plug (~3 min)

```sh
mkdir -p /mnt/sd && mount /dev/mmcblk0p1 /mnt/sd
dd if=/dev/urandom of=/mnt/sd/hotplug-test bs=1M count=16 conv=fsync
sync && echo 3 > /proc/sys/vm/drop_caches
sha256sum /mnt/sd/hotplug-test          # note hash A
# now eject the tray (SIM tool), watch:
dmesg -w | grep -i mmc &                # expect card-remove message
# re-insert the tray with the card, expect re-enumeration, then:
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
cat /sys/class/typec/port0/data_role          # expect "host" with adapter attached
cat /sys/class/power_supply/mt6375-usb/voltage_now   # expect ~5000000 µV (OTG boost)
lsusb                                          # peripheral must be listed
dmesg | tail -30                               # enumeration + driver probe lines
# throughput (USB stick):
mount /dev/sda1 /mnt/usb 2>/dev/null || mount /dev/sda /mnt/usb
dd if=/mnt/usb/<some 32MiB file> of=/dev/null bs=1M
# finish: unplug adapter, re-tether, confirm
ip addr show usb0                              # gadget network returns
```

PASS: peripheral enumerates in `host` role with ~5 V VBUS boost, clean return to
`device` role and `usb0` gadget SSH. FAIL: paste `dmesg` tail + `data_role`.

## 5. #69 — cable unplug capacity hold (~2 min, optional confirmation)

Start from a full battery (`status = Full`, `capacity = 100`, tethered).

```sh
for i in $(seq 1 12); do date +%T; cat /sys/class/power_supply/battery/capacity \
  /sys/class/power_supply/battery/status; sleep 5; done
# unplug the cable right after starting the loop
```

PASS: `status` → `Discharging` immediately, `capacity` holds `100` for ≥ 60 s
then steps down at most 1 % per 60 s. The driver guarantees this (`ba69b76e4`);
a larger drop within 30 s of unplug would be a real defect.

## 6. Hardening observations worth capturing in evidence

- SH5001: `in_accel_x_raw` can show an occasional ±256 LSB byte-boundary
  rollover (~6 % of reads) near the −512 crossing; note any orientation flutter
  while rotating (known quirk, follow-up issue if it disturbs orientation).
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
