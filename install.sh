#!/bin/bash
# Install the supercamera virtual webcam. Run: sudo ./install.sh
set -euo pipefail
cd "$(dirname "$0")"
[[ $EUID -eq 0 ]] || { echo "run with sudo" >&2; exit 1; }
[[ -x supercamera-bridge ]] || { echo "build first: make" >&2; exit 1; }
command -v ffmpeg >/dev/null || { echo "missing ffmpeg: apt install ffmpeg" >&2; exit 1; }
ffmpeg -hide_banner -filters 2>/dev/null | grep ' zscale ' >/dev/null ||
    { echo "this ffmpeg lacks the zscale filter (libzimg); use the distro ffmpeg" >&2; exit 1; }
modinfo v4l2loopback >/dev/null 2>&1 ||
    { echo "missing v4l2loopback kernel module: apt install v4l2loopback-dkms (see README)" >&2; exit 1; }

install -m 0755 supercamera-bridge          /usr/local/bin/supercamera-bridge
install -m 0755 system/supercamera-webcam   /usr/local/bin/supercamera-webcam
install -m 0644 system/supercamera-webcam.service /etc/systemd/system/supercamera-webcam.service
install -m 0644 system/70-supercamera.rules /etc/udev/rules.d/70-supercamera.rules
install -m 0644 system/supercamera-v4l2loopback.conf /etc/modprobe.d/supercamera-v4l2loopback.conf

# Cheese crashes on the endoscope when it reads it through PipeWire (see README);
# make Cheese read cameras directly through V4L2 instead.
if [[ -x /usr/bin/cheese ]]; then
    install -m 0755 system/cheese /usr/local/bin/cheese
    rm -f /usr/local/bin/cheese-v4l2   # name used by an earlier version
    install -D -m 0644 system/org.gnome.Cheese.service /usr/local/share/dbus-1/services/org.gnome.Cheese.service
    # A running session bus may not notice the new service dir until it reloads.
    if [[ -n "${SUDO_USER:-}" && -S "/run/user/$(id -u "$SUDO_USER")/bus" ]]; then
        sudo -u "$SUDO_USER" DBUS_SESSION_BUS_ADDRESS="unix:path=/run/user/$(id -u "$SUDO_USER")/bus" \
            busctl --user call org.freedesktop.DBus /org/freedesktop/DBus org.freedesktop.DBus ReloadConfig \
            >/dev/null 2>&1 || echo "note: log out and back in so the app grid uses the Cheese fix"
    fi
    echo "Cheese: will use V4L2 directly (quit any running Cheese first)"
fi

# GNOME Snapshot only reads cameras through PipeWire and crashes on the
# endoscope there; the pwcopy tracer fixes that (see README).
if [[ -x /usr/bin/snapshot ]]; then
    if [[ -f gst-pwcopy/libgstpwcopy.so ]]; then
        install -D -m 0644 gst-pwcopy/libgstpwcopy.so \
            /usr/local/lib/supercamera-webcam/gstreamer-1.0/libgstpwcopy.so
        install -m 0755 system/snapshot /usr/local/bin/snapshot
        echo "Snapshot: crash fix installed (quit any running Snapshot first)"
    else
        echo "note: Snapshot will crash on the endoscope: apt install libgstreamer1.0-dev, make, rerun install.sh" >&2
    fi
fi

if lsmod | grep -q '^v4l2loopback'; then
    echo "note: v4l2loopback already loaded; reloading with the new options"
    modprobe -r v4l2loopback || echo "warning: could not unload v4l2loopback (in use?)" >&2
fi
modprobe v4l2loopback

systemctl daemon-reload
udevadm control --reload
udevadm trigger --action=add --subsystem-match=usb --attr-match=idVendor=2ce3
udevadm trigger --action=add --subsystem-match=usb --attr-match=idVendor=0329
echo "installed. status: systemctl status supercamera-webcam"
