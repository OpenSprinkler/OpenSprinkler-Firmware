#include "services/ownership.h"

#include "OpenSprinkler.h"
#include <cstring>

#if defined(ARDUINO)
#include <MD5Builder.h>
#if defined(ESP8266)
#include <ESP8266WiFi.h>
#else
#include <WiFi.h>
#include <esp_random.h>
#endif
#else
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace ownership {
namespace {
constexpr char prefix[] = "!pending:";
constexpr char hex[] = "0123456789abcdef";
constexpr char alphabet[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
static_assert(sizeof(alphabet) == 33, "setup code alphabet must have 32 symbols");
bool required = false;
char code_value[9] = {};
char ap_value[9] = {};
uint32_t last_attempt = 0;
bool attempted = false;
#if defined(ARDUINO)
uint32_t last_serial_report = 0;
bool serial_reported = false;
#endif

bool random_bytes(uint8_t *data, size_t length) {
#if defined(ARDUINO)
	// Called at boot, before the controller starts its network services. The
	// hardware RNG needs the radio enabled, including on wired installations.
	const auto previous = WiFi.getMode();
	if (previous == WIFI_OFF && !WiFi.mode(WIFI_STA)) return false;
#if defined(ESP8266)
	ESP.random(data, length);
#else
	esp_fill_random(data, length);
#endif
	if (previous == WIFI_OFF) WiFi.mode(previous);
	return true;
#else
	return RAND_bytes(data, static_cast<int>(length)) == 1;
#endif
}

bool new_code(char (&value)[9]) {
	uint8_t bytes[8];
	if (!random_bytes(bytes, sizeof(bytes))) return false;
	for (size_t i = 0; i < sizeof(bytes); ++i) value[i] = alphabet[bytes[i] & 31];
	value[8] = 0;
	return true;
}

bool matches_code(const char *input, const char *expected) {
	if (!input || !expected[0] || strlen(input) != 8) return false;
	unsigned difference = 0;
	for (size_t i = 0; i < 8; ++i) difference |= input[i] ^ expected[i];
	return difference == 0;
}

bool save_password(const char *value) {
#if defined(ARDUINO)
	if (!OpenSprinkler::sopt_save(SOPT_PASSWORD, value)) return false;
#else
	auto file = file_open(SOPTS_FILENAME, FileOpenMode::ReadWrite);
	if (!file) return false;
	const size_t length = strlen(value)+1;
	bool ok = fchmod(fileno(file), 0600) == 0 && file_seek(file, 0) &&
		file_write(file, value, length) == static_cast<int>(length) &&
		fflush(file) == 0 && fsync(fileno(file)) == 0;
	if (fclose(file) != 0 || !ok) return false;
#endif
	return file_cmp_block(SOPTS_FILENAME, value, SOPT_PASSWORD*MAX_SOPTS_SIZE) == 0;
}

bool clear_bypass() {
	uint8_t stored;
	if (!file_read_block(IOPTS_FILENAME, &stored, IOPT_IGNORE_PASSWORD, 1)) return false;
	if (stored && !file_write_byte(IOPTS_FILENAME, IOPT_IGNORE_PASSWORD, 0)) return false;
	if (!file_read_block(IOPTS_FILENAME, &stored, IOPT_IGNORE_PASSWORD, 1) || stored) return false;
#if !defined(ARDUINO)
	auto file = file_open(IOPTS_FILENAME, FileOpenMode::ReadWrite);
	if (!file) return false;
	bool ok = fsync(fileno(file)) == 0;
	if (fclose(file) != 0 || !ok) return false;
#endif
	OpenSprinkler::iopts[IOPT_IGNORE_PASSWORD] = 0;
	return true;
}

bool password_digest(const char *value, char (&digest)[33]) {
	uint8_t bytes[16];
#if defined(ARDUINO)
	MD5Builder md5;
	md5.begin();
	md5.add(reinterpret_cast<const uint8_t *>(value), strlen(value));
	md5.calculate();
	md5.getBytes(bytes);
#else
	unsigned int len = 0;
	if (EVP_Digest(value, strlen(value), bytes, &len, EVP_md5(), nullptr) != 1 || len != sizeof(bytes))
		return false;
#endif
	for (size_t i = 0; i < sizeof(bytes); ++i) {
		digest[2*i] = hex[bytes[i] >> 4];
		digest[2*i+1] = hex[bytes[i] & 15];
	}
	digest[32] = 0;
	return true;
}
} // namespace

bool reserved_password(const char *value) {
	return value && strncmp(value, prefix, sizeof(prefix)-1) == 0;
}

static bool factory_password(char (&value)[42]) {
	uint8_t bytes[16];
	if (!random_bytes(bytes, sizeof(bytes))) {
		value[0] = 0;
		return false;
	}
	memcpy(value, prefix, sizeof(prefix)-1);
	for (size_t i = 0; i < sizeof(bytes); ++i) {
		value[9+2*i] = hex[bytes[i] >> 4];
		value[10+2*i] = hex[bytes[i] & 15];
	}
	value[41] = 0;
	return true;
}

void initialize() {
#if !defined(ARDUINO)
	// Password hashes are bearer credentials in the existing API.
	if (chmod(get_filename_fullpath(SOPTS_FILENAME), 0600) != 0)
		fprintf(stderr, "Could not restrict controller settings permissions\n");
#endif
	char value[sizeof(prefix)] = {};
	OpenSprinkler::sopt_load(SOPT_PASSWORD, value, sizeof(value)-1);
	required = !file_exists(DONE_FILENAME) || !value[0] || reserved_password(value);
	code_value[0] = 0;
	ap_value[0] = 0;
	attempted = false;
#if defined(ARDUINO)
	serial_reported = false;
#endif
	if (!required) return;
	if (!new_code(code_value)) return;
#if defined(ARDUINO)
	poll_serial();
#else
	printf("OpenSprinkler setup code: %s\n", code_value);
#endif
}

bool pending() { return required; }
const char *setup_code() { return code_value; }

bool reset_password() {
	char marker[42];
	return factory_password(marker) && clear_bypass() && save_password(marker);
}

bool begin_ap_session() {
	if (ap_value[0]) return true;
	if (required) {
		if (!code_value[0]) return false;
		memcpy(ap_value, code_value, sizeof(ap_value));
		return true;
	}
	if (!new_code(ap_value)) return false;
#if defined(ARDUINO)
	serial_reported = false;
	poll_serial();
#endif
	return true;
}

const char *ap_code() { return ap_value; }
bool ap_authorized(const char *code) { return !ap_value[0] || matches_code(code, ap_value); }

#if defined(ARDUINO)
void poll_serial() {
	const char *code = required ? code_value : ap_value;
	if (!code[0]) return;
	const uint32_t now = millis();
	if (serial_reported && uint32_t(now - last_serial_report) < 10000) return;
	if (!serial_reported) {
#if defined(ESP32)
		Serial.begin(115200);
#endif
		serial_reported = true;
	}
	last_serial_report = now;
#if defined(ESP8266) && !defined(ENABLE_DEBUG)
	// GPIO3 is shared with sensor 1 on v3.2 and later. Never enable RX here.
	Serial.begin(115200, SERIAL_8N1, SERIAL_TX_ONLY);
#elif defined(ESP32)
	if (!Serial || Serial.availableForWrite() < 48) return;
#endif
	Serial.print(required ? F("OpenSprinkler setup code: ") : F("OpenSprinkler WiFi setup code: "));
	Serial.println(code);
#if defined(ESP8266) && !defined(ENABLE_DEBUG)
	Serial.flush();
	Serial.end();
	if (OpenSprinkler::hw_rev >= 2) pinMode(PIN_SENSOR1, INPUT_PULLUP);
#endif
}
#endif

bool valid_new_password(const char *value) {
	if (!value) return false;
	const size_t len = strlen(value);
	if (len < 10 || len > 64 || value[0] == ' ' || value[len-1] == ' ') return false;
	for (size_t i = 0; i < len; ++i)
		if (static_cast<unsigned char>(value[i]) < 32 || static_cast<unsigned char>(value[i]) > 126) return false;
	return true;
}

ClaimResult claim(const char *code, const char *password, const char *confirmation) {
	if (!required || !code_value[0]) return ClaimResult::Denied;
	const uint32_t now = millis();
	if (attempted && uint32_t(now - last_attempt) < 1000) return ClaimResult::Denied;
	attempted = true;
	last_attempt = now;
	if (!matches_code(code, code_value)) return ClaimResult::Denied;
	if (!valid_new_password(password)) return ClaimResult::Invalid;
	if (!confirmation || strcmp(password, confirmation)) return ClaimResult::Mismatch;
	if (!file_exists(DONE_FILENAME)) return ClaimResult::StorageError;
	char digest[33];
	if (!password_digest(password, digest)) return ClaimResult::StorageError;
	// Clear any historical bypass before installing a usable credential.
	if (!clear_bypass() || !save_password(digest))
		return ClaimResult::StorageError;
	required = false;
	memset(code_value, 0, sizeof(code_value));
	return ClaimResult::Success;
}

} // namespace ownership
