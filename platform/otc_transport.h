#pragma once

#include <stdint.h>
#include <string.h>
#include "defines.h"

constexpr uint8_t otc_wss_default(bool factory_reset, bool secure_supported) {
	return factory_reset && secure_supported ? 1 : 0;
}

struct OtcEndpoint {
	const char *host;
	uint32_t port;
};

inline OtcEndpoint otc_endpoint(const char *host, uint32_t port, bool secure) {
	if (secure && port == DEFAULT_OTC_PORT_DEV && !strcmp(host, DEFAULT_OTC_SERVER_DEV))
		return {"ws.openthings.io", 443};
	return {host, port};
}
