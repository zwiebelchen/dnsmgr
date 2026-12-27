// Tests des DNS-Kerns ohne Oberfläche, ohne BIND und ohne root.
// make test   (oder: g++ -std=c++17 test_dnscore.cpp dnscore.cpp)
#include "dnscore.h"
#include "../common/svcprobe/svcprobe.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
using namespace dns;
static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #c); fails++; } } while (0)
static bool has(const std::string& s, const std::string& n) { return s.find(n) != std::string::npos; }
static const Record* find(const std::vector<Record>& v, const std::string& n, const std::string& t, const std::string& d = "") {
	for (auto& r : v) if (r.rawName == n && r.rawType == t && (d.empty() || r.data == d)) return &r;
	return NULL;
}

static const char* ZONE =
	"$TTL 604800\n"
	"@\tIN\tSOA\tsrv. admin.firma.test. ( 7 ; Serial\n\t1W 1D 4W 1W )\n"
	"@\tIN\tNS\tsrv.\n"
	"\tIN\tNS\tsrv2.\n"
	"www\tIN\tA\t10.0.0.1\n"
	"www\tIN\tA\t10.0.0.2\n"
	"www2 3600 IN A 10.0.0.11\n"
	"mail\tA\t10.0.0.3\n"
	"\tTXT\t\"a;b\" \"c d\"\n"
	"@ MX 10 mail\n"
	"$ORIGIN sub.firma.test.\n"
	"ftp CNAME mail.firma.test.\n"
	"web CNAME ftp\n";

static void zoneText() {
	auto v = parseZoneText(ZONE, "firma.test");
	CHECK(v.size() == 11);
	CHECK(find(v, "@", "SOA", "[7], srv., admin.firma.test."));
	CHECK(find(v, "@", "NS", "srv2."));                    // geerbter Name
	CHECK(find(v, "www2", "A", "10.0.0.11"));               // TTL vor der Klasse
	CHECK(find(v, "mail", "TXT", "a;bc d"));                // Semikolon in Anführungszeichen
	CHECK(find(v, "@", "MX", "[10] mail"));
	CHECK(find(v, "ftp.sub", "CNAME", "mail.firma.test."));  // $ORIGIN
	CHECK(find(v, "web.sub", "CNAME", "ftp.sub.firma.test."));
	Soa s;
	CHECK(parseSoa(ZONE, "firma.test", s) && s.serial == 7 && s.refresh == 604800 && s.retry == 86400 && s.minimum == 604800);
	CHECK(has(bumpSerial(ZONE), "( 8 ; Serial"));
	CHECK(has(bumpSerial("@ IN SOA ns1 h2.x. 2026122701 1 2 3 4\n"), "2026122702 1 2"));

	// Round-Robin: genau der gewählte Eintrag, nicht der erste gleichnamige
	std::string t = ZONE;
	Record r = *find(v, "www", "A", "10.0.0.2");
	CHECK(replaceRecord(t, "firma.test", r, ""));
	CHECK(has(t, "10.0.0.1\n") && !has(t, "10.0.0.2\n") && has(t, "( 8"));
	CHECK(!replaceRecord(t, "firma.test", r, ""));          // schon weg

	// Eintrag gelöscht, von dem der nächste den Namen erbt
	t = ZONE;
	CHECK(replaceRecord(t, "firma.test", *find(v, "mail", "A"), ""));
	CHECK(find(parseZoneText(t, "firma.test"), "mail", "TXT"));
	CHECK(!find(parseZoneText(t, "firma.test"), "www2", "TXT"));

	// Änderung unter fremdem $ORIGIN und Anhängen danach
	t = ZONE;
	CHECK(replaceRecord(t, "firma.test", *find(v, "ftp.sub", "CNAME"), "ftp.sub\tIN\tCNAME\tneu.firma.test."));
	t = addLine(t, "firma.test", "letzter\tIN\tA\t10.0.0.9");
	auto w = parseZoneText(t, "firma.test");
	CHECK(w.size() == 12 && find(w, "ftp.sub", "CNAME", "neu.firma.test.") && find(w, "web.sub", "CNAME") && find(w, "letzter", "A"));
	CHECK(find(w, "@", "SOA", "[9], srv., admin.firma.test."));
}

