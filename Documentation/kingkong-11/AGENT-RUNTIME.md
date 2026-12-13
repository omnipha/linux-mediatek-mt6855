# kingkong-11 · Agent Runtime Readiness

Target: run a self-hosted agent (Node.js/OpenClaw class) on the device itself, over
the Debian arm64 rootfs on `PARTLABEL=linux`. Owner installs and runs the agent;
this document + the helper scripts only prepare the device.

## Measured device state (2026-12-13)

| Item | Value |
|---|---|
| OS | Debian GNU/Linux forky/sid, arm64 |
| Kernel | `7.3.8-g464777ed4dd6` (boot_a) |
| RAM | 15.4 GiB total, ~15.1 GiB available |
| CPU | 8 cores |
| Root FS | `/dev/sdc66` ext4, 205 GiB, 193 GiB free |
| Swap | none |
| Python | 3.14.10 |
| Node.js | **not installed**, apt candidate `24.22.2+dfsg+~cs24.19.2-1` |
| git | **not installed**, apt candidate `1:2.53.0-1` |
| curl / ca-certificates | not installed, available in apt |
| SSH | `openssh-server` active, reachable via USB gadget `172.16.42.1` and WLAN `192.168.178.191` |
| Time | no RTC; `kingkong11-time-sync.service` (NTP) enabled, `Europe/Berlin` |
| User `user` | uid 1000, groups incl. `sudo`, `video`, `render`, `netdev`, `input` |

## Gaps that block an unattended agent

| # | Gap | Impact | Fix |
|---|---|---|---|
| 1 | No Node.js runtime | agent cannot run | `apt install nodejs` (see helper) |
| 2 | No git | agent cannot version its own work | `apt install git` |
| 3 | `Linger=no` for `user` | user systemd services die when no session is active | `loginctl enable-linger user` |
| 4 | No swap | OOM during builds/model loads | optional swapfile on `sdc66` |
| 5 | WiFi re-association after reboot is slow/fragile | agent loses uplink | NetworkManager profile is stored; verify `nmcli` autoconnect |

## Preparation delivered

- `Documentation/kingkong-11/kingkong11-agent-prep.sh` — idempotent helper.
  Installs `nodejs`, `git`, `curl`, `ca-certificates`, enables linger for `user`,
  creates `/home/user/agent` workspace, writes a systemd **template** unit.
  **Not executed by the agent side; owner runs it.**
- `Documentation/kingkong-11/kingkong11-agent.service` — systemd user unit
  template for the agent process. Owner edits `ExecStart` and drops it into
  `/home/user/.config/systemd/user/`.

## Verification checklist (owner)

1. `sudo /usr/local/sbin/kingkong11-agent-prep` → exit 0
2. `node -v` shows a version
3. `loginctl show-user user | grep Linger` → `Linger=yes`
4. `systemctl --user status kingkong11-agent` → active
5. `ssh user@192.168.178.191` reachable from outside
