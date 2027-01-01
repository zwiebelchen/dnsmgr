// test_shadowcore.cpp -- ohne Oberfläche:
//   g++ -std=c++17 test_shadowcore.cpp shadowcore.cpp -o test_shadowcore && ./test_shadowcore
// Dazu test_shadow.sh mit echtem btrfs und Samba (root, nur auf einem Testserver).
#include "shadowcore.h"
#include "shadowscript.h"
#include "versionscript.h"
#include "../remote/remote.h"
#include <cstdio>

static int failed = 0;
#define CHECK(x) do { if (!(x)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #x); failed++; } } while (0)

static int root(const shadow::Args& a, const std::string& in, std::string& out, std::string& err) { return remote::run(a, out, &err, false, &in); }

// "test_shadowcore enable /mnt/x" usw.: dieselben Aufrufe wie die Oberfläche
static int action(const std::string& what, const std::string& mount, const std::string& arg) {
	std::vector<shadow::Volume> v;
	std::string e;
	if (!shadow::load(root, v, e)) { fprintf(stderr, "%s\n", e.c_str()); return 1; }
	for (auto& x : v) if (x.mount == mount) {
		bool ok = false;
		if (what == "enable") { if (!arg.empty()) x.maxCopies = atoi(arg.c_str()); ok = shadow::enable(root, x, e); }
		else if (what == "disable") ok = shadow::disable(root, x, e);
		else if (what == "create") ok = shadow::create(root, x, e);
		else if (what == "delete") ok = shadow::remove(root, x, arg, e);
		else if (what == "sync") ok = shadow::syncShares(root, e);
		else if (what == "show") {
			ok = true;
			printf("%s kind=%s an=%d kopien=%zu max=%d freigaben=", x.mount.c_str(), x.kind.c_str(), x.enabled, x.copies.size(), x.maxCopies);
			for (auto& s : x.shares) printf("%s,", s.c_str());
			printf("\n");
		}
		if (!ok) fprintf(stderr, "%s\n", e.c_str());
		return ok ? 0 : 1;
	}
	fprintf(stderr, "Volume %s nicht gefunden\n", mount.c_str());
	return 1;
}

