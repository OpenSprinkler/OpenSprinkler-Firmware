#include "platform/loop_stats.h"
#include <cassert>

int main() {
	LoopStats stats;
	stats.begin(UINT32_MAX - 499);
	stats.finish(stats.network_ms, 100);
	stats.finish(stats.mqtt_ms, 125);
	assert(stats.network_ms == 600 && stats.mqtt_ms == 25);
	stats.begin(250);
	assert(stats.loop_max_ms == 750 && stats.uptime_s == 0);
	stats.finish(stats.network_ms, 253);
	assert(stats.network_ms == 600);
	stats.begin(500);
	assert(stats.loop_max_ms == 750 && stats.uptime_s == 1);
	stats.begin(12500);
	assert(stats.loop_max_ms == 12000 && stats.uptime_s == 13);
}
