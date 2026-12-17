#pragma once
#include <stdint.h>

class NtpSync {
	bool configured = false;
	bool restart = false;
	bool waiting = false;
	uint32_t started = 0;
	uint32_t retry_ms = 60000;
public:
	enum Action { None, Start, Apply, Stop };
	Action poll(uint32_t ms, bool enabled, bool requested, bool online, bool busy, bool received) {
		if (!enabled) {
			bool stop = configured;
			configured = waiting = restart = false;
			return stop ? Stop : None;
		}
		if (requested) restart = true;
		if (!configured || restart) {
			if (!online) return None;
			restart = false;
			configured = waiting = true;
			retry_ms = 60000;
			started = ms;
			return Start;
		}
		if (received) {
			if (busy) return None;
			waiting = false;
			return Apply;
		}
		// Background SNTP handles periodic refresh. Bound its initial retry
		// interval when the LAN is up but the upstream router isn't ready.
		if (waiting && online && uint32_t(ms - started) >= retry_ms) {
			started = ms;
			retry_ms = retry_ms >= 150000 ? 300000 : retry_ms * 2;
			return Start;
		}
		return None;
	}
};

uint32_t poll_ntp(bool enabled, bool requested, bool online, bool busy, const uint8_t *ip);
