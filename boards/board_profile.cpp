#include "board_profile.h"

#if defined(ESP8266)
#include <pgmspace.h>
#define OSBOARD_PROGMEM PROGMEM
#else
#define OSBOARD_PROGMEM
#endif

namespace osboard {
namespace {

const BoardProfile UNKNOWN_PROFILE OSBOARD_PROGMEM = {
	{{UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 {UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 {UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN,
	 UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	0,
	CAP_NONE,
	0,
};

const BoardProfile OS30_PROFILE OSBOARD_PROGMEM = {
	{{IO_EXPANDER_PIN_BASE + 1, 0, IO_EXPANDER_PIN_BASE + 3},
	 {12, 13, UNUSED_PIN, UNUSED_PIN},
	 {UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 14, 16, IO_EXPANDER_PIN_BASE + 6, IO_EXPANDER_PIN_BASE + 7,
	 UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	2,
	CAP_NONE,
	0,
};

const BoardProfile OS31_PROFILE OSBOARD_PROGMEM = {
	{{IO_EXPANDER_PIN_BASE + 10, IO_EXPANDER_PIN_BASE + 11, IO_EXPANDER_PIN_BASE + 12},
	 {IO_EXPANDER_PIN_BASE + 8, IO_EXPANDER_PIN_BASE + 9, UNUSED_PIN, UNUSED_PIN},
	 {UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 14, 16, IO_EXPANDER_PIN_BASE + 13, IO_EXPANDER_PIN_BASE + 14,
	 IO_EXPANDER_PIN_BASE + 15, UNUSED_PIN, UNUSED_PIN, 12, UNUSED_PIN},
	2,
	CAP_NONE,
	0,
};

const BoardProfile OS32_33_PROFILE OSBOARD_PROGMEM = {
	{{2, 0, IO_EXPANDER_PIN_BASE + 12},
	 {3, 10, UNUSED_PIN, UNUSED_PIN},
	 {UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 UNUSED_PIN, 15, IO_EXPANDER_PIN_BASE + 13, IO_EXPANDER_PIN_BASE + 14,
	 UNUSED_PIN, IO_EXPANDER_PIN_BASE + 8, IO_EXPANDER_PIN_BASE + 15, UNUSED_PIN, UNUSED_PIN},
	2,
	CAP_ETHERNET,
	0,
};

const BoardProfile OS34_PROFILE OSBOARD_PROGMEM = {
	{{2, 0, IO_EXPANDER_PIN_BASE + 12},
	 {3, 10, IO_EXPANDER_PIN_BASE + 10, IO_EXPANDER_PIN_BASE + 11},
	 {UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 UNUSED_PIN, 15, IO_EXPANDER_PIN_BASE + 13, IO_EXPANDER_PIN_BASE + 14,
	 UNUSED_PIN, IO_EXPANDER_PIN_BASE + 8, IO_EXPANDER_PIN_BASE + 15, UNUSED_PIN, UNUSED_PIN},
	4,
	CAP_ETHERNET,
	0,
};

const BoardProfile OS40_PROFILE OSBOARD_PROGMEM = {
	{{IO_EXPANDER_PIN_BASE + 8, 9, IO_EXPANDER_PIN_BASE + 9},
	 {1, 2, 3, 6},
	 {4, 16, 17, 5},
	 UNUSED_PIN, 7, IO_EXPANDER_PIN_BASE + 13, IO_EXPANDER_PIN_BASE + 14,
	 UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	4,
	CAP_ETHERNET,
	0x0F,
};

const BoardProfile OSPI_PROFILE OSBOARD_PROGMEM = {
	{{24, 18, 10},
	 {14, 23, UNUSED_PIN, UNUSED_PIN},
	 {UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 UNUSED_PIN, 15, UNUSED_PIN, UNUSED_PIN,
	 UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	2,
	CAP_NONE,
	0,
};

const BoardProfile DEMO_PROFILE OSBOARD_PROGMEM = {
	{{0, 0, 0},
	 {0, 0, 0, 0},
	 {UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 0, 0, 0, 0, 0, 0, 0, 0, UNUSED_PIN},
	2,
	CAP_NONE,
	0,
};

const BoardProfile VIRIDROP_V22_PROFILE OSBOARD_PROGMEM = {
	// B1: none, B2: the C6 dev board's BOOT key (GPIO9), B3: recessed Wi-Fi reset on U5 IO1_4
	{{UNUSED_PIN, 9, IO_EXPANDER_PIN_BASE + 12},
	 // Flow (J4 S1) -> GPIO1, Rain (J4 S2) -> GPIO2; the board has its own 10k pull-ups
	 {1, 2, UNUSED_PIN, UNUSED_PIN},
	 {UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN},
	 UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN,  // no RF, AC only (no boost)
	 UNUSED_PIN, UNUSED_PIN, UNUSED_PIN, UNUSED_PIN,  // no latch drive, no expander IRQ
	 VIRIDROP_STATUS_LED_PIN},
	2,
	CAP_NONE, // no Ethernet on v2.2 (the next board keeps GPIO 10, 11, 18-21 free for it)
	0,
};

#if defined(ESP8266)
BoardProfile active_profile = {};
#elif defined(OSPI)
const BoardProfile* active_profile = &OSPI_PROFILE;
#else
const BoardProfile* active_profile = &DEMO_PROFILE;
#endif
ProfileId active_profile_id = PROFILE_UNKNOWN;

} // namespace

const BoardProfile& active() {
#if defined(ESP8266)
	return active_profile;
#else
	return *active_profile;
#endif
}

void select(ProfileId id) {
	const BoardProfile* profile;
	switch (id) {
	case PROFILE_OS_30:
		profile = &OS30_PROFILE;
		break;
	case PROFILE_OS_31:
		profile = &OS31_PROFILE;
		break;
	case PROFILE_OS_32_33:
		profile = &OS32_33_PROFILE;
		break;
	case PROFILE_OS_34:
		profile = &OS34_PROFILE;
		break;
	case PROFILE_OS_40:
		profile = &OS40_PROFILE;
		break;
	case PROFILE_OSPI_BOARD:
		profile = &OSPI_PROFILE;
		break;
	case PROFILE_DEMO_BOARD:
		profile = &DEMO_PROFILE;
		break;
	case PROFILE_VIRIDROP_V22:
		profile = &VIRIDROP_V22_PROFILE;
		break;
	default:
		profile = &UNKNOWN_PROFILE;
		id = PROFILE_UNKNOWN;
		break;
	}
	active_profile_id = id;
#if defined(ESP8266)
	memcpy_P(&active_profile, profile, sizeof(active_profile));
#else
	active_profile = profile;
#endif
}

ProfileId active_id() {
	return active_profile_id;
}

bool has(Capability capability) {
	return (active().capabilities & capability) != 0;
}

} // namespace osboard
