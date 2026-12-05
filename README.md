# supercamera-webcam

Use a cheap **"Geek szitman supercamera" USB endoscope** as a normal webcam on Linux.
Once installed, it shows up as **"Supercamera Endoscope"** (`/dev/video10`) in Zoom, Chrome,
Cheese, GNOME Snapshot ("Camera"), `ffplay` and anything else that reads a V4L2 camera, as
soon as you plug it in.

```
endoscope ──USB (vendor protocol)──▶ supercamera-bridge ──MJPEG──▶ ffmpeg ──YUYV──▶ v4l2loopback /dev/video10 ──▶ apps
                                     (libusb, this repo)            (decode)           (virtual webcam)
```

## Is this your camera?

```
$ lsusb | grep -iE '2ce3:3828|0329:2022'
Bus 003 Device 003: ID 2ce3:3828 Geek szitman supercamera
```

There's no real brand. It's a white-label module sold under many names, so go by what the
device reports, not by the box:

| What to check | Value |
|---|---|
| USB ID | `2ce3:3828` (a related model: `0329:2022`) |
| Manufacturer / product strings | "Geek szitman" / "supercamera" |
| Phone app it ships for | **UseePlus** (Android/iOS) |
| USB interfaces (`lsusb -v`) | "iAP Interface" (Apple accessory protocol) and `com.useeplus.protocol` |

These endoscopes are **not UVC cameras**. They speak a vendor-specific bulk-USB protocol, so
Linux has no driver for them. Plugging one in creates no `/dev/video*` device, and no webcam
app sees it. The camera delivers 640x480 MJPEG at about 20 fps.

## How it works

1. `supercamera-bridge` (C++/libusb) talks to the camera's vendor protocol and writes each
   JPEG frame to stdout.
2. `ffmpeg` decodes the frames, converts full-range JPEG colour to the limited range that
   webcams use, and writes YUYV to a **v4l2loopback** virtual video device.
3. A **udev rule** starts `supercamera-webcam.service` (systemd) when the endoscope is
   plugged in. The service stops when the endoscope is unplugged.

v4l2loopback is loaded with `exclusive_caps=1`, so `/dev/video10` appears as a camera only
while the endoscope is streaming.

## Requirements

Tested on Ubuntu 24.04 (kernel 7.0, PipeWire 1.0.5, ffmpeg 6.1). Any distro with
systemd, udev, libusb 1.0, ffmpeg (built with the `zscale` filter) and v4l2loopback
should work.

**Ubuntu / Debian:**

```bash
sudo apt install build-essential libusb-1.0-0-dev ffmpeg
sudo apt install libgstreamer1.0-dev   # optional: only needed for the GNOME Snapshot fix
```

**v4l2loopback kernel module.** Check whether you already have it:

```bash
modinfo v4l2loopback | grep -E '^(filename|version)'
```

- Ubuntu 24.04 kernels ship it signed, so there's no DKMS and no Secure Boot key enrolment.
  The stock 6.8 kernel has it in the kernel package. The HWE kernels (6.11 and later) have it
  in `linux-main-modules-v4l2loopback-$(uname -r)`, which `ubuntu-kernel-accessories` normally
  installs. If `modinfo` doesn't find it on an HWE kernel, install that package.
- Otherwise: `sudo apt install v4l2loopback-dkms`. With Secure Boot on, DKMS asks you to
  enrol a MOK key at the next reboot.
- Fedora: `v4l2loopback` from RPM Fusion. Arch: `v4l2loopback-dkms`.

## Install

```bash
git clone https://github.com/gordon-n-stevenson/supercamera-webcam.git
cd supercamera-webcam
make
sudo ./install.sh
```

Then plug in the endoscope, or replug it if it was already connected.

`install.sh` copies these files:

| File | Installed to | Purpose |
|---|---|---|
| `supercamera-bridge` | `/usr/local/bin/` | USB protocol → JPEG stream |
| `system/supercamera-webcam` | `/usr/local/bin/` | bridge → ffmpeg → `/dev/video10` |
| `system/supercamera-webcam.service` | `/etc/systemd/system/` | runs the pipeline (`DynamicUser`, `video` group) |
| `system/70-supercamera.rules` | `/etc/udev/rules.d/` | camera access + start the service on plug-in |
| `system/supercamera-v4l2loopback.conf` | `/etc/modprobe.d/` | `/dev/video10`, label "Supercamera Endoscope", `exclusive_caps=1` |
| `system/cheese` + `system/org.gnome.Cheese.service` | `/usr/local/bin/`, `/usr/local/share/dbus-1/services/` | only if Cheese is installed: Cheese fix (see below) |
| `gst-pwcopy/libgstpwcopy.so` + `system/snapshot` | `/usr/local/lib/supercamera-webcam/`, `/usr/local/bin/` | only if Snapshot is installed and the tracer was built: Snapshot fix (see below) |

## Check that it works

```bash
systemctl status supercamera-webcam          # active (running) while plugged in
journalctl -u supercamera-webcam -f          # stats every 5 s: "camera 20.0 fps, 0 dropped ..."
ffplay -f v4l2 /dev/video10                  # live picture
```

`v4l2-ctl --list-devices` (from package `v4l-utils`) should list "Supercamera Endoscope".

## Using it in apps

