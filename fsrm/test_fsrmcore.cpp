// test_fsrmcore.cpp -- make test
#include "fsrmcore.h"
#include <cstdio>
static int failed = 0;
#define CHECK(x) do { if (!(x)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #x); failed++; } } while (0)
int main() {
	using namespace fsrm;
	State s = parseState("N\nH\tDaten\t/srv/daten\n");
	CHECK(!s.configured && s.shares.size() == 1 && s.conf.groups.size() == 11 && s.conf.check().empty());
	Config c = s.conf;
	c.options["mail"] = "admin@firma.example";
	c.quotas.push_back({ "/srv/daten", c.quotaTemplates[0].limit, "100-MB-Grenze" });
	c.autos.push_back({ "/srv/heim", "Basisordner mit 5 GB" });
	c.screens.push_back({ "/srv/daten", c.screenTemplates[4].rule, "" });
	Report r; r.name = "Woche"; r.paths = { "/srv/a b", "/srv/c" }; r.kinds = { "big", "dup" }; r.days = 0x11; r.minute = 5; r.mail = true;
	c.reports.push_back(r);
	CHECK(c.check().empty());
	State t = parseState(c.format() + "U\t/srv/daten\t104857600\t52428800\thard\t60000000\t1798451220\t\t\nL\tWoche\t1798451220\t/x/y.html\n");
	CHECK(t.configured && t.conf.format() == c.format());
	CHECK(t.conf.quotas[0].limit == c.quotaTemplates[0].limit && t.conf.screens[0].rule == c.screenTemplates[4].rule);
	CHECK(t.conf.reports[0].paths.size() == 2 && t.conf.reports[0].schedule() == "Mo, Fr 03:05");
	CHECK(t.usage.size() == 1 && t.usage[0].hard && t.usage[0].used == 52428800 && t.reports[0].file == "/x/y.html");
	CHECK(c.patterns({ "Systemdateien", "Systemdateien" }).size() == 5);
	Config x = c; x.quotas.push_back(x.quotas[0]); CHECK(!x.check().empty());
	x = c; x.groups.erase(x.groups.begin()); CHECK(!x.check().empty());       // von einer Vorlage benutzt
	x = c; x.groups[0].patterns = { "a/b" }; CHECK(!x.check().empty());
	x = c; x.autos[0].from = "weg"; CHECK(!x.check().empty());
	x = c; x.quotas[0].path = "/a\tb"; CHECK(!x.check().empty());
	CHECK(sizeText(100ull << 20) == "100 MB" && sizeText(1610612736) == "1,50 GB" && sizeText(1ull << 40) == "1 TB");
	CHECK(below("/srv/a", "/srv") && below("/srv", "/srv") && !below("/srva", "/srv") && below("/x", "/"));
	printf(failed ? "%d Fehler\n" : "fsrmcore: alles in Ordnung\n", failed);
	return failed != 0;
}
