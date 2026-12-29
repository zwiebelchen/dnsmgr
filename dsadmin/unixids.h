// Validation of RFC 2307 identities (no FOX or LDAP dependency).
#pragma once
#include <string>
#include <cstdint>

namespace unixids {
// AD Integer is signed 32-bit. Never allocate root or the conventional nobody ID.
inline bool id(const std::string& value) {
	if (value.empty()) return true;  // remove the attribute
	if (value.size() > 10 || (value.size() > 1 && value[0] == '0')) return false;
	uint64_t n = 0;
	for (unsigned char c : value) {
		if (c < '0' || c > '9') return false;
		n = n * 10 + c - '0';
	}
	return n > 0 && n <= 2147483647 && n != 65534;
}
inline bool text(const std::string& value, bool path) {
	if (path && !value.empty() && value[0] != '/') return false;
	for (unsigned char c : value) if (c < 32 || c == 127) return false;
	return true;
}
}
