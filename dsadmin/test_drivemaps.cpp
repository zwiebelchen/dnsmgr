#include "drivemaps.h"
#include <cstdio>
static int fails = 0;
#define CHECK(x) do { if (!(x)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #x); fails++; } } while (0)
using namespace drivemaps;
int main() {
	Map m; m.path = "\\\\srv2\\A&B \"x\""; m.label = "Vertrieb > alle"; m.uid = "{1}"; m.group = "FIRMA\\Vertrieb"; m.groupSid = "S-1-5-21-1-2-3-1104";
	Map d; d.action = 'D'; d.letter = 'W'; d.uid = "{2}";
	const std::string x = serialize({ m, d }, "2027-01-01 12:00:00");
	std::vector<Map> r;
	CHECK(parse(x, r) && r.size() == 2);
	CHECK(r[0].path == m.path && r[0].label == m.label && r[0].group == m.group && r[0].groupSid == m.groupSid && r[0].letter == 'V' && r[0].action == 'U' && !r[0].foreign);
	CHECK(r[1].action == 'D' && r[1].group.empty() && !r[1].foreign);
	CHECK(serialize(r, "später") == x);                       // Unverändertes bleibt
	// von der GPMC, mit fremdem Filter
	const std::string g = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<Drives clsid=\"{8FDDCC1A-0C3C-43cd-A6B4-71A6DF20DA8C}\"><Drive clsid=\"{935D1B74-9CB8-4e3c-9914-7DD559B7A417}\" name=\"S:\" status=\"S:\" image=\"2\" changed=\"2020-01-01 00:00:00\" uid=\"{3}\"><Properties action=\"U\" thisDrive=\"SHOW\" allDrives=\"NOCHANGE\" userName=\"\" path=\"\\\\a\\b\" label=\"\" persistent=\"1\" useLetter=\"1\" letter=\"S\"/><Filters><FilterOs bool=\"AND\" not=\"0\" class=\"NT\"/></Filters></Drive></Drives>\r\n";
	CHECK(parse(g, r) && r.size() == 1 && r[0].foreign && r[0].persistent && r[0].path == "\\\\a\\b");
	CHECK(serialize(r, "") == g);
	CHECK(parse("", r) && r.empty() && !parse("<Foo/>", r) && !parse("<Drives><Drive x", r));
	CHECK(check(m).empty() && check(d).empty());
	m.path = "\\\\srv2"; CHECK(!check(m).empty());
	m.path = "C:\\x"; CHECK(!check(m).empty());
	m.path = "\\\\srv2\\"; CHECK(!check(m).empty());
	m.path = "\\\\srv2\\Benutzer$\\%UserName%"; CHECK(!check(m).empty());
	m.path = "\\\\srv2\\Benutzer$\\%LogonUser%"; CHECK(check(m).empty());
	printf("drivemaps: %s\n", fails ? "FEHLER" : "alles in Ordnung");
	return fails != 0;
}
