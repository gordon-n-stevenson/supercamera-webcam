supercamera-bridge: supercamera-bridge.cpp
	g++ -std=c++20 -O2 -Wall -Wextra -o $@ $< -lusb-1.0

clean:
	rm -f supercamera-bridge
.PHONY: clean
