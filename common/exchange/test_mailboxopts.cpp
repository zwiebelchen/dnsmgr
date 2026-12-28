// g++ -std=c++17 -o /tmp/t test_mailboxopts.cpp && /tmp/t
#include "mailboxopts.h"
#include <cassert>
#include <cstdio>
using namespace mbxopt;
int main() {
	Options o;
	o.ownLimits = true; o.limits = { 10, 20, 0 }; o.forward = "x@example.com"; o.keepCopy = true; o.delegates = { "a", "b" };
	auto v = render(o, { "fremd", "ice2k-exch:forward=alt@example.com" });
	assert(v.size() == 6 && v[0] == "fremd");
	Options r = parse(v);
	assert(r.ownLimits && r.limits.send == 20 && !r.limits.receive && r.forward == "x@example.com" && r.keepCopy && r.delegates.size() == 2);
	assert(render(Options(), v).size() == 1);
	assert(parse({ "ice2k-exch:limits=1,2", "ice2k-exch:forward=kein mail", "ice2k-exch:x" }).forward.empty());
	assert(problem({ 1, 2, 3 }).empty() && problem({ 0, 0, 5 }).empty() && !problem({ 5, 2, 0 }).empty() && !problem({ 9, 0, 5 }).empty());
	puts("mailboxopts: ok");
}
