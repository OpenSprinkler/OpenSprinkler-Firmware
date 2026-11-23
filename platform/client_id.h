#pragma once

#include <cstddef>
#include <cstdint>

#if !defined(ARDUINO)
// Stable per-device identity for the Linux builds (OSPI, DEMO), used to build
// the MQTT client ID.
//
// OpenSprinkler::load_hardware_mac() only knows eth0, eth1, wlan0 and wlan1.
// Without one of those it returns the shared software MAC
// 00:69:69:2D:31:<device id>. Systems with predictable interface names (end0,
// enp3s0, wlp2s0, enx<mac>, ...) and some containers end up there, and every
// such unit would then announce the same client ID. Two units on one broker
// kick each other off in a loop.

// True if mac is the software fallback from load_hardware_mac().
bool client_id_is_software_mac(const uint8_t mac[6]);

// Pick the identity from interface MACs in enumeration order. Skips all-zero
// and multicast addresses and prefers globally administered ones (physical
// NICs) over locally administered ones (bridges, veth pairs, VPNs, which come
// and go). Returns false if there is no usable address.
bool client_id_pick_mac(const uint8_t macs[][6], size_t count, uint8_t out[6]);

// Use the first 12 hex digits of a machine-id file ("0123456789abcdef...").
bool client_id_from_machine_id(const char* text, uint8_t out[6]);

// Interface MACs via getifaddrs() (any interface, not just four names), then
// /etc/machine-id. Returns false if the host offers neither.
bool client_id_discover(uint8_t out[6]);
#endif
