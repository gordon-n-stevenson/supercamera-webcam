# Experimental: publish the endoscope to PipeWire (NOT installed)

Goal (2026-12-05): make the endoscope usable in PipeWire camera apps (Cheese, Snapshot).

Result: does not work reliably on Ubuntu 24.04 (PipeWire 1.0.5, WirePlumber 0.4.17, GStreamer 1.24.2).

- PipeWire's own V4L2 source for /dev/video10 is missing or stale. v4l2loopback
  exclusive_caps=1 flips caps at runtime, and PipeWire probes them only once.
  Neither a udev change event nor a chmod toggle refreshed it; only
  `systemctl --user restart wireplumber` did.
- `supercamera-pipewire` publishes /dev/video10 via pipewiresink (mode=provide).
  Headless pipewiresrc readers get correct frames in YUY2 and MJPEG across
  reconnects. I420 breaks on reconnect: "plane num not matching, meta:3 buffer:1".
- Cheese 44.1 and Snapshot 46.2 still segfault on this source in every format
  tried (YUY2, I420, MJPEG). The core dumps all show the app reading a PipeWire
  buffer after it was unmapped: Cheese in ORC videoconvert, Snapshot in memcpy
  and in jpegdec's EOI check. Snapshot crashed in 2 of 3 launches that opened
  directly on the endoscope; switching to it inside the app worked once.
- The built-in HP camera (UVC, MJPEG via PipeWire's V4L2 source) works fine in
  both apps.

Update (later on 2026-12-05): after a reboot, with the normal install only (none of the
files here active), Cheese shows and plays the endoscope through PipeWire's own V4L2
source. The earlier crashes may have come from the stale source or from these experiments
being active. Snapshot has not been retested.
After a replug, Cheese and Snapshot both segfaulted again (same signatures as above), so
the post-reboot success was luck, not a fix.

Files here: the publisher script, its user unit, and a WirePlumber rule that hides
PipeWire's own /dev/video10 source. Revisit on a newer PipeWire (1.2+).

Resolved (later on 2026-12-05): the crashes are a PipeWire 1.0 use-after-free that hits raw
frames from a device without DMA-BUF export. See "Why Cheese and Snapshot need a fix" in the
top-level README. The fixes there (the cheese wrapper, gst-pwcopy) replace everything in this folder.
