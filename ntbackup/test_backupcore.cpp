// Unit-Test für backupcore (make test)
#include "backupcore.h"
#include <cstdlib>
#include <iostream>
#undef NDEBUG
#include <cassert>
using namespace backup;

int main() {
	setenv("TZ", "Europe/Berlin", 1);
	Selection s;
	assert(s.empty() && s.state("/") == Selection::OFF);
	s.set("/srv/daten", true);
	assert(s.state("/srv/daten/a/b") == Selection::ON && s.state("/srv") == Selection::PARTIAL && s.state("/") == Selection::PARTIAL && s.state("/srv/daten2") == Selection::OFF);
	s.set("/srv/daten/a", false);
	assert(s.state("/srv/daten") == Selection::PARTIAL && s.state("/srv/daten/a/x") == Selection::OFF && s.state("/srv/daten/b") == Selection::ON);
	s.set("/srv/daten/a/x", true);
	assert((s.items() == std::vector<std::string>{ "/srv/daten", "/srv/daten/a/x", "-/srv/daten/a" }));
	s.set("/srv/daten/a", true);
	assert(s.items().size() == 1 && !s.hasExceptions());
	s.toggle("/srv/daten"); assert(s.empty());
	s.set("/", true); s.set("@system", true); s.set("/tmp", false);
	assert(s.state("@system") == Selection::ON && s.state("/etc") == Selection::ON && s.state("@mail") == Selection::OFF);
	Selection t; t.load(s.items()); assert(t.items() == s.items());
	s.toggle("/"); assert(s.state("/") == Selection::ON && s.state("/tmp") == Selection::ON);      // teilweise -> ganz
	assert(joinPath("/", "etc") == "/etc" && joinPath("/a", "b") == "/a/b");

	State st = parseState("# x\nO\tmail\ta@b\nM\t0123abcd\tfolder\t/media/x\t\tPlatte\t0\nJ\ta1\tTäglich\t0123abcd\t/srv|@system|-/srv/x\t31\t21\t5\t7\t4\t0\t1\t0\t\n"
	                      "H\ta1\t100\t200\tok\t5\t2048\t10\t/r\t\t100\nP\trestic\t1\nP\thost\tsrv1\nL\t/r\n");
	assert(st.media.size() == 1 && st.jobs.size() == 1 && st.restic && !st.rear && st.host == "srv1" && st.reports.size() == 1);
	const Job& j = st.jobs[0];
	assert(j.line() == "J\ta1\tTäglich\t0123abcd\t/srv|@system|-/srv/x\t31\t21\t5\t7\t4\t0\t1\t0\t\n");
	assert(j.schedule() == "Mo-Fr 21:05" && j.keepText() == "7 Tage, 4 Wochen" && st.last["a1"].text() == "Erfolgreich" && !st.medium("x"));
	assert(itemsText(j.items) == "/srv, Systemstatus (ohne /srv/x)");
	assert(st.format().find("M\t") == std::string::npos);
	assert(j.next(1798459200) == 1798488300);              // Mo 28.12.2026 13:00 -> 21:05
	assert(j.next(1798876800) == 1799093100);              // Sa 02.01.2027 -> Mo 04.01. 21:05
	assert(sizeText(1536) == "1,5 KB" && sizeText(12) == "12 Byte");
	auto e = parseEntries("D\tÖrdner x\t0\t5\nF\ta\t12\t6\n");
	assert(e.size() == 2 && e[0].dir && e[1].size == 12);
	auto sn = parseSnapshots("S\tabcdef12\t5\tsrv1\tName\t1\t-1\t/a|/b\n");
	assert(sn.size() == 1 && sn[0].asr && sn[0].size == -1 && sn[0].paths.size() == 2);
	assert(parseStatus("percent\t42\nresult\twarn\n").percent == 42);
	assert(!badName("a|b").empty() && badName("a b").empty());
	std::cout << "backupcore: OK\n";
}