static void conf() {
	Paths p;
	const std::string c =
		"// zone \"kommentar\" { type master; };\n"
		"/* zone \"auch\" { }; */\n"
		"zone \"a.test\" {\n\ttype slave;\n\tmasters { 10.0.0.1; 10.0.0.2 port 5353; };\n\tfile \"db.a\";\n};\n"
		"zone \"b.test\" IN { type master; file \"/etc/bind/db.b\"; allow-transfer { none; }; };\n"
		"zone \"c.test\" { type forward; forward only; forwarders { 10.0.0.9; }; };\n"
		"view \"innen\" { zone \"10.in-addr.arpa\" { type stub; primaries { ::1; }; }; };\n"
		"include \"/var/lib/samba/bind-dns/named.conf\";\n";
	auto z = parseZones(c, p);
	CHECK(z.size() == 4);
	CHECK(z[0].type == ZoneType::Secondary && z[0].masters.size() == 2 && z[0].masters[1] == "10.0.0.2 port 5353" && z[0].file == "/var/cache/bind/db.a");
	CHECK(z[1].type == ZoneType::Primary && z[1].editable() && !z[0].editable());
	CHECK(z[2].type == ZoneType::Forward && z[2].forwardOnly && z[2].masters[0] == "10.0.0.9");
	CHECK(z[3].type == ZoneType::Stub && z[3].isReverse);
	// Verschachtelte Klammern: früher blieb "}; allow..." als Rest stehen
	const std::string d = removeZone(removeZone(c, "a.test"), "B.TEST.");
	CHECK(parseZones(d, p).size() == 2 && !has(d, "masters") && !has(d, "allow-transfer") && has(d, "include") && has(d, "kommentar"));
	Zone n; n.name = "neu.test"; n.type = ZoneType::Forward; n.masters = { "192.0.2.1" };
	const std::string e = appendZone(d, n, p);
	CHECK(parseZones(e, p).size() == 3 && removeZone(e, "neu.test") == d);

	const std::string o = "options {\n\tdirectory \"/var/cache/bind\";\n\t// forwarders { 0.0.0.0; };\n\tlisten-on port 5353 { 127.0.0.1; };\n};\n";
	CHECK(optionTokens(o, "forwarders").empty());
	const std::string o2 = setOption(o, "forwarders", "{ 9.9.9.9; }");
	CHECK(optionTokens(o2, "forwarders").size() == 1 && has(o2, "// forwarders") && has(o2, "listen-on port 5353"));
	CHECK(optionTokens(setOption(o2, "forwarders", "{ 1.1.1.1; 8.8.8.8; }"), "forwarders").size() == 2);
	CHECK(setOption(o2, "forwarders", "") == o);
}

static void sambaText() {
	auto v = parseSambaQuery("  Name=, Records=2, Children=0\n    SOA: serial=5, refresh=900, retry=600, expire=86400, minttl=3600, ns=vm.f.test., email=h.f.test. (flags=600000f0, serial=5, ttl=3600)\n"
		"    MX: mail.f.test. (10) (flags=f0, serial=2, ttl=900)\n  Name=_tcp, Records=0, Children=3\n  Name=_ldap, Records=1, Children=0\n    SRV: vm.f.test. (389, 0, 100) (flags=f0, serial=2, ttl=900)\n", "");
	CHECK(v.size() == 4 && v[0].data == "[5], vm.f.test., h.f.test." && v[1].data == "[10] mail.f.test." && v[1].rawData == "mail.f.test. 10");
	CHECK(v[2].isFolder && v[3].data == "[0][100][389] vm.f.test." && v[3].rawData == "vm.f.test. 389 0 100");
	auto z = parseSambaZones("  2 zone(s) found\n\n  pszZoneName  : f.test\n  dwDpFlags : DNS_DP_AUTOCREATED DNS_DP_DOMAIN_DEFAULT DNS_DP_ENLISTED\n  pszDpFqdn : DomainDnsZones.f.test\n\n"
		"  pszZoneName  : _msdcs.f.test\n  pszDpFqdn : ForestDnsZones.f.test\n");
	CHECK(z.size() == 2 && z[0].scope == Scope::Domain && z[1].scope == Scope::Forest && z[0].adIntegrated);
	std::string n, t, d, e;
	CHECK(lineToSamba("_sip._tcp IN SRV 1 2 5060 t.", n, t, d, e) && d == "t. 5060 1 2");
	CHECK(lineToSamba("@\tIN\tTXT\t\"v=spf1 a; -all\"", n, t, d, e) && d == "\"v=spf1 a; -all\"");
	auto x = parseSambaQuery("  Name=, Records=1, Children=0\n    TXT: \"v=spf1 -all\",\"zwei\" (flags=f0, serial=1, ttl=900)\n", "");
	CHECK(x.size() == 1 && x[0].data == "v=spf1 -allzwei" && x[0].rawData == "\"v=spf1 -all\" \"zwei\"");
}

