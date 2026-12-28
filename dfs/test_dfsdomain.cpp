// test_dfsdomain.cpp -- make test
#include <fx.h>
#include "dfsdomain.h"
static int failed = 0;
#define CHECK(x) do { if (!(x)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #x); failed++; } } while (0)
int main() {
	dfsd::State s = dfsd::parse("D\tfirma.example\tsrv1.firma.example\nC\tsrv1.firma.example\nC\tsrv2.firma.example\nN\tdaten\tFirma\nNT\tsrv1.firma.example\n"
		"K\tabt/a\tX\nKT\t\\\\srv1\\a\t1\nKT\t\\\\srv2\\a\t0\n# c\nG\tDaten\tid-1\t*.tmp\t0\nM\tDaten\tsrv1\tDEV1\tsrv1:22000\t/srv/a\t\nM\tDaten\tsrv2\tDEV2\tsrv2:22000\t/srv/b\troot@srv2\n"
		"S\tDaten\tidle\t100\t0\t0\t2\t\nP\tDaten\tsrv2\ton\t100\t0\n");
	CHECK(s.host == "srv1.firma.example" && s.controllers.size() == 2 && s.noDomain.empty());
	CHECK(s.spaces.size() == 1 && s.spaces[0].links[0].targets.size() == 2 && s.spaces[0].links[0].targets[0].unc == "srv1\\a" && !s.spaces[0].links[0].targets[1].online);
	CHECK(s.groups.size() == 1 && s.groups[0].conflicts == 2 && s.groups[0].status() == "Aktuell" && s.groups[0].members[1].percent == 100 && s.groups[0].members[1].ssh == "root@srv2");
	CHECK(dfsd::parse(s.groups[0].text()).groups[0].text() == s.groups[0].text());
	CHECK(dfsd::parse("X\tkein DC\n").noDomain == "kein DC");
	printf(failed ? "%d Fehler\n" : "dfsdomain: alles in Ordnung\n", failed);
	return failed != 0;
}
