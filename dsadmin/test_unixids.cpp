#include "unixids.h"
#include <cassert>
#include <iostream>

int main() {
	for (auto v : { "", "1000", "10000", "2147483647", "1" }) assert(unixids::id(v));
	for (auto v : { "0", "65534", "-1", "+1", " 1000", "1000 ", "01000", "2147483648",
	                "99999999999", "1)(uid=*", "1\n" }) assert(!unixids::id(v));
	for (auto v : { "", "/home/domain/user", "/bin/bash", "/usr/sbin/nologin" })
		assert(unixids::text(v, true));
	assert(!unixids::text("home/user", true));
	assert(!unixids::text("/home/a\n", true));
	assert(!unixids::text("a\t", false));
	assert(unixids::text("Lars Example", false));
	std::cout << "RFC 2307 validation OK\n";
}
