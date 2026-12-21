#pragma once

#include <stdint.h>
#include <string.h>

namespace wifi_recovery {

struct Candidate {
	uint8_t bssid[6] = {};
	uint8_t channel = 0;
	int32_t rssi = -127;
	bool valid = false;
	bool matches(const uint8_t *address) const { return valid && address && !memcmp(bssid, address, 6); }
};

// Connection-time selection only. Never retains scan pointers or credentials.
class CandidateSelector {
public:
	void begin() { best_ = Candidate(); }
	void offer(uint32_t now, const uint8_t *bssid, int32_t channel, int32_t rssi) {
		if (!bssid || channel < 1 || channel > 14 || rssi >= 0 || rssi < -127 || (bssid[0] & 1)) return;
		bool nonzero = false;
		for (unsigned i = 0; i < 6; ++i) nonzero |= bssid[i] != 0;
		if (!nonzero) return;
		for (const auto &failed : failures_) {
			if (failed.ap.matches(bssid) && uint32_t(now - failed.since) < 1800000UL) return;
		}
		if (best_.valid && rssi <= best_.rssi) return;
		memcpy(best_.bssid, bssid, 6);
		best_.channel = channel;
		best_.rssi = rssi;
		best_.valid = true;
	}
	void failed(uint32_t now, const Candidate &candidate) {
		if (!candidate.valid) return;
		Failure &record = failures_[slot_++ % 4];
		record.ap = candidate;
		record.since = now;
	}
	const Candidate &best() const { return best_; }

private:
	struct Failure { Candidate ap; uint32_t since = 0; } failures_[4];
	uint8_t slot_ = 0;
	Candidate best_;
};

inline bool matching_ssid(const char *saved, const uint8_t *candidate, size_t capacity) {
	if (!saved || !candidate || !*saved) return false;
	const size_t length = strlen(saved);
	size_t visible = 0;
	while (visible < capacity && candidate[visible]) ++visible;
	return length == visible && !memcmp(saved, candidate, length);
}

} // namespace wifi_recovery
