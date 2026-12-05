-- Supercamera endoscope: don't let PipeWire make its own V4L2 source for the
-- v4l2loopback device /dev/video10. With exclusive_caps=1 that source is
-- missing or stale (caps are probed once, before the bridge streams).
-- supercamera-pipewire publishes the camera to PipeWire instead.
-- Installed to ~/.config/wireplumber/main.lua.d/ (WirePlumber 0.4).
table.insert(v4l2_monitor.rules, {
  matches = {
    {
      { "api.v4l2.path", "equals", "/dev/video10" },
    },
  },
  apply_properties = {
    ["device.disabled"] = true,
  },
})
