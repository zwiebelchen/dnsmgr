#include "dhcpcore.h"
#include <cstdio>
using namespace dhcp;
static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)

int main() {
	const std::string head = "address,hwaddr,client_id,valid_lifetime,expire,subnet_id,fqdn_fwd,fqdn_rev,hostname,state,user_context,pool_id\n";
	const std::string old = head + "10.0.0.5,aa:aa,,3600,500,1,0,0,alt.,0,,0\n10.0.0.6,bb:bb,,3600,5000,1,0,0,b,0,,0\n";
	const std::string cur = head +
		"10.0.0.5,aa:aa,01:aa,3600,5000,1,0,0,neu.firma.test.,0,,0\n"   // erneuert
		"10.0.0.7,cc:cc,,3600,900,1,0,0,c,0,,0\n"                        // abgelaufen
		"10.0.0.8,dd:dd,,3600,5000,1,0,0,d,0,,0\n10.0.0.8,dd:dd,,0,5000,1,0,0,d,0,,0\n"   // gelöscht
		"10.0.0.10,ee:ee,,3600,5000,2,0,0,e,1,,0\n";
	auto l = parseLeases({ old, cur }, 1000);
	CHECK(l.size() == 3 && l[0].ip == "10.0.0.5" && l[0].hostname == "neu.firma.test" && l[1].ip == "10.0.0.6" && l[2].declined());
	CHECK(deletionLine(l[0]) == "10.0.0.5,aa:aa,01:aa,0,5000,1,0,0,neu.firma.test.,0,,0");
	CHECK(parseLeases({ old, cur, deletionLine(l[0]) }, 1000).size() == 2);
	Stats s = stats({ { "10.0.0.5", "10.0.0.9" }, { "kaputt", "10.0.0.1" } }, l, 1);
	CHECK(s.total == 5 && s.used == 2 && s.free() == 3 && s.percent(s.used) == 40);
	CHECK(Stats().percent(0) == 0);

	json::value c = json::parse(R"({"Dhcp4":{"subnet4":[{"subnet":"10.0.0.0/24","client-class":"gaeste","option-data":[{"name":"ntp-servers","data":"10.0.0.1"},{"name":"routers","data":"10.0.0.9"}]}]}})");
	json::object& o = *subnet(c, "10.0.0.0/24");
	CHECK(!subnet(c, "10.0.1.0/24"));
	const std::string before = json::serialize(o.at("client-class"));
	CHECK(scopeActive(o));
	setScopeActive(o, false, false);
	CHECK(!scopeActive(o) && str(o, "client-class") == OFF_CLASS);
	setScopeActive(o, false, false);   // zweimal schadet nicht
	setScopeActive(o, true, false);
	CHECK(scopeActive(o) && json::serialize(o.at("client-class")) == before);
	setScopeActive(o, false, true);
	CHECK(!scopeActive(o) && !o.if_contains("client-class") && o.at("client-classes").is_array());
	setScopeActive(o, true, true);
	CHECK(!o.if_contains("client-classes") && str(o, "client-class") == "gaeste");
	CHECK(!wantsClassList("2.4.1") && !wantsClassList("2.6.3") && wantsClassList("2.7.5") && wantsClassList("3.0.0"));

	setOptions(o, { { "routers", "10.0.0.254" }, { "domain-name", "" } });
	CHECK(json::serialize(o.at("option-data")) == R"([{"name":"ntp-servers","data":"10.0.0.1"},{"name":"routers","data":"10.0.0.254"}])");
	json::object leer;
	setOptions(leer, { { "routers", "" } });
	CHECK(!leer.if_contains("option-data"));

	// Beispieldatei des Pakets: Kommentare und ein Komma zu viel
	json::value ex = json::parse(strictJson("{ // a \"b\n# c\n\"Dhcp4\": { /* , */ \"interfaces-config\": { \"interfaces\": [ ] },\n"
		"\"x\": \"http://h/#,]\\\\\", \"y\": \"a\\\",}\",\n\"subnet4\": [ { \"subnet\": \"192.0.2.0/24\", \n// \"flush\": false\n } , ]\n}}"));
	CHECK(str(ex.at("Dhcp4").as_object(), "x") == "http://h/#,]\\" && str(ex.at("Dhcp4").as_object(), "y") == "a\",}");
	CHECK(isExample(ex) && !isExample(skeleton()) && !isExample(c));
	ensureInterfaces(ex);
	CHECK(!isExample(ex) && json::serialize(ex.at("Dhcp4").at("interfaces-config").at("interfaces")) == "[\"*\"]");
	printf("dhcpcore: %d Prüfungen, %d Fehler\n", checks, fails);
	return fails != 0;
}
