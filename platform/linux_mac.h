#pragma once

#include <ifaddrs.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <netpacket/packet.h>
#include <stdint.h>
#include <string.h>

// Keep existing Pi identities. For other interface names prefer a globally
// assigned address, breaking ties deterministically regardless of list order.
inline bool select_linux_mac(const ifaddrs *interfaces, uint8_t out[6]) {
	static const char *const preferred[] = {"eth0", "eth1", "wlan0", "wlan1"};
	static const uint8_t zero[6] = {};
	constexpr unsigned count = sizeof(preferred) / sizeof(preferred[0]);
	unsigned best = count + 2;
	bool found = false;
	for (auto *it = interfaces; it; it = it->ifa_next) {
		if (!it->ifa_name || !it->ifa_addr || it->ifa_addr->sa_family != AF_PACKET ||
			(it->ifa_flags & IFF_LOOPBACK)) continue;
		const auto *link = reinterpret_cast<const sockaddr_ll *>(it->ifa_addr);
		const auto *mac = link->sll_addr;
		if (link->sll_hatype != ARPHRD_ETHER || link->sll_halen != 6 ||
			(mac[0] & 1) || !memcmp(mac, zero, 6)) continue;
		unsigned rank = count + ((mac[0] & 2) != 0);
		for (unsigned i = 0; i < count; ++i) {
			if (!strcmp(it->ifa_name, preferred[i])) {
				rank = i;
				break;
			}
		}
		if (rank > best || (rank == best && memcmp(mac, out, 6) >= 0)) continue;
		memcpy(out, mac, 6);
		best = rank;
		found = true;
	}
	return found;
}
