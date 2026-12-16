#pragma once
#include <stdint.h>

// Main-loop only. Unsigned differences survive millis() wrapping; keep the
// fractional second rather than rounding each short interval down to zero.
struct LoopStats {
	uint32_t uptime_s = 0;
	uint32_t loop_max_ms = 0;
	uint32_t network_ms = 0;
	uint32_t mqtt_ms = 0;
	uint32_t watering_ms = 0;
	uint32_t sync_ms = 0;
	uint32_t weather_ms = 0;
	uint32_t notify_ms = 0;

	void begin(uint32_t now) {
		if (started) {
			uint32_t gap = now - last;
			if (gap > loop_max_ms) loop_max_ms = gap;
			uptime_s += gap / 1000;
			remainder += gap % 1000;
			if (remainder >= 1000) {
				++uptime_s;
				remainder -= 1000;
			}
		} else {
			started = true;
		}
		last = mark = now;
	}

	void finish(uint32_t& peak, uint32_t now) {
		const uint32_t elapsed = now - mark;
		if (elapsed > peak) peak = elapsed;
		mark = now;
	}

private:
	uint32_t last = 0, mark = 0;
	uint16_t remainder = 0;
	bool started = false;
};

extern LoopStats loop_stats;
