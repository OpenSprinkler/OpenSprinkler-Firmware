#pragma once

namespace ownership {

// Factory enrollment stays opt-in until every local setup path is validated.
void initialize();
bool pending();
bool reserved_password(const char *value);
const char *setup_code();
bool reset_password();
bool begin_ap_session();
const char *ap_code();
bool ap_authorized(const char *code);
#if defined(ARDUINO)
void poll_serial();
#endif
bool valid_new_password(const char *value);

enum class ClaimResult { Success, Denied, Invalid, Mismatch, StorageError };
ClaimResult claim(const char *code, const char *password, const char *confirmation);

} // namespace ownership
