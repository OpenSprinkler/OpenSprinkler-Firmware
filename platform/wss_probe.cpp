#ifdef OTF_ESP32_WSS
#include <NetworkClientSecure.h>
#include <atomic>
#include "OpenSprinkler.h"
#include "platform/TimeLib.h"
#include "platform/clock.h"
#include "platform/wss_probe.h"
#include <ctime>
#include <mbedtls/ssl.h>
#include "platform/wss_roots.h"

const char *cloudTrustAnchors() { return wss_roots; }

// The pinned C6 SDK lacks MBEDTLS_HAVE_TIME_DATE. Add date failures to
// the library's chain and hostname results; never clear existing flags.
static int check_dates(void *arg, mbedtls_x509_crt *crt, int, uint32_t *flags) {
	const time_t utc = *static_cast<const time_t *>(arg);
	struct tm date;
	if (utc < MIN_VALID_UTC || !gmtime_r(&utc, &date)) return MBEDTLS_ERR_X509_FATAL_ERROR;
	mbedtls_x509_time current = {date.tm_year + 1900, date.tm_mon + 1, date.tm_mday,
		date.tm_hour, date.tm_min, date.tm_sec};
	if (mbedtls_x509_time_cmp(&current, &crt->valid_from) < 0) *flags |= MBEDTLS_X509_BADCERT_FUTURE;
	if (mbedtls_x509_time_cmp(&current, &crt->valid_to) > 0) *flags |= MBEDTLS_X509_BADCERT_EXPIRED;
	return 0;
}

uint32_t wss_dns_ms, wss_tcp_setup_ms, wss_tls_ms, wss_stack_min;
namespace {
enum State { Idle, Running, Ready, Abandoned };
// One slot for the controller. Only the main loop submits or consumes.
// The worker owns the fields until publishing Ready or retiring Abandoned.
struct Setup {
	std::atomic<State> state{Idle};
	uint32_t id, dns, tcp, tls, stack;
	char host[128];
	uint16_t port;
	time_t utc;
	NetworkClientSecure *socket;
} job;
uint32_t update_pause_started;
bool update_pause;
uint32_t setup_started;

class CloudTlsClient final : public NetworkClientSecure {
	time_t utc;
public:
	explicit CloudTlsClient(time_t snapshot) : utc(snapshot) {}
	bool open(const char *host, uint16_t port) {
		IPAddress ip;
		uint32_t start = millis();
		bool resolved = Network.hostByName(host, ip);
		job.dns = millis() - start;
		if (!resolved) return false;
		setConnectionTimeout(5000);
		setHandshakeTimeout(10);
		setPlainStart();
		start = millis();
		bool ready = connect(ip, port, host, wss_roots, nullptr, nullptr);
		job.tcp = millis() - start;
		if (!ready || !stillInPlainStart()) return false;
		mbedtls_ssl_set_verify(&sslclient->ssl_ctx, check_dates, &utc);
		start = millis();
		bool ok = startTLS();
		job.tls = millis() - start;
		return ok;
	}
};

void connect_worker(void *) {
	auto *client = new (std::nothrow) CloudTlsClient(job.utc);
	if (client && !client->open(job.host, job.port)) {
		delete client;
		client = nullptr;
	}
	job.socket = client;
	job.stack = uxTaskGetStackHighWaterMark(nullptr);
	State expected = Running;
	if (!job.state.compare_exchange_strong(expected, Ready)) {
		delete client;
		job.socket = nullptr;
		job.state.store(Idle);
	}
	vTaskDelete(nullptr);
}
}

bool cloudSetupReady() {
	return job.state.load() == Idle && now() >= MIN_VALID_UTC;
}

uint32_t startCloudSocket(const char *host, uint16_t port) {
	const time_t utc = now();
	if (utc < MIN_VALID_UTC || job.state.load() != Idle || strlen(host) >= sizeof(job.host)) return 0;
	if (!++job.id) ++job.id;
	strcpy(job.host, host);
	job.utc = utc;
	job.port = port;
	job.dns = job.tcp = job.tls = 0;
	setup_started = millis();
	job.state.store(Running);
	if (xTaskCreate(connect_worker, "wss", 12288, nullptr, 1, nullptr) == pdPASS) return job.id;
	job.state.store(Idle);
	return 0;
}

bool takeCloudSocket(uint32_t id, NetworkClientSecure *&socket) {
	if (job.id != id || job.state.load() != Ready) return false;
	wss_dns_ms = job.dns;
	wss_tcp_setup_ms = job.tcp;
	wss_tls_ms = job.tls;
	if (!wss_stack_min || job.stack < wss_stack_min) wss_stack_min = job.stack;
	socket = job.socket;
	job.socket = nullptr;
	job.state.store(Idle);
	return true;
}

void abandonCloudSocket(uint32_t id) {
	if (job.id != id) return;
	State expected = Running;
	if (!job.state.compare_exchange_strong(expected, Abandoned) && expected == Ready) {
		delete job.socket;
		job.socket = nullptr;
		job.state.store(Idle);
	}
}

bool pause_cloud_for_update() {
	if (otf && !otf->pauseCloud()) return false;
	update_pause_started = millis();
	update_pause = true;
	return job.state.load() == Idle;
}

bool cloud_update_hold() {
	if (update_pause && uint32_t(millis() - update_pause_started) >= 15000)
		update_pause = false;
	return update_pause;
}

WssSetupStatus wss_setup_status() {
	const State state = job.state.load();
	const char *name = "idle";
	switch (state) {
	case Running: name = "connecting"; break;
	case Ready: name = "ready"; break;
	case Abandoned: name = "abandoned"; break;
	case Idle: break;
	}
	return {name, state == Idle ? 0U : uint32_t(millis() - setup_started)};
}
#endif
