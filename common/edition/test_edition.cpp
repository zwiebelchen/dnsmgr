// g++ -std=c++17 test_edition.cpp -o test_edition && ./test_edition
#include "edition.h"
#include <cstdio>
using namespace ice2kedition;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #c); fails++; } } while (0)

static void file(const char* text) { std::ofstream("/tmp/test_edition.conf") << text; }

int main() {
	const char* F = "/tmp/test_edition.conf";
	unsetenv("ICE2K_WINDOWS"); unsetenv("ICE2K_TOOLS"); unsetenv("ICE2K_EXCHANGE");
	int n; const VersionInfo* t = versionTable(n);
	for (int i = 0; i < n; i++) {
		Version v;
		CHECK((int)t[i].version == i);
		CHECK(parse(t[i].key, v) && v == t[i].version);
		CHECK(std::string(name(t[i].version)) == t[i].name);
	}
	Version v = Win2k;
	CHECK(parse("Server 2003 R2", v) && v == Srv03R2);
	CHECK(parse("2022", v) && v == Srv22);
	CHECK(parse("2025", v) && v == Srv25);
	CHECK(!parse("2028", v));
	CHECK(parse("win2k3", v) && v == Srv03);
	CHECK(parse("2k8r2", v) && v == Srv08R2);
	CHECK(parse("win2k", v) && v == Win2k);
	CHECK(!parse("", v)); CHECK(!parse("xp", v)); CHECK(!parse("2004", v));
	CHECK(Srv03 < Srv03R2 && Srv03R2 < Srv08 && Srv19 < Srv22);
	remove(F);
	CHECK(windows(F) == Win2k && tools(F) == Win2k);
	file("# Kommentar\n windows = \"srv03\"\r\n");
	CHECK(windows(F) == Srv03 && tools(F) == Srv03);
	file("windows=2k\ntools=srv03r2\n");
	CHECK(windows(F) == Win2k && tools(F) == Srv03R2);
	file("windows=srv03\ntools=unsinn\n");
	CHECK(tools(F) == Srv03);
	file("#windows=srv22\nwindows=srv03  # Aussehen\ntools=srv03r2\t# Umfang\nexchange=2003 # Mail\n");
	CHECK(windows(F) == Srv03 && tools(F) == Srv03R2 && exchange(F) == 2003);
	std::ifstream tpl("../../packaging/edition.template");
	CHECK(tpl.good());
	CHECK(windows("../../packaging/edition.template") == Win2k && readKey("windows", "../../packaging/edition.template").empty());
	setenv("ICE2K_TOOLS", "srv16", 1);
	CHECK(tools(F) == Srv16 && windows(F) == Srv03);
	remove(F);
	printf(fails ? "%d Fehler\n" : "edition: alles in Ordnung\n", fails);
	return fails != 0;
}
