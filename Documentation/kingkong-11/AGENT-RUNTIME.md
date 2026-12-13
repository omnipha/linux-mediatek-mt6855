# kingkong-11 · Agent Runtime Readiness

Target: run a self-hosted agent (Node.js/OpenClaw class) on the device itself, over
the Debian arm64 rootfs on `PARTLABEL=linux`. Owner installs and runs the agent;
this document + the helper scripts only prepare the device.

## Measured device state (2026-12-13, post-prep & cold-boot verified)

Measured on Cubot KingKong 11 (`KINGKONG_11`), kernel `7.3.8-g464777ed4dd6` (`boot_a`), after deploying and executing `/usr/local/sbin/kingkong11-agent-prep` twice and rebooting:

| Item | Value |
|---|---|
| OS | Debian GNU/Linux forky/sid, arm64, systemd 262 |
| Kernel | `7.3.8-g464777ed4dd6` (`boot_a`) |
| RAM | 15.4 GiB total (`free -h`: 14 GiB), ~14 GiB available |
| CPU | 8 cores |
| Root FS | `/dev/sdc66` ext4, 205 GiB total, 11 GiB used, 184 GiB free (6%) |
| Swap | `/swapfile`, 8 GiB active (`swapon --show`: `file 8G 0B -1`, single `/etc/fstab` entry, persisted across cold boot at `t=3.97s`) |
| Python | 3.14.10 |
| Node.js | `v24.22.2` (`nodejs 24.22.2+dfsg+~cs24.19.2-1`) |
| git | `git version 2.53.0` (`git 1:2.53.0-1`) |
| curl / ca-certificates | `curl 8.24.0-rc2` (`8.24.0~rc2-1`), `ca-certificates 20261130` |
| User linger | `Linger=yes` (`UID=1000`, `State=active`), `user@1000.service` `running` (26 active user services) |
| Workspace | `/home/user/agent` and `/home/user/.config/systemd/user` (`user:user`, empty; no agent installed) |
| Unit template | `/usr/local/share/kingkong11-agent.service` (mode `0644`, template only; not enabled or copied to user config) |
| SSH | `openssh-server` active, key-only SSH verified over USB gadget and WLAN DHCP IP (both `root` and `user`) |
| WLAN (cold boot) | `wlan0` auto-connected on 5 GHz (`5580 MHz`, `-77 dBm`), DHCP IPv4 assigned, internet ping 0% loss (`1.1.1.1` avg `19.4 ms`, `deb.debian.org` avg `27.4 ms`) |
| Time / apt TLS | no RTC; `kingkong11-time-sync.service` succeeded (`Europe/Berlin`), `apt-get update` over HTTPS succeeded pre- and post-reboot |
| Display session | `deck` / `keel` / `rudder` live on `tty7` (`/run/user/1000/wayland-0`), 0 user-unit restarts, 0 PAM/logind errors (one early-boot `deck.service` retry when `mediatek-drm` bound at `t=18.66s`, then stable with no crashloop) |
| User `user` | uid 1000, groups incl. `sudo`, `video`, `render`, `netdev`, `input` |

## Gaps resolved vs remaining

| # | Gap | Impact | Status |
|---|---|---|---|
| 1 | No Node.js runtime | agent cannot run | ✅ Resolved (`node v24.22.2` installed via `kingkong11-agent-prep`) |
| 2 | No git / curl / CA bundle | agent cannot version or fetch over HTTPS | ✅ Resolved (`git 2.53.0`, `curl 8.24.0-rc2`, `ca-certificates 20261130`) |
| 3 | `Linger=no` for `user` | user systemd services die without active session | ✅ Resolved (`Linger=yes`, `user@1000.service` running; `systemctl --user` works via `XDG_RUNTIME_DIR=/run/user/1000`, `systemctl --machine=user@.host --user`, or `ssh user@<wlan-ip>`) |
| 4 | No swap | OOM during builds/model loads | ✅ Resolved (8 GiB `/swapfile` on `sdc66`, persisted in `/etc/fstab`) |
| 5 | Wi-Fi cold-boot autoconnect | agent loses uplink after reboot | ✅ Cold-boot autoconnect + DHCP + internet + WLAN SSH verified; 🟡 long-session Wi-Fi soak test still open |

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
