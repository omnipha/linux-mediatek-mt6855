#!/bin/sh
# kingkong-11 agent runtime preparation (idempotent).
# Owner runs this ONCE on the device:  sudo /usr/local/sbin/kingkong11-agent-prep
# Does NOT install or start any agent — only the runtime it would need.
set -eu

[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }

echo "[1/5] apt packages"
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y -qq nodejs git curl ca-certificates

echo "[2/5] linger for user (user systemd survives logout)"
loginctl enable-linger user

echo "[3/5] workspace"
install -d -o user -g user /home/user/agent
install -d -o user -g user /home/user/.config/systemd/user

echo "[4/5] swap (optional, 8 GiB file on rootfs)"
if ! swapon --show | grep -q .; then
    if [ ! -f /swapfile ]; then
        fallocate -l 8G /swapfile
        chmod 600 /swapfile
        mkswap /swapfile
    fi
    grep -q '^/swapfile' /etc/fstab || echo '/swapfile none swap sw 0 0' >> /etc/fstab
    swapon -a
fi

echo "[5/5] done. Next: owner installs the agent in /home/user/agent and
copies Documentation/kingkong-11/kingkong11-agent.service to
/home/user/.config/systemd/user/, then:
  systemctl --user daemon-reload && systemctl --user enable --now kingkong11-agent"