| App | Status | Notes |
|---|---|---|
| Zoom, Chrome | works (tested) | pick "Supercamera Endoscope" |
| `ffplay -f v4l2 /dev/video10` | works (tested) | |
| Cheese 44 | works with the fix `install.sh` adds | see below |
| GNOME Snapshot 46 ("Camera", Ubuntu's default) | works with the fix `install.sh` adds | needs `libgstreamer1.0-dev` at build time |
| guvcview, OBS, VLC, other V4L2 apps | should work, not tested | device `/dev/video10` |

### Why Cheese and Snapshot need a fix (Ubuntu 24.04, PipeWire 1.0)

Without a fix, both apps segfault on the endoscope, usually within a second of opening it.
It's a race, so it sometimes works (for example right after a reboot) and then crashes
after a replug. What a debugger shows:

- PipeWire hands the endoscope's frames to apps in shared memory. v4l2loopback can't export
  DMA-BUFs (`EXPBUF not supported`), unlike a real UVC webcam.
- While starting up, the apps restart the camera stream several times. Each restart unmaps
  PipeWire's buffers.
- Raw frames still waiting in an app-side queue then point at unmapped memory. The crash
  is a `memcpy` in `gst_video_frame_copy` reading an address inside a just-unmapped
  614 400-byte frame buffer.
- Built-in webcams send MJPEG, which is decoded into new buffers straight away, so they
  don't hit this.

The fixes, both installed automatically when the app is present:

- **Cheese** can read cameras without PipeWire. The `/usr/local/bin/cheese` wrapper starts it
  without GStreamer's PipeWire and libcamera plugins, so it opens `/dev/video10` directly.
  It comes first in `PATH`, and a D-Bus service override points the app grid at it too
  (GNOME Shell starts Cheese over D-Bus, not through `PATH`). Tested: 0 crashes in 8 launches, against
  5 of 5 crashing through PipeWire. Side benefit: the built-in webcam is no longer listed
  twice.
- **Snapshot** only reads cameras through PipeWire. `gst-pwcopy` is a small GStreamer tracer
  that sets `always-copy=true` on every `pipewiresrc`, so each frame is copied into app-owned
  memory (about 600 KB per frame). `/usr/local/bin/snapshot` loads it and comes first in
  `PATH`. Tested: 0 crashes in 15 launches, against 5 of 10 crashing without it.

The fixes only apply to apps started through these wrappers. Running `/usr/bin/cheese` or
`/usr/bin/snapshot` directly bypasses them.

The endoscope only appears in apps **while it is plugged in**. That comes from
`exclusive_caps=1`.

## Troubleshooting

**Service fails with `usb setup: Resource busy`.** Another process holds the camera, for
example a manual `sudo supercamera-bridge` you left running. Stop that process, then
unplug and replug the endoscope. If the unit hit its start limit, run
`sudo systemctl reset-failed supercamera-webcam` first.

**The built-in webcam shows up twice in Cheese**, once by name and once as something like
`\_SB_.PC00.XHCI.RHUB.HS06-6:1.0-30c9:00ff`. GStreamer's **libcamera** plugin lists the same
UVC camera a second time. The Cheese fix above removes the duplicate. If you still see it,
Cheese was started without the fix (from a terminal as `/usr/bin/cheese`, or a Cheese
instance was already running during install, in which case quit it and start it again).

**Cheese/Snapshot crashes on every launch** (without the fixes) after you once picked the
endoscope in it. The app reopens the last camera it used. Reset it:

```bash
gsettings reset org.gnome.Cheese camera
gsettings reset org.gnome.Snapshot last-camera-id
```

**Endoscope missing from PipeWire's camera list, but `ffplay /dev/video10` works.** PipeWire
1.0 / WirePlumber 0.4 probe a V4L2 device's capabilities only once. Because of
`exclusive_caps=1`, a probe made before the endoscope was streaming finds no camera.
Run `systemctl --user restart wireplumber` with the endoscope plugged in, or reboot.

**Frame rate drops or the picture stutters.** Watch the 5-second stats with
`journalctl -u supercamera-webcam -f`:
- `dropped (viewer too slow)`: the app reading `/dev/video10` can't keep up. The bridge drops
  frames instead of stalling.
- `timeouts` or a large `max gap` on the `usb:` line: the camera itself went quiet. Try
  another port or cable, and avoid USB hubs and docks without proper USB 3 support.

About once a minute the camera sends one oversized (~59 KB) garbage packet. The decoder
skips it and you lose one frame. This is expected.

## Debugging and development

The bridge can record and replay the raw USB stream, so you can work on the decoder
without the camera:

```bash
sudo systemctl stop supercamera-webcam
./supercamera-bridge --raw capture.raw > /dev/null      # record (Ctrl-C to stop)
./supercamera-bridge --replay capture.raw > out.mjpeg   # decode offline
ffplay -f mjpeg out.mjpeg
```

Running the bridge by hand needs access to the USB device. The udev rule grants it to the
logged-in user and the `video` group. Without the rule, run it with `sudo`.

Why the bridge differs from the upstream proof of concept: when the host reads late, the
camera merges several protocol packets into one bulk transfer, or splits one packet across
two transfers. Upstream assumes one packet per transfer and loses sync. This bridge parses
the USB data as a byte stream instead.

`experimental/` holds an earlier, abandoned attempt to fix the PipeWire apps by
publishing the camera to PipeWire separately, with notes. `install.sh` does not install it.

## Uninstall

```bash
sudo ./uninstall.sh
```

## Credits and license

The USB protocol handling comes from
[hbens/geek-szitman-supercamera](https://github.com/hbens/geek-szitman-supercamera) (CC0).
`upstream_supercamera_poc.cpp` keeps the original for reference (commit in `UPSTREAM`).

This repository is released under [CC0 1.0](LICENSE), the same terms as upstream.
