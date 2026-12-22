#ifdef OTF_LINUX_WSS
#include "platform/clock.h"
#include "platform/wss_roots.h"
#include <cstring>
#include <ctime>

bool linuxCloudClockReady() {
	return std::time(nullptr) >= static_cast<time_t>(MIN_VALID_UTC);
}

const char *linuxCloudTrustAnchors(const char *host) {
	// Supplement the OS trust store for the managed service on older systems.
	return !std::strcmp(host, "ws.openthings.io") ? wss_roots : nullptr;
}
#endif
