# kingkong-11 · Agent Runtime Readiness

Target: run a self-hosted agent (Node.js/OpenClaw class) on the device itself, over
the Debian arm64 rootfs on `PARTLABEL=linux`. Owner installs and runs the agent;
this document + the helper scripts only prepare the device.

## Measured device state (2026-12-13 20:23 UTC, read-only verification)

Measured read-only on Cubot KingKong 11 (`KINGKONG_11`), kernel `7.3.8-g464777ed4dd6` (`boot_a`, `up 2 minutes`). Owner owns any further package, runtime, or agent installation; this section records the measured baseline only.

| Item | Value |
|---|---|
| OS | Debian GNU/Linux forky/sid, arm64, systemd 262 |
| Kernel | `7.3.8-g464777ed4dd6` (`boot_a`) |
| CPU (`nproc`) | `8` |
| RAM (`free -m`) | `15569` MiB total, `460` MiB used, `14633` MiB free, `670` MiB buff/cache, `15109` MiB available |
| Swap (`swapon --show` / `free -m`) | `/swapfile` `file 8G 0B -1` (`8191` MiB total, `0` MiB used; single `/etc/fstab` entry, mounted at `t=3.97s` on cold boot) |
| Root FS (`df -h /`) | `/dev/sdc66` ext4, `205G` size, `11G` used, `184G` avail (`6%`) |
| Python | `3.14.10` |
| Node.js (`node -v`) | `v24.22.2` (`nodejs 24.22.2+dfsg+~cs24.19.2-1`) |
| git (`git --version`) | `git version 2.53.0` (`git 1:2.53.0-1`) |
| curl (`curl --version`) | `curl 8.24.0-rc2` (`8.24.0~rc2-1`, `ca-certificates 20261130`) |
| User linger (`loginctl show-user user`) | `Linger=yes` (`UID=1000`, `State=active`) |
| User systemd (`systemctl --user`) | `user@1000.service` `running` (26 active user services). Plain `su - user -c 'systemctl --user list-units --no-pager'` exits `1` because `su -` unsets `XDG_RUNTIME_DIR`; works without an interactive session via `su - user -c 'XDG_RUNTIME_DIR=/run/user/1000 systemctl --user list-units --no-pager'`, `systemctl --machine=user@.host --user list-units`, or `ssh user@<wlan-ip>` |
| Workspace | `/home/user/agent` and `/home/user/.config/systemd/user` (`user:user`, empty; no agent installed) |
| Unit template | `/usr/local/share/kingkong11-agent.service` (mode `0644`, template only; not enabled or copied to user config) |
| WLAN (`wlan0`) | `connected` on 5 GHz (`5580 MHz`, `-77 dBm`, rx `195.0` / tx `87.5 MBit/s`), DHCP IPv4 assigned, internet ping `0%` loss (`1.1.1.1`: 3/3 avg `17.4 ms`; `deb.debian.org`: 2/2 avg `21.2 ms`) |
| SSH | `openssh-server` active; key-only SSH verified over USB gadget and WLAN DHCP IP for both `root` and `user` (`systemctl --user is-system-running` → `running`) |
| Time / apt TLS | PMIC RTC `mt6685` (`/dev/rtc0`, `RTC_HCTOSYS`) + `chrony` `4.9-3` (`chrony.service` enabled + active, `NTPSynchronized=yes`, stratum 3; replaced `systemd-timesyncd`, updated 2027-01-01, `#120`); `apt-get update` over HTTPS succeeded |
| Display session (`deck.service`) | `active (running)` (`MainPID=1063`, `tty7`, `/run/user/1000/wayland-0`); user `deck.service` and `rudder` `active (running)` with `NRestarts=0`, `0` user-unit errors, `0` `systemd-logind`/PAM errors (system `deck.service` had `NRestarts=1` / `1` journal err line at early boot before `mediatek-drm` bound `/dev/dri/card0` at `t=18.66s`, then 0 errors and no crashloop) |
| User `user` | uid 1000, groups incl. `sudo`, `video`, `render`, `netdev`, `input` |

## Gaps resolved vs remaining

| # | Gap | Impact | Status |
|---|---|---|---|
| 1 | No Node.js runtime | agent cannot run | ✅ Resolved (`node v24.22.2` installed via `kingkong11-agent-prep`) |
| 2 | No git / curl / CA bundle | agent cannot version or fetch over HTTPS | ✅ Resolved (`git 2.53.0`, `curl 8.24.0-rc2`, `ca-certificates 20261130`) |
| 3 | `Linger=no` for `user` | user systemd services die without active session | ✅ Resolved (`Linger=yes`, `user@1000.service` running; `systemctl --user` works via `XDG_RUNTIME_DIR=/run/user/1000`, `systemctl --machine=user@.host --user`, or `ssh user@<wlan-ip>`) |
| 4 | No swap | OOM during builds/model loads | ✅ Resolved (8 GiB `/swapfile` on `sdc66`, persisted in `/etc/fstab`) |
| 5 | Wi-Fi cold-boot autoconnect | agent loses uplink after reboot | ✅ Resolved — cold-boot autoconnect + DHCP + internet + WLAN SSH + deliberate AP drop/reconnect (`3.28 s` assoc / `5.41 s` DHCP, `18.5–20.2 Mbps`) + 12 h unattended soak (`12/12` hourly samples `h=00..h=11` healthy, `12 h 03 m` uptime, 0 unexpected AP drops, 4 seamless AP roams with identical DHCP IP, live post-soak WLAN SSH verified, [log](logs/kingkong11-soak-2026-12-14.log), #23 closed) |

## Preparation delivered and verified

- `Documentation/kingkong-11/kingkong11-agent-prep.sh` — deployed on-device at
  `/usr/local/sbin/kingkong11-agent-prep` (mode `0755`). Verified twice: Run 1
  exited `0` (installed packages, enabled linger, created workspace and 8 GiB
  swapfile); Run 2 exited `0` with no duplicate `/swapfile` entry in `/etc/fstab`
  (`grep -c '^/swapfile' /etc/fstab` = `1`).
- `Documentation/kingkong-11/kingkong11-agent.service` — deployed on-device at
  `/usr/local/share/kingkong11-agent.service` (mode `0644`) as a systemd user
  unit template. Not installed into `/home/user/.config/systemd/user/` and no
  agent is installed or started; owner sets `ExecStart` and enables it.

## Verification checklist (2026-12-13)

1. ✅ `/usr/local/sbin/kingkong11-agent-prep` run 1 & run 2 → `exit 0`, single `/swapfile` fstab entry
2. ✅ `node -v` → `v24.22.2`; `git --version` → `git version 2.53.0`; `curl --version` → `8.24.0-rc2`
3. ✅ `loginctl show-user user | grep Linger` → `Linger=yes`; `swapon --show` → `/swapfile 8G` active
4. ✅ `systemctl --user list-units` works without an interactive session (`XDG_RUNTIME_DIR=/run/user/1000`, `--machine=user@.host`, and `ssh user@<wlan-ip>`)
5. ✅ Cold boot (`systemctl reboot`): `wlan0` autoconnected + DHCP + internet ping + WLAN SSH (`root` and `user`) + `apt-get update` + `deck`/`keel`/`rudder` on `tty7`
6. ⚪ Owner installs agent in `/home/user/agent`, copies `/usr/local/share/kingkong11-agent.service` to `/home/user/.config/systemd/user/` with real `ExecStart`, and runs `systemctl --user enable --now kingkong11-agent`
