// Rechte freigegebener Ordner (rights.h); der zweite Teil braucht root und acl.
#include <cstdlib>
#include <cstdio>
#include "rights.h"
#include <unistd.h>
static int bad = 0;
#define CHECK(x) do { if (!(x)) { printf("FEHLER Zeile %d: %s\n", __LINE__, #x); bad++; } } while (0)
using namespace rights;
static int sh(const std::vector<std::string>& a, std::string& out) {
	std::string c;
	for (auto& x : a) { c += " '"; for (char ch : x) if (ch == '\'') c += "'\\''"; else c += ch; c += "'"; }
	out.clear();
	FILE* f = popen((c + " 2>&1").c_str(), "r");
	char b[512]; size_t n;
	while ((n = fread(b, 1, sizeof b, f)) > 0) out.append(b, n);
	return pclose(f);
}
int main() {
	Rights r = parse("# file: /x\n# owner: root\n# group: root\nuser::rwx\ngroup::rwx\ngroup:FIRMA\\\\domain\\040users:r-x\ngroup:FIRMA\\\\vertrieb:rwx\nuser:nobody:---\nmask::rwx\nother::---\ndefault:group:x:rwx\n");
	CHECK(r.entries.size() == 2 && r.others == NONE);
	CHECK(r.entries[0].name == "FIRMA\\domain users" && r.entries[0].access == READ && r.entries[1].access == CHANGE);
	CHECK(parse("# group: lager\ngroup::rwx\nother::r-x\n").entries.size() == 1);
	Rights s; s.entries = { { true, "a", CHANGE }, { false, "b", READ } }; s.others = READ;
	CHECK(spec(s, { "5", "6" }, true) == "u::rwx,g::r-x,o::r-x,m::rwx,g:5:rwx,u:6:r-x,d:u::rwx,d:g::r-x,d:o::r-x,d:m::rwx,d:g:5:rwx,d:u:6:r-x");
	CHECK(spec(s, { "5", "6" }, false) == "u::rwX,g::r-X,o::r-X,m::rwX,g:5:rwX,u:6:r-X");
	CHECK(systemPath("/") && systemPath("/etc/samba") && systemPath("/srv") && systemPath("/var/lib/samba/sysvol") && systemPath("/srv/../etc") && !systemPath("/srv/daten/vertrieb") && !systemPath("/home/daten"));
	if (getuid() == 0) {
		const std::string d = "/tmp/rechtetest", f = d + "/neu/a b";
		std::string o, e;
		sh({ "rm", "-rf", d }, o);
		s.entries = { { true, "daemon", CHANGE }, { false, "nobody", READ } }; s.others = NONE;
		CHECK(apply(sh, f, s, false, "daemon", e));
		Rights g;
		CHECK(load(sh, f, g, e) && g.entries.size() == 2 && g.others == NONE);
		sh({ "sh", "-c", "cd '" + f + "'; mkdir u; echo x > u/d.txt; echo x > p; chmod 700 p" }, o);
		s.entries[0].name = "mail";
		CHECK(apply(sh, f, s, true, "daemon", e));
		CHECK(load(sh, f + "/u", g, e) && g.entries.size() == 2);
		sh({ "getfacl", "-pcE", f + "/u/d.txt" }, o);
		CHECK(o.find("group:mail:rw-") != std::string::npos && o.find("daemon") == std::string::npos && o.find("user::rw-") != std::string::npos);
		sh({ "getfacl", "-pcE", f + "/p" }, o);
		CHECK(o.find("group:mail:rwx") != std::string::npos);
		// "Alle anderen" muss auch in der Hauptgruppe ankommen, sonst sperrt g:: sie aus
		s.others = CHANGE;
		CHECK(apply(sh, f, s, true, "daemon", e) && load(sh, f + "/u", g, e) && g.entries.size() == 2 && g.others == CHANGE);
		sh({ "stat", "-c", "%G", f + "/p" }, o);
		CHECK(o == "daemon\n");
		std::vector<std::string> done;
		sh({ "mkdir", f + "/Nobody", f + "/fremd" }, o);
		CHECK(fixOwners(sh, f, { "X\\niemand", "nobody" }, done, e) && done.size() == 1 && done[0] == "Nobody");
		sh({ "stat", "-c", "%U %a", f + "/Nobody", f + "/fremd" }, o);
		CHECK(o == "nobody 700\nroot 777\n");
		s.entries[0].name = "gibtesnicht";
		CHECK(!apply(sh, f, s, false, "daemon", e) && e.find("gibtesnicht") != std::string::npos);
		CHECK(applyHomes(sh, d + "/h", "daemon", e));
		sh({ "stat", "-c", "%a %G", d + "/h" }, o);
		CHECK(o == "1770 daemon\n");
		sh({ "rm", "-rf", d }, o);
	}
	if (!bad) printf("rights: alles in Ordnung\n");
	return bad != 0;
}
