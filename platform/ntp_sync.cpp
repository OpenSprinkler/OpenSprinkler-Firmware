#if defined(ARDUINO)
#include "platform/ntp_sync.h"
#include "platform/clock.h"
#include <Arduino.h>
#include <atomic>
#include <IPAddress.h>
#if defined(ESP32)
#include <esp_sntp.h>
#else
#include <coredecls.h>
#include <lwip/apps/sntp.h>
#endif

static std::atomic<bool> received{false};

uint32_t poll_ntp(bool enabled, bool requested, bool online, bool busy, const uint8_t *ip) {
	static NtpSync sync;
	static char address[16]; // configTime retains this pointer.
	switch (sync.poll(millis(), enabled, requested, online, busy, received.load())) {
	case NtpSync::Stop:
#if defined(ESP32)
		esp_sntp_stop();
#else
		sntp_stop();
#endif
		received.store(false);
		break;
	case NtpSync::Start:
		received.store(false);
#if defined(ESP32)
		sntp_set_time_sync_notification_cb([](struct timeval *) { received.store(true); });
#else
		settimeofday_cb([](bool from_sntp) { if (from_sntp) received.store(true); });
#endif
		if (ip[0]) {
			snprintf(address, sizeof(address), "%u.%u.%u.%u", ip[0], ip[1], ip[2], ip[3]);
			configTime(0, 0, address, "time.google.com", "time.nist.gov");
		} else {
			configTime(0, 0, "time.google.com", "time.nist.gov", "time.windows.com");
		}
		break;
	case NtpSync::Apply: {
		received.store(false);
		// Read current UTC, not the timestamp of a possibly deferred callback.
		const time_t utc = time(nullptr);
		return utc >= MIN_VALID_UTC && uint64_t(utc) <= UINT32_MAX ? uint32_t(utc) : 0;
	}
	case NtpSync::None:
		break;
	}
	return 0;
}
#endif
