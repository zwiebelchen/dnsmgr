#include "ftpcore.h"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
using namespace ftp;
static int n = 0, bad = 0;
#define CHECK(c) do { n++; if (!(c)) { bad++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)
#define HAS(t, s) CHECK((t).find(s) != std::string::npos)
int main(int argc, char** argv) {
	if (argc > 1) { std::ifstream f(argv[1]); std::cout << proftpd(parse(std::string(std::istreambuf_iterator<char>(f), {})), false); return 0; }
	Config c;
	Site s;
	s.id = 1; s.name = "Standard-FTP-Site"; s.root = "/srv/ftp"; s.welcome = "Hallo\nWelt 100%"; s.ips = { "10.0.0.0/8" };
	s.vdirs.push_back({ "/daten", "/srv/daten", true, true });
	CHECK(check(s).empty());
	c.sites = { s };
	c.replaceMain = true;
	const Config d = parse(format(c));
	CHECK(format(d) == format(c) && d.sites[0].welcome == s.welcome && d.sites[0].vdirs[0].write && d.replaceMain);
	std::string t = proftpd(c, false);
	HAS(t, "<VirtualHost 0.0.0.0>"); HAS(t, "Order allow,deny"); HAS(t, "Deny from 10.0.0.0/8"); HAS(t, "VRootAlias \"/srv/daten\" \"~/daten\""); HAS(t, "mod_vroot.c");
	CHECK(t.find("mod_tls") == std::string::npos);
	CHECK(messages(c).size() == 1 && messages(c)[0].second == "Hallo\nWelt 100%\n");
	c.sites[0].enabled = false;
	CHECK(proftpd(c, false).find("VirtualHost") == std::string::npos);
	c.sites[0].enabled = true; c.sites[0].isolation = Site::USERS; c.sites[0].sftpPort = 2222; c.sites[0].tls = Site::REQUIRE;
	t = proftpd(c, true);
	HAS(t, "/srv/ftp/LocalUser/%u"); HAS(t, "/srv/ftp/LocalUser/Public"); HAS(t, "SFTPEngine on"); HAS(t, "TLSRequired on"); HAS(t, "0.0.0.0 ::");
	Site x = s;
	x.name = ""; CHECK(!check(x).empty()); x = s;
	x.root = "/"; CHECK(!check(x).empty()); x.root = "/srv/../etc"; CHECK(!check(x).empty()); x.root = "srv"; CHECK(!check(x).empty()); x.root = "/a\"b"; CHECK(!check(x).empty()); x = s;
	x.port = 0; CHECK(!check(x).empty()); x = s;
	x.sftpPort = 21; CHECK(!check(x).empty()); x = s;
	x.banner = "a\nPort 1"; CHECK(!check(x).empty()); x = s;
	x.external = "a b"; CHECK(!check(x).empty()); x = s;
	x.vdirs.push_back(x.vdirs[0]); CHECK(!check(x).empty()); x = s;
	x.vdirs[0].alias = "/a/b"; CHECK(!check(x).empty());
	x = s; x.id = 2; CHECK(clash(c, x)); x.port = 2121; CHECK(!clash(c, x)); x.sftpPort = 2222; CHECK(clash(c, x));
	CHECK(nextId(c) == 2);
	CHECK(mainPort("ServerName x\nPort 21\n<VirtualHost a>\nPort 99\n</VirtualHost>\n") == 21 && mainPort("Port 0\n") == 0);
	const std::string j = "{ \"server\": { \"pid\": 5 }, \"connections\": [ { \"pid\": 20, \"remote_address\": \"1.2.3.4\", \"local_address\": \"9.9.9.9\", \"local_port\": 21, \"user\": \"A\\\\b\", \"connected_since_ms\": 5000 }, { \"pid\": 21, \"local_port\": 2121 } ] }";
	auto w = sessions(j, s);
	CHECK(w.size() == 1 && w[0].pid == 20 && w[0].user == "A\\b" && w[0].from == "1.2.3.4" && w[0].since == 5);
	printf("ftpcore: %d Prüfungen, %d Fehler\n", n, bad);
	return bad;
}
