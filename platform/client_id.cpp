#include "platform/client_id.h"

#if !defined(ARDUINO)

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <netpacket/packet.h>
#include <stdio.h>
#include <string.h>

bool client_id_is_software_mac(const uint8_t mac[6]) {
	static const uint8_t prefix[5] = {0x00, 0x69, 0x69, 0x2D, 0x31};
	return memcmp(mac, prefix, sizeof(prefix)) == 0;
}

bool client_id_pick_mac(const uint8_t macs[][6], size_t count, uint8_t out[6]) {
	static const uint8_t zero[6] = {0};
	const uint8_t* local = NULL;
	for (size_t i = 0; i < count; i++) {
		const uint8_t* mac = macs[i];
		if (!memcmp(mac, zero, 6) || (mac[0] & 0x01)) continue;
		if (!(mac[0] & 0x02)) {
			memcpy(out, mac, 6);
			return true;
		}
		if (!local) local = mac;
	}
	if (!local) return false;
	memcpy(out, local, 6);
	return true;
}

bool client_id_from_machine_id(const char* text, uint8_t out[6]) {
	uint8_t id[6] = {0};
	bool nonzero = false;
	for (int i = 0; i < 12; i++) {
		char c = text ? text[i] : 0;
		uint8_t v;
		if (c >= '0' && c <= '9') v = c - '0';
		else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
		else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
		else return false;
		id[i / 2] = (uint8_t)((id[i / 2] << 4) | v);
		if (v) nonzero = true;
	}
	if (!nonzero) return false;
	memcpy(out, id, 6);
	return true;
}

bool client_id_discover(uint8_t out[6]) {
	enum { MAX_IFACES = 32 };
	uint8_t macs[MAX_IFACES][6];
	size_t count = 0;

	struct ifaddrs* list = NULL;
	if (getifaddrs(&list) == 0) {
		for (struct ifaddrs* ifa = list; ifa && count < MAX_IFACES; ifa = ifa->ifa_next) {
			if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_PACKET) continue;
			if (ifa->ifa_flags & IFF_LOOPBACK) continue;
			const struct sockaddr_ll* ll = (const struct sockaddr_ll*)ifa->ifa_addr;
			if (ll->sll_hatype != ARPHRD_ETHER || ll->sll_halen != 6) continue;
			memcpy(macs[count++], ll->sll_addr, 6);
		}
		freeifaddrs(list);
	}
	if (client_id_pick_mac(macs, count, out)) return true;

	static const char* const files[] = {"/etc/machine-id", "/var/lib/dbus/machine-id"};
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		FILE* f = fopen(files[i], "r");
		if (!f) continue;
		char text[64] = {0};
		size_t n = fread(text, 1, sizeof(text) - 1, f);
		fclose(f);
		text[n] = 0;
		if (client_id_from_machine_id(text, out)) return true;
	}
	return false;
}

#endif
