#include "platform/otc_transport.h"
#include <cassert>

int main() {
	static_assert(otc_wss_default(false, true) == 0, "Upgraded controllers retain WS");
	static_assert(otc_wss_default(true, true) == 1, "New secure-capable controllers prefer WSS");
	static_assert(otc_wss_default(true, false) == 0, "Unsupported hardware stays on WS");
	auto endpoint = otc_endpoint(DEFAULT_OTC_SERVER_DEV, DEFAULT_OTC_PORT_DEV, true);
	assert(!strcmp(endpoint.host, "ws.openthings.io") && endpoint.port == 443);
	endpoint = otc_endpoint(DEFAULT_OTC_SERVER_DEV, DEFAULT_OTC_PORT_DEV, false);
	assert(!strcmp(endpoint.host, DEFAULT_OTC_SERVER_DEV) && endpoint.port == DEFAULT_OTC_PORT_DEV);
	endpoint = otc_endpoint("custom.example", 8443, true);
	assert(!strcmp(endpoint.host, "custom.example") && endpoint.port == 8443);
	endpoint = otc_endpoint(DEFAULT_OTC_SERVER_DEV, 8081, true);
	assert(!strcmp(endpoint.host, DEFAULT_OTC_SERVER_DEV) && endpoint.port == 8081);
}