int main(int argc, char** argv) {
	using namespace shadow;
	if (argc == 2 && std::string(argv[1]) == "--script") { fputs(SHADOW_SCRIPT, stdout); return 0; }
	if (argc == 2 && std::string(argv[1]) == "--versions") { fputs(VERSION_SCRIPT, stdout); return 0; }
	if (argc >= 3) return action(argv[1], argv[2], argc > 3 ? argv[3] : "");
	setenv("TZ", "Europe/Berlin", 1); tzset();

	// Dateiversionen
	const Versions w = parseVersions("DAYS\t7\nCOPIES\t0\nGB\t5\nMODE\tund\nMAXMB\t100\nSKIP\t*.tmp;~$*\nON\t1\nACTIVE\t0\nFILES\t3\nVERSIONS\t9\nBYTES\t12345678901\n");
	CHECK(w.on && !w.active && w.days == 7 && w.copies == 0 && w.gb == 5 && w.all && w.maxMb == 100 && w.skip == "*.tmp;~$*" && w.count == 9 && w.bytes == 12345678901LL);
	CHECK(!parseVersions("ON\t0\n").on && parseVersions("").days == 14);

	// Zeitplan
	auto d = defaultSchedule();
	CHECK(d.size() == 2 && d[0].calendar() == "Mon,Tue,Wed,Thu,Fri *-*-* 07:00:00" && d[1].text() == "Mo-Fr 12:00");
	Schedule s;
	CHECK(Schedule::parse("Mon,Sat,Sun *-*-* 23:05:00", s) && s.days == 0x61 && s.hour == 23 && s.minute == 5);
	CHECK(s.text() == "Mo, Sa, So 23:05");
	CHECK(!Schedule::parse("Foo *-*-* 1:00:00", s) && !Schedule::parse("Mon *-*-* 25:00:00", s) && !Schedule::parse("", s));
	s.days = 0x7f; CHECK(s.text() == "Täglich 23:05");
	struct tm t = {}; t.tm_year = 126; t.tm_mon = 11; t.tm_mday = 25; t.tm_hour = 12; t.tm_isdst = -1;   // Freitag, 25.12.2026
	const time_t fri = mktime(&t);
	time_t n = nextRun(d, fri);
	struct tm r; localtime_r(&n, &r);
	CHECK(r.tm_mday == 28 && r.tm_hour == 7);              // Montag; 12:00 selbst zählt nicht mehr
	CHECK(nextRun({}, fri) == 0);
	s.days = 1 << 4; s.hour = 11; s.minute = 0;            // nur freitags, heute schon vorbei
	n = nextRun({ s }, fri); localtime_r(&n, &r);
	CHECK(r.tm_mday == 1 && r.tm_hour == 11);

	// Auswertung
	CHECK(copyTime("@GMT-2026.12.28-09.47.00") == 1798451220);
	CHECK(!copyTime("@GMT-2026.12.28-10.47.00x") && !copyTime("daten"));
	auto v = parseProbe("V\t/srv/meine daten\tbtrfs\tbtrfs\t-\t1\t/srv/meine daten/.shadowcopy\t100\t40\nC\t@GMT-2026.12.27-06.00.00\nC\t@GMT-2026.12.28-06.00.00\nS\tMOUNT=/srv/meine daten\nS\tMAX=5\nS\tMINFREE=20\nS\tSCHEDULE=Mon *-*-* 08:00:00\n"
	                    "V\t/\text4\t-\tfs\t0\t/x\t10\t5\n");
	CHECK(v.size() == 2 && v[0].possible() && v[0].enabled && v[0].copies.size() == 2 && v[0].copies[0] == "@GMT-2026.12.28-06.00.00");
	CHECK(v[0].maxCopies == 5 && v[0].minFree == 20 && v[0].schedule.size() == 1 && v[0].avail == 40);
	CHECK(!v[1].possible() && !v[1].reason().empty() && v[1].schedule.size() == 2);

	// smb.conf
	const std::string conf =
		"[global]\n\tworkgroup = X\n\n"
		"[Daten]\n\tpath = /srv/daten\n\tread only = no\n\n# Kommentar zu alt\n"
		"[alt]\n\tpath = /srv/alt\n\tvfs objects = recycle, full_audit\n"
		"[hand]\n\tpath = /srv/hand\n\tVFS Objects = shadow_copy2\n\tshadow:snapdir = .zfs/snapshot\n"
		"[dfs]\n\tpath = /srv/dfs\n\tmsdfs root = yes\n"
		"[profile]\n\tpath = /srv/%U\n"
		"[drucker]\n\tpath = /tmp\n\tprintable = yes\n"
		"[sysvol]\n\tpath = /var/lib/samba/sysvol\n";
	auto sh = sharesOf(conf);
	CHECK(sh.size() == 3 && sh[0].name == "Daten" && sh[2].path == "/srv/hand");
	const std::vector<Target> all = { { "daten", "/srv", "/srv/.shadowcopy" }, { "alt", "/srv", "/srv/.shadowcopy" }, { "hand", "/srv", "/srv/.shadowcopy" } };
	const std::string on = applyShares(conf, all, "dfs_samba4 acl_xattr");
	CHECK(on.find("read only = no\n\tvfs objects = dfs_samba4 acl_xattr shadow_copy2\n\tshadow:snapdir = /srv/.shadowcopy\n\tshadow:mountpoint = /srv\n\tshadow:basedir = /srv\n\n# Kommentar") != std::string::npos);
	CHECK(on.find("vfs objects = recycle full_audit shadow_copy2") != std::string::npos);
	CHECK(on.find("VFS Objects = shadow_copy2\n\tshadow:snapdir = .zfs/snapshot\n[dfs]") != std::string::npos);
	CHECK(applyShares(on, all, "dfs_samba4 acl_xattr") == on);
	const std::string off = applyShares(on, {}, "dfs_samba4 acl_xattr");
	CHECK(off.find("/.shadowcopy") == std::string::npos && off.find("dfs_samba4") == std::string::npos);
	CHECK(off.find("vfs objects = recycle full_audit\n") != std::string::npos);
	CHECK(applyShares(conf, {}, "") == conf);
	CHECK(ownDir("/.shadowcopy") && ownDir("/var/lib/ice2k/shadowcopy/x-1") && !ownDir(".snapshots"));

	// FSRVP: independent Snapper provider, preservation of existing VFS,
	// foreign configs, special shares and scheduled shadow-copy sync.
	auto configs=parseSnapperConfigs("vss,/srv/daten\n\"quoted\",\"/srv/a,b\"\nwrong,relative\n");
	CHECK(configs.size()==2 && configs[1].second=="/srv/a,b");
	std::string vss,e;
	CHECK(planVss(conf,"Daten","acl_xattr",true,vss,e));
	CHECK(vss.find("registry shares = yes")!=std::string::npos && vss.find("include = registry")!=std::string::npos);
	CHECK(vss.find("vfs objects = acl_xattr snapper")!=std::string::npos);
	CHECK(applyShares(vss,all,"acl_xattr").find("vfs objects = acl_xattr snapper")!=std::string::npos);
	std::string disabled;
	CHECK(planVss(vss,"Daten","acl_xattr",false,disabled,e) && disabled.find("# ice2k-fsrvp: managed")==std::string::npos);
	CHECK(!planVss(conf,"hand","",true,vss,e));
	CHECK(!planVss(conf,"sysvol","",true,vss,e));
	CHECK(!planVss(conf,"Daten","shadow_copy2",true,vss,e));
	CHECK(!planVss("[global]\ninclude = /etc/samba/extra.conf\n[data]\npath = /srv\n","data","",true,vss,e));
	CHECK(!planVss("[global]\n[data]\npath = /srv\nvfs objects = snapper\n","data","",false,vss,e));

	printf(failed ? "%d Fehler\n" : "shadowcore: alles in Ordnung\n", failed);
	return failed != 0;
}
