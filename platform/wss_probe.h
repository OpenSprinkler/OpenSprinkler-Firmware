#pragma once
#include <stdint.h>

#ifdef OTF_ESP32_WSS
// Main-loop-only OTA interlock. False means TLS setup is still unwinding.
bool pause_cloud_for_update();
bool cloud_update_hold();
struct WssSetupStatus {
	const char *state;
	uint32_t age_ms;
};
WssSetupStatus wss_setup_status();
#endif
