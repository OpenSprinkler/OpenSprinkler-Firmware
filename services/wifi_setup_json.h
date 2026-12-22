#pragma once
#include <stddef.h>

inline size_t wifi_json_string_size(const char *value) {
	size_t size = 2;
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p)
		size += *p < 32 ? 6 : (*p == '"' || *p == '\\' ? 2 : 1);
	return size;
}

// Works with Arduino String as well as std::string in native tests.
template<class Text>
void append_wifi_json_string(Text &out, const char *value) {
	static const char hex[] = "0123456789abcdef";
	out += '"';
	for (const unsigned char *p = reinterpret_cast<const unsigned char *>(value); *p; ++p) {
		if (*p == '"' || *p == '\\') {
			out += '\\';
			out += char(*p);
		} else if (*p < 32) {
			out += "\\u00";
			out += hex[*p >> 4];
			out += hex[*p & 15];
		} else out += char(*p);
	}
	out += '"';
}
