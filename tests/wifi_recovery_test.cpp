#include "services/wifi_recovery.h"
#include "services/wifi_ap_selection.h"

#include <cassert>
#include <cstdio>
#include <cstdint>

using wifi_recovery::Recovery;
using Action = Recovery::Action;
using State = Recovery::State;

static Action step(Recovery &r, uint32_t now, bool online = false,
	bool failed = false, bool blocked = false, bool linked = false) {
	return r.step(now, online, linked || online, failed, blocked);
}

static void check_hint_and_deadlines() {
	Recovery r;
	assert(step(r, 1000) == Action::None);
	r.start(1000, true);
	assert(step(r, 1099) == Action::None);
	assert(step(r, 1100) == Action::ConnectHint);
	assert(step(r, 1101, false, true) == Action::None); // Stale status.
	assert(step(r, 11099, false, true) == Action::None);
	assert(step(r, 11100, false, true) == Action::Cancel);
	assert(r.failures() == 1 && !r.hint_allowed());
	assert(step(r, 16099) == Action::None);
	assert(step(r, 16100) == Action::ConnectPlain);
	// Association without a usable IP is allowed the full DHCP deadline.
	assert(step(r, 46099, false, true, false, true) == Action::None);
	assert(step(r, 46100, false, false, false, true) == Action::Cancel);
	assert(r.timeouts() == 1 && r.retry_in_ms(46100) == 5000);
	assert(step(r, 51100) == Action::ConnectPlain);
	assert(step(r, 51000 + 200, true) == Action::None);
	assert(r.state() == State::Online && r.ever_online());
	assert(r.last_outage_ms() == 0); // Initial boot is not a measured outage.
}

static void check_backoff_and_flapping() {
	Recovery r;
	r.start(0, false);
	uint32_t now = 100;
	const uint32_t waits[] = {5000, 10000, 20000, 40000, 60000, 60000};
	for (auto wait : waits) {
		assert(step(r, now) == Action::ConnectPlain);
		now += Recovery::failure_grace_ms;
		assert(step(r, now, false, true) == Action::Cancel);
		assert(r.retry_in_ms(now) == wait);
		assert(step(r, now + wait - 1) == Action::None);
		now += wait;
	}
	assert(step(r, now) == Action::ConnectPlain);
	assert(step(r, ++now, true) == Action::None);
	assert(step(r, ++now) == Action::Cancel);
	assert(r.retry_in_ms(now) == 60000); // Short session does not reset backoff.
	now += 60000;
	assert(step(r, now) == Action::ConnectPlain);
	assert(step(r, ++now, true) == Action::None);
	assert(r.last_outage_ms() == 60001);
	now += Recovery::stable_ms;
	assert(step(r, now, true) == Action::None);
	assert(step(r, ++now) == Action::Cancel);
	assert(r.retry_in_ms(now) == 5000);
	assert(r.connections() == 2 && r.disconnects() == 2);
}

static void check_cancel_hold_and_rollover() {
	Recovery r;
	const uint32_t start = UINT32_MAX - 1000;
	r.start(start, false);
	assert(step(r, start + 100, false, false, true) == Action::None);
	assert(step(r, start + 59999, false, false, true) == Action::None);
	assert(step(r, start + 60000, false, false, true) == Action::ConnectPlain);
	assert(step(r, start + 89999) == Action::None);
	assert(step(r, start + 90000, false, false, true) == Action::Cancel);
	// A cancelled attempt's late IP cannot be accepted during the wait.
	assert(step(r, start + 90001, true) == Action::None);
	assert(step(r, start + 95000, false, false, false, true) == Action::Cancel);
	assert(r.connections() == 0 && r.attempts() == 1);
	assert(step(r, start + 105000) == Action::ConnectPlain);
}

