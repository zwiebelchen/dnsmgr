// g++ -std=c++17 -Wall test_remote.cpp -o /tmp/test_remote && /tmp/test_remote [ziel [sudo-kennwort]]
// Ohne Ziel nur die reinen Funktionen und der lokale Betrieb.
#include "remote.h"
static int n = 0, bad = 0;
#define CHECK(c) do { n++; if (!(c)) { bad++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)
static bool good(const char* s, const char* u, const char* h, int p) { remote::Target t; std::string e; return remote::parse(s, t, e) && t.user == u && t.host == h && t.port == p; }
static bool wrong(const char* s) { remote::Target t; std::string e; return !remote::parse(s, t, e) && !e.empty(); }
static void files() {
	std::string t;
	CHECK(remote::readFile("/etc/passwd", t) && t.find("root:") == 0);
	CHECK(!remote::readFile("/gibt es nicht", t));
	CHECK(remote::exists("/etc/passwd") && !remote::exists("/gibtsnicht") && remote::isDir("/etc") && !remote::isDir("/etc/passwd"));
	remote::ifstream in("/etc/passwd"); std::string l; CHECK((bool)std::getline(in, l) && l.find("root:") == 0);
	remote::ifstream no("/gibtsnicht"); CHECK(!no && !no.is_open());
	std::vector<remote::Entry> v; CHECK(remote::list("/etc", v) && std::any_of(v.begin(), v.end(), [](const remote::Entry& e) { return e.name == "passwd" && !e.dir; }));
	CHECK(remote::mtime("/etc/passwd") > 1000000);
	std::string o; CHECK(remote::run({ "printf", "%s|", "a b", "c'd", "$HOME", "x\ny", "" }, o) == 0 && o == "a b|c'd|$HOME|x\ny||");
	o.clear(); CHECK(remote::run({ "sh", "-c", "exit 7" }, o) == 7);
	const std::string big(3000000, 'x'); o.clear(); CHECK(remote::run({ "cat" }, o, NULL, false, &big) == 0 && o == big);
}
int main(int argc, char** argv) {
	CHECK(good("srv", "", "srv", 0)); CHECK(good("a@srv:2200", "a", "srv", 2200)); CHECK(good("fd00::1", "", "fd00::1", 0)); CHECK(good("[fd00::1]:22", "", "fd00::1", 22)); CHECK(good("DOM\\a@srv", "DOM\\a", "srv", 0)); CHECK(good("a@b.de@srv", "a@b.de", "srv", 0));
	for (const char* s : { "", "-oProxyCommand=x", "a@-x", "-a@x", "srv:", "srv:0", "srv:99999", "srv:2x", "a b", "srv;id", "$(id)", "[fd00::1", "@srv" }) CHECK(wrong(s));
	CHECK(remote::quote("a'b") == "'a'\\''b'");
	CHECK(remote::remoteCommand({ "id" }, remote::SUDO_PASSWORD, true).find("sudo -k -S -p '' env") == 0);
	files();
	if (argc > 1) {
		std::string e;
		if (!remote::connect(argv[1], "/bin/false", nullptr, e)) { printf("Verbindung: %s\n", e.c_str()); return 1; }
		printf("verbunden mit %s (%s), root: %d\n", remote::state().host.c_str(), remote::state().system.c_str(), remote::state().root);
		files();
		if (remote::state().root == remote::SUDO_PASSWORD && argc > 2) {
			remote::setPassword("falsch"); CHECK(!remote::sudoWorks());
			remote::setPassword(argv[2]); CHECK(remote::sudoWorks());
		}
		std::string o; CHECK(remote::run({ "i2ksudo", "id", "-u" }, o) == 0 && o == "0\n");
		// Das Kennwort darf nie in der Eingabe des Befehls ankommen
		const std::string in = "Eingabe\n"; o.clear(); CHECK(remote::run({ "i2ksudo", "cat" }, o, NULL, false, &in) == 0 && o == in);
		o.clear(); CHECK(remote::run({ "i2ksudo", "cat" }, o) == 0 && o.empty());
		char d[] = "/tmp/ice2k-t.XXXXXX"; CHECK(mkdtemp(d)); std::ofstream(std::string(d) + "/a b") << "x"; std::string t;
		remote::push(d, e); CHECK(remote::readFile(std::string(d) + "/a b", t) && t == "x"); CHECK(!remote::push(d, e));
		o.clear(); remote::run({ "rm", "-rf", d }, o);
	}
	printf("remote: %d Prüfungen, %d Fehler\n", n, bad);
	return bad;
}
