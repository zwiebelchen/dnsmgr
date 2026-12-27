// Prüfungen für iascore; "make test".
#include "iascore.h"
#include <cstdio>
using namespace ias;
static int n = 0, bad = 0;
static void ok(bool c, const char* what) { n++; if (!c) { bad++; printf("FEHLER: %s\n", what); } }
static bool has(const std::string& t, const char* s) { return t.find(s) != std::string::npos; }

int main() {
	Config c;
	c.settings.description = "Büro";
	Client k; k.name = "Switch 1"; k.address = "10.0.0.0/24"; k.secret = "geheim1234"; k.signature = true;
	c.clients.push_back(k);
	Policy p; p.name = "WLAN"; p.session = 60; p.vlan = "20"; p.attributes = { { "Filter-Id", "a" }, { "Filter-Id", "b" } };
	Condition g; g.values = { "WLAN", "FIRMA\\Technik" };
	Condition t; t.kind = TIMES; for (int d = 1; d <= 5; d++) for (int h = 8; h < 18; h++) { char x[8]; snprintf(x, sizeof x, "%d:%02d", d, h); t.values.push_back(x); }
	Condition s; s.kind = CALLED; s.values = { "(AP|SW)/1" };
	p.conditions = { g, t, s };
	c.policies.push_back(p);
	ok(checkAll(c).empty(), "gültig");
	ok(format(parse(format(c))) == format(c), "lesen und schreiben");
	const Config r = parse(format(c));
	ok(r.policies[0].conditions[2].values == s.values && r.policies[0].conditions[0].values == g.values, "Muster mit senkrechtem Strich");
	ok(r.clients[0].signature && r.policies[0].attributes.size() == 2 && r.settings.description == "Büro", "Felder");
	ok(timesText(t.values) == "Mo-Fr 08:00-18:00", "Zeiten");
	ok(timesText({ "0:23", "6:00", "6:01" }) == "Sa 00:00-02:00, So 23:00-24:00", "Zeiten bis Mitternacht");

	std::string x = policyFile(c);
	ok(has(x, "(\"%{ice2k_ingroup:/usr/lib/ice2k/ias-ingroup %{hex:&User-Name} 'WLAN'}\" == \"ja\") || ") && has(x, "'FIRMA/Technik'"), "Gruppen");
	ok(has(x, "\"%{Called-Station-Id}\" =~ /(AP|SW)\\/1/i") && has(x, "\"%{outer.request:Called-Station-Id}\""), "Muster, auch im Tunnel");
	ok(has(x, "&Session-Timeout := 3600") && has(x, "&Filter-Id := \"a\"") && has(x, "&Filter-Id += \"b\"") && has(x, "&Tunnel-Private-Group-Id := \"20\""), "Profil");
	ok(has(x, "if (&User-Password)") && has(x, "if (&MS-CHAP-Response)") && !has(x, "if (&MS-CHAP2-Response)"), "Methoden");
	c.policies[0].enabled = false;
	x = policyFile(c);
	ok(!has(x, "WLAN") && has(x, "Keine Richtlinie trifft zu") && !has(x, "else {"), "ohne aktive Richtlinie wird abgelehnt");
	c.policies.clear();
	ok(has(policyFile(c), "reject"), "ohne Richtlinie wird abgelehnt");
	x = siteFile(c);
	ok(has(x, "ipaddr = 10.0.0.0/24") && has(x, "require_message_authenticator = yes") && has(x, "port = 1645") && has(x, "clients = ice2k_ias_clients") && !has(x, "ipv6addr"), "Clients, Anschlüsse");
	k.address = "fe80::1"; c.clients.push_back(k);
	ok(has(siteFile(c), "ipv6addr = ::\n") && has(siteFile(c), "ipv6addr = fe80::1"), "IPv6");
	ok(has(siteFile(Config()), "client ice2k_none"), "ohne Clients");
	ok(!has(modulesFile(c, ""), "--domain") && has(modulesFile(c, "FIRMA"), ":-FIRMA}"), "Domäne");

	k.secret = "kurz"; ok(!check(k).empty(), "kurzer Schlüssel");
	k.secret = "abc\"defgh"; ok(!check(k).empty(), "Anführungszeichen im Schlüssel");
	k.secret = "geheim1234"; k.address = "10.0.0.1/33"; ok(!check(k).empty(), "Maske");
	k.address = "server"; ok(!check(k).empty(), "Name statt Adresse");
	k.address = "10.0.0.1"; k.name = "a\"b"; ok(!check(k).empty(), "Clientname");
	p.name = "%{exec:x}"; ok(!check(p).empty(), "Ausdruck im Namen");
	p.name = "x"; p.conditions.clear(); ok(!check(p).empty(), "ohne Bedingung");
	p.conditions = { g }; p.vlan = "5000"; ok(!check(p).empty(), "VLAN");
	p.vlan = ""; p.attributes = { { "Filter Id", "a" } }; ok(!check(p).empty(), "Attributname");
	p.attributes = { { "Filter-Id", "a\" := x" } }; ok(!check(p).empty(), "Attributwert");
	g.values = { "a'b" }; ok(!check(g).empty(), "Hochkomma im Gruppennamen");
	s.values = { "a)" }; ok(!check(s).empty(), "Klammer"); s.values = { "a\\" }; ok(!check(s).empty(), "Schrägstrich am Ende"); s.values = { "%{User-Name}" }; ok(!check(s).empty(), "Ausdruck im Muster");
	t.values = { "7:00" }; ok(!check(t).empty(), "Wochentag");
	Settings z; z.acctPorts = "1812"; ok(!check(z).empty(), "doppelter Anschluss");
	z = Settings(); z.logDir = "/var/log/$(x)"; ok(!check(z).empty(), "Protokollordner");
	ok(randomSecret().size() == 32 && randomSecret() != randomSecret(), "Zufall");
	LogEntry e;
	ok(parseLog("2026-12-28 00:10;Verweigert;anna;SW;0;;Grund; mehr", e) && e.user == "anna" && e.policy.empty() && e.reason == "Grund; mehr" && !parseLog("x", e), "Protokollzeile");
	printf("iascore: %d Prüfungen, %d Fehler\n", n, bad);
	return bad != 0;
}
