# Needs: apt install libgstreamer1.0-dev
libgstpwcopy.so: pwcopy.c
	cc -shared -fPIC -O2 -Wall -Wextra -o $@ $< $$(pkg-config --cflags --libs gstreamer-1.0)

clean:
	rm -f libgstpwcopy.so
.PHONY: clean
