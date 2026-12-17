#include "platform/ntp_sync.h"
#include <cassert>

int main() {
	NtpSync s;
	const uint32_t boot = UINT32_MAX - 12000;
	assert(s.poll(boot, true, true, false, false, false) == NtpSync::None);
	assert(s.poll(boot, true, false, true, false, false) == NtpSync::Start);
	// A retained system clock is not a sync event.
	assert(s.poll(boot+59999, true, false, true, false, false) == NtpSync::None);
	assert(s.poll(boot+60000, true, false, true, false, false) == NtpSync::Start);
	assert(s.poll(boot+91000, true, false, true, true, true) == NtpSync::None);
	assert(s.poll(boot+92000, true, false, false, false, true) == NtpSync::Apply);
	assert(s.poll(boot+150000, true, false, true, false, false) == NtpSync::None);
	assert(s.poll(boot+160000, true, false, true, false, true) == NtpSync::Apply);
	assert(s.poll(boot+170000, true, true, false, false, false) == NtpSync::None);
	assert(s.poll(boot+171000, false, false, false, false, true) == NtpSync::Stop);
	assert(s.poll(boot+172000, false, false, true, false, true) == NtpSync::None);
	assert(s.poll(boot+173000, true, true, true, false, true) == NtpSync::Start);
	uint32_t ms = boot+173000;
	const uint32_t intervals[] = {60000, 120000, 240000, 300000, 300000};
	for (uint32_t interval : intervals) {
		ms += interval;
		assert(s.poll(ms-1, true, false, true, false, false) == NtpSync::None);
		assert(s.poll(ms, true, false, true, false, false) == NtpSync::Start);
	}
	assert(s.poll(ms+1, true, false, true, false, true) == NtpSync::Apply);
	assert(s.poll(ms+400000, true, false, true, false, false) == NtpSync::None);
}
