all: supercamera-bridge pwcopy

supercamera-bridge: supercamera-bridge.cpp
	g++ -std=c++20 -O2 -Wall -Wextra -o $@ $< -lusb-1.0

# GStreamer tracer that stops GNOME Snapshot crashing on the endoscope.
# Optional: needs libgstreamer1.0-dev, skipped with a note if it's missing.
pwcopy:
	@if pkg-config --exists gstreamer-1.0; then $(MAKE) -C gst-pwcopy; \
	else echo "note: skipping gst-pwcopy (Snapshot fix): apt install libgstreamer1.0-dev"; fi

clean:
	rm -f supercamera-bridge
	$(MAKE) -C gst-pwcopy clean
.PHONY: all pwcopy clean
