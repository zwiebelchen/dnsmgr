// g++ -std=c++17 test_nfscore.cpp nfscore.cpp -o t && ./t
#include "nfscore.h"
#include <cstdio>
static int n = 0, bad = 0;
#define CHECK(x) do { n++; if (!(x)) { bad++; printf("FEHLER Zeile %d: %s\n", __LINE__, #x); } } while (0)
using namespace nfs;
int main() {
	const std::string t =
		"# Beispiel\n"
		"/srv/homes hostname1(rw,sync,no_subtree_check) *.firma.example(ro)\n"
		"\"/srv/mit leer\" 192.168.1.0/24(rw,anonuid=1000,crossmnt)\n"
		"/srv/zwei\\040teile -sync,rw pc1 pc2(ro) \\\n"
		"   pc3(no_root_squash,sec=krb5p)   # am Ende\n"
		"\n"
		"/pub (ro,all_squash)\n"
		"/allein\n";
	auto e = parse("/etc/exports", t);
	CHECK(e.size() == 5);
	CHECK(e[0].clients.size() == 2 && e[0].clients[0].writable() && !e[0].clients[1].writable());
	CHECK(e[1].path == "/srv/mit leer" && e[1].clients[0].value("anonuid") == "1000");
	CHECK(e[2].path == "/srv/zwei teile" && e[2].count == 2 && e[2].clients.size() == 3);
	CHECK(e[2].clients[0].writable() && !e[2].clients[1].writable() && e[2].clients[1].has("ro") && !e[2].clients[1].has("rw"));
	CHECK(e[2].clients[2].rootAccess() && e[2].clients[2].security() == "krb5p" && e[2].clients[2].writable());
	CHECK(e[3].clients[0].host == "*" && e[3].clients[0].allAnonymous());
	CHECK(e[4].clients.size() == 1 && e[4].clients[0].host == "*" && e[4].clients[0].security() == "sys");
	// Rundreise
	for (auto& x : e) { auto y = parse("x", format(x)); CHECK(y.size() == 1 && y[0].path == x.path && format(y[0]) == format(x)); }
	// Ändern lässt den Rest stehen
	Export c = e[1];
	c.clients[0].flag("rw", "ro", false, false);
	c.clients[0].set("anonuid", "");
	c.clients[0].flag("no_root_squash", "root_squash", true, false);
	std::string r = change(t, c);
	CHECK(r.find("/srv/mit\\040leer 192.168.1.0/24(ro,crossmnt,no_root_squash)\n") != std::string::npos);
	CHECK(r.find("# Beispiel\n") == 0 && r.find("# am Ende") != std::string::npos);
	r = change(t, e[2], true);
	CHECK(parse("x", r).size() == 4 && r.find("pc3") == std::string::npos && r.find("/pub (ro") != std::string::npos);
	Export neu; neu.path = "/srv/neu"; neu.clients.push_back(Client()); neu.clients[0].options = { "rw", "sync", "no_subtree_check" };
	r = change("/a b(ro)", neu);
	CHECK(r == "/a b(ro)\n/srv/neu *(rw,sync,no_subtree_check)\n");
	Client k; k.flag("no_root_squash", "root_squash", false, false); CHECK(k.options.empty());
	k.options = { "root_squash", "rw", "no_root_squash" }; k.flag("no_root_squash", "root_squash", true, false); CHECK(k.options.size() == 2 && k.rootAccess());
	for (const char* h : { "*", "pc1", "pc1.firma.example", "*.firma.example", "192.168.1.0/24", "10.0.0.0/255.0.0.0", "fd00::/64", "@rechner", "10.1.1.1" }) CHECK(checkHost(h).empty());
	for (const char* h : { "", "pc 1", "pc1(rw)", "192.168.1.0/33", "192.168/16", "-x", "@", "a,b", "pc1/24" }) CHECK(!checkHost(h).empty());
	CHECK(checkPath("/srv/x").empty() && checkPath("/runner").empty() && !checkPath("srv").empty() && !checkPath("/proc/1").empty() && !checkPath("/a/../b").empty());
	CHECK(checkId("").empty() && checkId("65534").empty() && !checkId("nobody").empty() && !checkId("-2").empty());
	auto m = parseClients("@@v4\nclientid: 0x1\naddress: \"192.168.1.5:812\"\nstatus: confirmed\nname: \"Linux NFSv4.2 pc5\"\nminor version: 2\n@@v4\naddress: \"[fd00::5]:900\"\n@@v3 192.168.1.9:/srv/daten:0x00000001\n");
	CHECK(m.size() == 3 && m[0].address == "192.168.1.5" && m[0].version == "4.2" && m[0].state == "Verbunden" && m[1].address == "[fd00::5]" && m[2].name == "/srv/daten");
	printf("nfscore: %d Prüfungen, %d Fehler\n", n, bad);
	return bad != 0;
}
