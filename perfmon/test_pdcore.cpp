#include "pdcore.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <unistd.h>
using namespace pd;
static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)
static bool near(double a, double b) { return fabs(a - b) < 1e-6 * (1 + fabs(b)); }
static void put(const std::string& f, const std::string& t) { std::ofstream(f) << t; }

int main() {
	Path p;
	CHECK(Path::parse("\\\\SRV\\Prozessor(_Total)\\Prozessorzeit (%)", p) && p.computer == "SRV" && p.object == "Prozessor" && p.instance == "_Total" && p.counter == "Prozessorzeit (%)");
	CHECK(p.text() == "\\\\SRV\\Prozessor(_Total)\\Prozessorzeit (%)");
	CHECK(Path::parse("\\Speicher\\Seiten/s", p) && p.instance.empty() && p.key() == "\\Speicher\\Seiten/s");
	CHECK(Path::parse("\\Prozess(kworker/0:1(x))\\Arbeitsseiten", p) && p.instance == "kworker/0:1(x)");
	CHECK(!Path::parse("Quatsch", p) && !Path::parse("\\\\nur", p) && !Path::parse("\\a", p));

	// Zwei Aufnahmen aus nachgestellten /proc-Dateien
	char dir[] = "/tmp/pdXXXXXX";
	const std::string r = mkdtemp(dir);
	const bool made = system(("mkdir -p " + r + "/proc/net " + r + "/proc/42 " + r + "/proc/43 " + r + "/sys/block/sda").c_str()) == 0;
	CHECK(made);
	put(r + "/proc/stat", "cpu 100 0 50 800 50 0 0 0\ncpu0 100 0 50 800 50 0 0 0\nintr 5 1 2\nctxt 1000\n");
	put(r + "/proc/meminfo", "MemTotal: 1000 kB\nMemAvailable: 2048 kB\nCommitted_AS: 50 kB\nCommitLimit: 200 kB\nSwapTotal: 400 kB\nSwapFree: 300 kB\n");
	put(r + "/proc/vmstat", "pgpgin 0\npgpgout 0\n");
	put(r + "/proc/diskstats", " 8 0 sda 10 0 100 20 10 0 100 20 0 100 200\n 8 1 sda1 10 0 100 20 10 0 100 20 0 100 200\n 7 0 loop0 1 1 1 1 1 1 1 1 1 1 1\n");
	put(r + "/proc/loadavg", "1.50 0 0 4/222 99\n");
	put(r + "/proc/42/stat", "42 (sh (x)) S 1 1 1 0 -1 0 0 0 0 0 500 500 0 0 20 0 3 0 100 4096 7\n");
	put(r + "/proc/43/stat", "43 (sh (x)) S 1 1 1 0 -1 0 0 0 0 0 0 0 0 0 20 0 1 0 100 4096 1\n");
	std::set<std::string> all;
	for (auto& o : objects()) all.insert(o);
	Snapshot a = sample(all, r);
	put(r + "/proc/stat", "cpu 160 0 70 810 60 0 0 0\ncpu0 160 0 70 810 60 0 0 0\nintr 5 1 2\nctxt 3000\n");
	put(r + "/proc/diskstats", " 8 0 sda 20 0 100 60 20 0 100 60 0 100 200\n");
	Snapshot b = sample(all, r);
	for (auto& e : b) if (e.second.type == RATE || (e.first.compare(0, 9, "\\Prozess(") == 0 && e.second.type == PERCENT)) e.second.d = a[e.first].d + 2;   // zwei Sekunden später
	double v = -1;
	CHECK(compute(a, b, "\\Prozessor(_Total)\\Prozessorzeit (%)", v) && near(v, 80));
	CHECK(compute(a, b, "\\Prozessor(0)\\Benutzerzeit (%)", v) && near(v, 60));
	CHECK(compute(a, b, "\\System\\Kontextwechsel/s", v) && near(v, 1000));
	CHECK(compute(a, b, "\\System\\Prozessor-Warteschlangenlänge", v) && near(v, 3));
	CHECK(compute(a, b, "\\System\\Prozesse", v) && near(v, 2));
	CHECK(compute(a, b, "\\Speicher\\Verfügbare MB", v) && near(v, 2));
	CHECK(compute(a, b, "\\Auslagerungsdatei(_Total)\\Belegung (%)", v) && near(v, 25));
	CHECK(compute(a, b, "\\Physikalischer Datenträger(sda)\\Übertragungen/s", v) && near(v, 10));
	CHECK(compute(a, b, "\\Physikalischer Datenträger(_Total)\\Mittlere Sek./Übertragung", v) && near(v, 0.004));
	CHECK(!b.count("\\Physikalischer Datenträger(sda1)\\Zeit (%)") && !b.count("\\Physikalischer Datenträger(loop0)\\Zeit (%)"));
	CHECK(compute(a, b, "\\Prozess(sh (x))\\Threadanzahl", v) && near(v, 3));
	CHECK(compute(a, b, "\\Prozess(sh (x)#1)\\Prozesskennung", v) && near(v, 43));
	CHECK(compute(b, a, "\\System\\Kontextwechsel/s", v) == false);
	CHECK(!compute(a, b, "\\Gibt\\Nicht", v));
	// Jeder Indikator des Katalogs muss auch gemessen werden.
	Snapshot live = sample(all);
	for (auto& d : catalog()) {
		bool found = false;
		for (auto& e : live) if (Path::parse(e.first, p) && p.object == d.object && p.counter == d.name) found = true;
		checks++;
		if (!found) { fails++; printf("FEHLER: %s\\%s wird nicht gemessen\n", d.object, d.name); }
	}
	for (auto& e : live) if (Path::parse(e.first, p) && !find(p.object, p.counter)) { fails++; printf("FEHLER: %s fehlt im Katalog\n", e.first.c_str()); }
	if (system(("rm -rf " + r).c_str()) != 0) fails++;

	// Protokolldatei hin und zurück
	for (char sep : { ',', '\t' }) {
		LogData d;
		std::string err, t = logHeader({ "\\\\S\\A(\"x\")\\b", "\\\\S\\C\\d" }, sep) + logRow(1000000.25, { 1.5, NAN }, sep) + logRow(1000001.25, { 2, 3 }, sep);
		CHECK(parseLog(t, d, err) && d.paths.size() == 2 && d.paths[0] == "\\\\S\\A(\"x\")\\b");
		CHECK(d.rows.size() == 2 && near(d.times[0], 1000000.25) && d.rows[0][0] == 1.5 && std::isnan(d.rows[0][1]) && d.rows[1][1] == 3);
	}
	LogData d;
	std::string err;
	CHECK(!parseLog("a,b\n1,2\n", d, err) && !parseLog("", d, err));
	CHECK(!parseLog(logHeader({ "\\a\\b" }, ',') + logRow(5, { 1 }, ','), d, err) && err.find("weniger als zwei") != std::string::npos);

	// Einstellungen
	Config c, e;
	c.name = "Übersicht\\ 1"; c.comment = "zwei\nZeilen"; c.base = "log"; c.interval = 30; c.stop = Config::STOP_AFTER; c.tsv = true; c.alert = true; c.program = "/bin/x a=b";
	c.counters = { { "\\Speicher\\Seiten/s", false, 0.125 }, { "\\Prozessor(_Total)\\Prozessorzeit (%)", true, 90 } };
	CHECK(parseConfig(serialize(c), e) && e.name == c.name && e.comment == c.comment && e.interval == 30 && e.stop == Config::STOP_AFTER && e.tsv && e.alert && e.program == c.program);
	CHECK(e.counters.size() == 2 && !e.counters[0].over && e.counters[0].limit == 0.125 && e.counters[1].path == c.counters[1].path);
	CHECK(serialize(e) == serialize(c));
	CHECK(makeId("Meine Ü") == "Meine__xc3_x9c" && makeId("../x") == "_x2e_x2e_x2fx");
	c.folder = "/l";
	CHECK(fileName(c, 7, 0) == "/l/log_000007.tsv");
	c.suffix = false; c.tsv = false;
	CHECK(fileName(c, 7, 0) == "/l/log.csv");
	CHECK(validate(c, 0).empty());
	c.toEventLog = false; CHECK(!validate(c, 0).empty());
	c.alert = false; CHECK(validate(c, 0).empty());
	c.stop = Config::STOP_FULL; CHECK(!validate(c, 0).empty());
	c.stop = Config::STOP_AT; c.stopAt = 5; CHECK(!validate(c, 10).empty() && validate(c, 1).empty());
	c.counters.clear(); CHECK(!validate(c, 0).empty());
	CHECK(alertFires({ "", true, 10 }, 11) && !alertFires({ "", true, 10 }, 10) && alertFires({ "", false, 10 }, 9) && !alertFires({ "", true, 0 }, NAN));
	printf("pdcore: %d Prüfungen, %d Fehler\n", checks, fails);
	return fails != 0;
}