// A simple radio model: an AP search without a router ends after 3 seconds;
// the policy only treats the failure as terminal after its grace interval.
// Check every possible router-return second in outages up to one hour.
static void check_long_outages() {
	uint32_t worst = 0;
	for (uint32_t return_at = 180000; return_at <= 3600000; return_at += 1000) {
		Recovery r;
		r.start(0, false);
		bool active = false;
		uint32_t attempt_at = 0;
		for (uint32_t now = 0; now <= return_at + 75000; now += 100) {
			const bool online = active && now - attempt_at >= 3000 && attempt_at >= return_at;
			const bool failed = active && now - attempt_at >= 3000 && attempt_at < return_at;
			const Action a = step(r, now, online, failed);
			if (a == Action::ConnectPlain) {
				assert(!active);
				active = true;
				attempt_at = now;
			} else if (a == Action::Cancel) {
				assert(active);
				active = false;
			}
			if (r.state() == State::Online) {
				assert(now >= return_at);
				const uint32_t delay = now - return_at;
				if (delay > worst) worst = delay;
				break;
			}
		}
		assert(r.state() == State::Online);
	}
	assert(worst <= 73000);
	printf("Simulated worst router-return delay: %u ms\n", worst);
}

static void check_selection() {
	using Selection = Recovery::Selection;
	Recovery r;
	r.start(0, false);
	auto scan_step = [&](uint32_t now, bool online = false, bool failed = false) {
		return r.step(now, online, online, failed, false, Selection::Scan);
	};
	assert(scan_step(100) == Action::Scan);
	assert(r.attempts() == 0 && scan_step(5000) == Action::None);
	r.scan_finished(6000, true);
	assert(scan_step(6000) == Action::ConnectSelected);
	assert(scan_step(15999, false, true) == Action::None);
	assert(scan_step(16000, false, true) == Action::Cancel);
	assert(scan_step(21000) == Action::ConnectPlain); // Failover before another scan.
	assert(scan_step(31000, false, true) == Action::Cancel);
	assert(scan_step(36000) == Action::Scan);
	r.scan_finished(37000, false); // Hidden, empty or failed scan.
	assert(scan_step(37000) == Action::ConnectPlain);
	assert(scan_step(38000, true) == Action::None);
	assert(scan_step(100000, true) == Action::None); // Never roam a working connection.
	assert(r.attempts() == 3);

	r.start(0, false);
	auto native = [&](uint32_t now, bool online = false, bool failed = false) {
		return r.step(now, online, online, failed, false, Selection::Native);
	};
	assert(native(100) == Action::ConnectRanked);
	assert(native(10100, false, true) == Action::Cancel);
	assert(native(15100) == Action::ConnectPlain);
	assert(native(16100, true) == Action::None);
	assert(native(46100, true) == Action::None);
	assert(native(46101) == Action::Cancel);
	assert(native(51101) == Action::ConnectRanked);

	wifi_recovery::CandidateSelector selector;
	const uint8_t a[6] = {2,1,2,3,4,5}, b[6] = {4,1,2,3,4,5}, invalid[6] = {};
	const uint32_t now = UINT32_MAX - 500;
	selector.begin();
	selector.offer(now, invalid, 1, -10);
	selector.offer(now, a, 6, -72);
	selector.offer(now, b, 11, -45);
	assert(selector.best().matches(b) && selector.best().channel == 11);
	selector.failed(now, selector.best());
	selector.begin();
	selector.offer(now + 1000, b, 11, -45);
	selector.offer(now + 1000, a, 6, -72);
	assert(selector.best().matches(a));
	selector.begin();
	selector.offer(now + 1800000, b, 11, -45);
	assert(selector.best().matches(b)); // Failure cooldown expires over rollover.
	uint8_t ssid[32] = {'s','a','v','e','d'};
	assert(wifi_recovery::matching_ssid("saved", ssid, sizeof(ssid)));
	assert(!wifi_recovery::matching_ssid("save", ssid, sizeof(ssid)));
	assert(!wifi_recovery::matching_ssid("other", ssid, sizeof(ssid)));
}

int main() {
	check_hint_and_deadlines();
	check_backoff_and_flapping();
	check_cancel_hold_and_rollover();
	check_long_outages();
	check_selection();
	puts("WiFi recovery deadlines, backoff, fallback, hold, stale links and rollover PASS");
}
