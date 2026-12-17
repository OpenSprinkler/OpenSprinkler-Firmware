#include "platform/ntp_sync.h"
#include <cassert>

int main() {
	NtpSync s;
	const uint32_t boot = UINT32_MAX - 12000;
	assert(s.poll(boot, true, true, false, false, false) == NtpSync::None);
	assert(s.poll(boot, true, false, true, false, false) == NtpSync::Start);
	// A retained system clock is not a sync event.
	assert(s.poll(boot+44999, true, false, true, false, false) == NtpSync::None);
	assert(s.poll(boot+45000, true, false, true, false, false) == NtpSync::Start);
	assert(s.poll(boot+91000, true, false, true, true, true) == NtpSync::None);
	assert(s.poll(boot+92000, true, false, false, false, true) == NtpSync::Apply);
	assert(s.poll(boot+150000, true, false, true, false, false) == NtpSync::None);
	assert(s.poll(boot+160000, true, false, true, false, true) == NtpSync::Apply);
	assert(s.poll(boot+170000, true, true, false, false, false) == NtpSync::None);
	assert(s.poll(boot+171000, false, false, false, false, true) == NtpSync::Stop);
	assert(s.poll(boot+172000, false, false, true, false, true) == NtpSync::None);
	assert(s.poll(boot+173000, true, true, true, false, true) == NtpSync::Start);
}