static void server() {
	char dir[] = "/tmp/dnscoreXXXXXX";
	const std::string D = mkdtemp(dir);
	Paths p;
	p.confLocal = D + "/local"; p.confOptions = D + "/options"; p.confMain = D + "/main"; p.zoneDir = D; p.cacheDir = D; p.smbConf = D + "/smb";
	std::ofstream(p.confLocal) << "// leer\n";
	std::ofstream(p.confOptions) << "options {\n\tvalidate-except { \"eigen.test\"; };\n};\n";
	std::vector<std::string> log;
	int checkRc = 0;
	Runner run = [&](const std::vector<std::string>& a, std::string& out) {
		std::string l; for (auto& x : a) l += x + " ";
		log.push_back(l);
		if (a[0] == "rndc") return 0;
		if (a[0] == "named-checkconf") { out = "kaputt"; return checkRc; }
		return svcprobe::runLocal(a, out);
	};
	Server s(run, p);
	std::string e;
	CHECK(!s.isDc());
	CHECK(s.createPrimary("firma.test", "srv", e));
	CHECK(!s.createPrimary("Firma.Test", "srv", e) && has(e, "vorhanden"));
	CHECK(!s.createPrimary("x\"; }; include \"/etc/shadow", "srv", e));
	Zone z = s.fileZones()[0];
	CHECK(s.addRecord(z, "", "www\tIN\tA\t10.0.0.1", e) && s.addRecord(z, "", "www2\tIN\tA\t10.0.0.10", e));
	auto r = s.records(z);
	// Früher fand "IP ändern" nur Zeilen mit " A " (Leerzeichen), nicht die
	// selbst angelegten mit Tabulator.
	CHECK(s.modifyRecord(z, *find(r, "www", "A"), "www\tIN\tA\t10.0.0.7", e));
	r = s.records(z);
	CHECK(find(r, "www", "A", "10.0.0.7") && find(r, "www2", "A", "10.0.0.10"));
	// Unterdomänen und Delegierungen als Ordner
	CHECK(s.addRecord(z, "labor", "pc1\tIN\tA\t10.0.1.1", e) && s.addRecord(z, "labor", "@\tIN\tA\t10.0.1.9", e));
	CHECK(s.addRecord(z, "tief.labor", "x\tIN\tA\t10.0.1.2", e));
	r = s.records(z);
	CHECK(find(r, "labor", "") && find(r, "labor", "")->isFolder && !find(r, "pc1.labor", "A") && !find(r, "labor", "A"));
	r = s.records(z, "labor");
	CHECK(r.size() == 3 && find(r, "pc1.labor", "A") && find(r, "pc1.labor", "A")->name == "pc1" && find(r, "labor", "A") && find(r, "tief.labor", ""));
	CHECK(s.modifyRecord(z, *find(r, "pc1.labor", "A"), "pc1.labor\tIN\tA\t10.0.1.5", e) && find(s.records(z, "labor"), "pc1.labor", "A", "10.0.1.5"));
	CHECK(!s.createDelegation(z, "", "kind", { { "ns1.kind.firma.test", "" } }, e) && has(e, "IP-Adresse"));
	CHECK(!s.createDelegation(z, "", "ki nd", { { "ns.x.test", "" } }, e));
	CHECK(s.createDelegation(z, "", "kind", { { "ns1.kind.firma.test", "10.0.2.1" }, { "ns.fremd.test.", "" } }, e));
	r = s.records(z);
	CHECK(find(r, "kind", "") && find(r, "kind", "")->type == "(Delegierung)");
	r = s.records(z, "kind");
	CHECK(r.size() == 3 && find(r, "kind", "NS", "ns.fremd.test.") && find(r, "ns1.kind", "A", "10.0.2.1"));
	CHECK(s.deleteDomain(z, "kind", e) && s.deleteDomain(z, "labor", e) && !s.deleteDomain(z, "", e));
	r = s.records(z);
	CHECK(!find(r, "kind", "") && !find(r, "labor", "") && find(r, "www", "A") && find(r, "www2", "A"));
	CHECK(s.reloadZone(z, e) && has(log.back(), "rndc reload firma.test") && s.writeDataFiles(NULL, e) && log.back() == "rndc sync ");
	std::ofstream(p.smbConf) << "[global]\n\trealm = X\n[netlogon]\n";
	CHECK(!s.scavenging() && s.setScavenging(true, e) && s.scavenging() && has(s.readFile(p.smbConf), "[global]\n\tdns zone scavenging = yes\n\trealm"));
	CHECK(s.setScavenging(false, e) && !s.scavenging());
	unlink(p.smbConf.c_str());
	Soa so; CHECK(s.soa(z, so) && so.serial > 4);

	CHECK(!s.createSecondary("b.test", {}, e) && !s.createSecondary("b.test", { "10.0.0" }, e));
	CHECK(s.createSecondary("b.test", { "10.0.0.5" }, e) && s.createStub("c.test", { "10.0.0.6" }, e));
	CHECK(s.fileZones().size() == 3);
	CHECK(has(s.readFile(p.confOptions), "\"eigen.test\"; \"c.test\";"));
	CHECK(s.setMasters(s.fileZones()[1], { "10.0.0.8", "10.0.0.9" }, e) && s.fileZones()[1].masters.size() == 2);

	Zone f; f.name = "partner.test"; f.masters = { "192.0.2.53" }; f.forwardOnly = true;
	CHECK(s.setConditionalForwarders({ f }, e) && s.conditionalForwarders().size() == 1);
	Zone bad = f; bad.name = "firma.test";
	CHECK(!s.setConditionalForwarders({ bad }, e) && has(e, "vorhanden"));
	CHECK(s.setForwarders({ { "9.9.9.9", "2620:fe::fe" }, true }, e) && s.forwarders().servers.size() == 2 && s.forwarders().only);
	CHECK(s.setForwarders({}, e) && s.forwarders().servers.empty() && !s.forwarders().only);
	CHECK(s.setConditionalForwarders({}, e) && s.conditionalForwarders().empty() && !has(s.readFile(p.confOptions), "partner.test"));
	CHECK(has(s.readFile(p.confOptions), "eigen.test"));

	// Lehnt named-checkconf ab, bleibt alles beim Alten
	const std::string l0 = s.readFile(p.confLocal), o0 = s.readFile(p.confOptions);
	checkRc = 1;
	CHECK(!s.setConditionalForwarders({ f }, e) && has(e, "kaputt"));
	CHECK(s.readFile(p.confLocal) == l0 && s.readFile(p.confOptions) == o0);
	CHECK(!s.createPrimary("neu.test", "srv", e) && s.readFile(D + "/db.neu.test").empty());
	checkRc = 0;
	CHECK(s.deleteZone(z, e) && s.fileZones().size() == 2 && s.readFile(z.file).empty());
	CHECK(!s.deleteZone(z, e) && has(e, "nicht gefunden"));
	(void)!system(("rm -rf " + D).c_str());
}

int main() {
	zoneText(); conf(); sambaText(); server();
	std::string last;
	CHECK(reverseZoneFor("10.1.2.3", last) == "2.1.10.in-addr.arpa" && last == "3");
	CHECK(reverseZoneFor("::1", last).empty());
	printf("dnscore: %d Prüfungen, %d Fehler\n", checks, fails);
	return fails != 0;
}
