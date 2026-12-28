// g++ -std=c++17 -o /tmp/t test_wmifilter.cpp && /tmp/t
#include "wmifilter.h"
#include <cstdio>
using namespace wmifilter;
static int bad = 0, n = 0;
static void ok(bool b, const char* t) { n++; if (!b) { bad++; printf("FEHLER: %s\n", t); } }
int main() {
	const std::string q = "SELECT * FROM Win32_OperatingSystem WHERE ProductType = \"1\"";
	const std::string s = encode({ { "root\\CIMv2", q } });
	ok(s == "1;3;10;" + std::to_string(q.size()) + ";WQL;root\\CIMv2;" + q + ";", "Aufbau wie von GPMC");
	std::vector<Query> v;
	ok(decode(s, v) && v.size() == 1 && v[0].text == q, "zurücklesen");
	ok(decode(encode({ { "root\\CIMv2", "SELECT * FROM X WHERE a = \";ü;\"" }, { "root\\x", "b" } }), v) && v.size() == 2 && v[0].text.find("ü;") != std::string::npos && v[1].text == "b", "Semikolon und Umlaut");
	ok(!decode("1;3;10;99;WQL;root\\CIMv2;kurz;", v) && v.empty(), "falsche Länge");
	ok(!decode("", v) && !decode("x;", v), "Unsinn");
	ok(linkedId(link("a.b", "{1}")) == "{1}" && linkedId(" ").empty() && linkedId("").empty(), "Verweis am GPO");
	ok(problem({ "root\\CIMv2", q }).empty() && !problem({ "", q }).empty() && !problem({ "r", "delete x" }).empty() && !problem({ "r", "select * from x where a=\"1" }).empty(), "Prüfung");
	printf("%d von %d bestanden\n", n - bad, n);
	return bad;
}
