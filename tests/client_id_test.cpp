#include "platform/client_id.h"

#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

typedef uint8_t mac_t[6];

static bool same(const uint8_t* a, std::initializer_list<int> b) {
	size_t i = 0;
	for (int v : b) if (a[i++] != (uint8_t)v) return false;
	return true;
}

int main() {
	// The software MAC from load_hardware_mac() is recognised for any device id.
	for (int id : {0, 1, 255}) {
		uint8_t sw[6] = {0x00, 0x69, 0x69, 0x2D, 0x31, (uint8_t)id};
		assert(client_id_is_software_mac(sw));
	}
	uint8_t real[6] = {0xDC, 0xA6, 0x32, 0x51, 0x6C, 0xBF};
	assert(!client_id_is_software_mac(real));

	uint8_t out[6];
	// One physical NIC, whatever it is called.
	mac_t one[] = {{0xD8, 0x3A, 0xDD, 0xB7, 0x17, 0xB1}};
	assert(client_id_pick_mac(one, 1, out) && same(out, {0xD8, 0x3A, 0xDD, 0xB7, 0x17, 0xB1}));

	// Physical NIC beats earlier docker0 / veth / bridge entries (locally administered).
	mac_t mixed[] = {{0x02, 0x42, 0xAC, 0x11, 0x00, 0x01}, {0xFA, 0x01, 0x02, 0x03, 0x04, 0x05},
	                 {0xDC, 0xA6, 0x32, 0x51, 0x6C, 0xC0}, {0xDC, 0xA6, 0x32, 0x51, 0x6C, 0xBF}};
	assert(client_id_pick_mac(mixed, 4, out) && same(out, {0xDC, 0xA6, 0x32, 0x51, 0x6C, 0xC0}));

	// Only locally administered addresses: still usable, first one wins.
	mac_t local[] = {{0x02, 0x42, 0xAC, 0x11, 0x00, 0x01}, {0x06, 0x00, 0x00, 0x00, 0x00, 0x02}};
	assert(client_id_pick_mac(local, 2, out) && same(out, {0x02, 0x42, 0xAC, 0x11, 0x00, 0x01}));

	// Zero and multicast addresses are never an identity.
	mac_t bad[] = {{0, 0, 0, 0, 0, 0}, {0x01, 0x00, 0x5E, 0x00, 0x00, 0x01}};
	assert(!client_id_pick_mac(bad, 2, out));
	assert(!client_id_pick_mac(bad, 0, out));

	// machine-id: first 12 hex digits, either case; junk and all-zero are refused.
	assert(client_id_from_machine_id("0123456789abcdef0123456789abcdef\n", out) &&
	       same(out, {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB}));
	assert(client_id_from_machine_id("FEDCBA987654FEDCBA9876543210fedc", out) &&
	       same(out, {0xFE, 0xDC, 0xBA, 0x98, 0x76, 0x54}));
	assert(!client_id_from_machine_id("", out));
	assert(!client_id_from_machine_id(NULL, out));
	assert(!client_id_from_machine_id("0123456789a", out));
	assert(!client_id_from_machine_id("0123456789xyz", out));
	assert(!client_id_from_machine_id("000000000000000000000000000000", out));

	// The real host: report what it finds (a minimal container may have neither).
	if (client_id_discover(out)) {
		printf("discover: %02X%02X%02X%02X%02X%02X\n", out[0], out[1], out[2], out[3], out[4], out[5]);
	} else {
		printf("discover: no usable interface or machine-id on this host\n");
	}
	return 0;
}
