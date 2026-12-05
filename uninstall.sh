#!/bin/bash
# Remove the supercamera virtual webcam. Run: sudo ./uninstall.sh
set -euo pipefail
[[ $EUID -eq 0 ]] || { echo "run with sudo" >&2; exit 1; }
systemctl stop supercamera-webcam.service 2>/dev/null || true
[[ -n "${SUDO_USER:-}" ]] && systemctl --user -M "$SUDO_USER@" stop supercamera-pipewire.service 2>/dev/null || true
rm -f /usr/local/bin/supercamera-bridge /usr/local/bin/supercamera-webcam \
      /etc/systemd/system/supercamera-webcam.service \
      /etc/udev/rules.d/70-supercamera.rules \
      /etc/modprobe.d/supercamera-v4l2loopback.conf \
      /usr/local/bin/supercamera-pipewire \
      /etc/systemd/user/supercamera-pipewire.service \
      /etc/wireplumber/main.lua.d/51-supercamera-hide-loopback.lua
systemctl daemon-reload
udevadm control --reload
modprobe -r v4l2loopback 2>/dev/null || true
echo "removed. restart WirePlumber to drop the hide rule: systemctl --user restart wireplumber"
