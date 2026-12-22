#include <cassert>
#include <string>
#include "services/wifi_setup_json.h"

int main() {
	std::string out;
	append_wifi_json_string(out, "Bob\"s WiFi\\network\n\t\r\x01");
	assert(out == "\"Bob\\\"s WiFi\\\\network\\u000a\\u0009\\u000d\\u0001\"");
	assert(out.size() == wifi_json_string_size("Bob\"s WiFi\\network\n\t\r\x01"));
	out.clear();
	append_wifi_json_string(out, "");
	assert(out == "\"\"");
	out.clear();
	append_wifi_json_string(out, "Caf\xc3\xa9");
	assert(out == "\"Caf\xc3\xa9\"");
}
