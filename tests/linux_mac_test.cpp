#include "platform/linux_mac.h"
#include <cassert>

int main() {
	uint8_t selected[6] = {};
	char bridge[] = "docker0", wired[] = "enp1s0", legacy[] = "wlan0";
	sockaddr_ll a{}, b{};
	a.sll_family = AF_PACKET;
	a.sll_hatype = ARPHRD_ETHER;
	a.sll_halen = 6;
	b = a;
	ifaddrs first{}, second{};
	first.ifa_name = bridge;
	first.ifa_addr = reinterpret_cast<sockaddr *>(&a);
	first.ifa_next = &second;
	second.ifa_name = wired;
	second.ifa_addr = reinterpret_cast<sockaddr *>(&b);
	assert(!select_linux_mac(nullptr, selected));
	assert(!select_linux_mac(&first, selected));
	a.sll_addr[0] = 1;
	assert(!select_linux_mac(&first, selected));
	a.sll_addr[0] = 2;
	b.sll_addr[0] = 4;
	assert(select_linux_mac(&first, selected) && selected[0] == 4);
	first.ifa_name = legacy;
	assert(select_linux_mac(&first, selected) && selected[0] == 2);
	first.ifa_flags = IFF_LOOPBACK;
	assert(select_linux_mac(&first, selected) && selected[0] == 4);
	second.ifa_addr = nullptr;
	assert(!select_linux_mac(&first, selected));
}
