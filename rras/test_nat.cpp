// g++ -std=c++17 -o /tmp/t test_nat.cpp && /tmp/t       (mit --nft: Regeln ausgeben)
#include "natcore.h"
#include <cstring>
static int n = 0, bad = 0;
#define CHECK(x) do { n++; if (!(x)) { bad++; printf("FEHLER Zeile %d: %s\n", __LINE__, #x); } } while (0)
using namespace nat;
int main(int argc, char** argv) {
	Config c = parse("# x\niface|wan|public|1\niface|lan|private|0\nport|wan|1|tcp|80|10.0.1.2|8080|Webserver\nport|wan|1|tcp|2222|||SSH\nport|wan|1|udp|5000-5002|10.0.1.2||Bereich\nport|wan|0|tcp|81|10.0.1.2|8080|aus\n");
	if (argc > 1 && !strcmp(argv[1], "--pool-nft")) {
		c.ifaces[0].poolFirst = "203.0.113.10"; c.ifaces[0].poolLast = "203.0.113.12";
		c.ports[0].publicAddress = "203.0.113.10"; c.ports[0].hairpin = true;
		fputs(nft(c, {}).c_str(), stdout); return 0;
	}
	if (argc > 1 && !strcmp(argv[1], "--nft")) { if (argc > 2) c.ifaces[0].firewall = false; fputs(nft(c, { "udp 51820", "esp" }).c_str(), stdout); return 0; }
	CHECK(c.ifaces.size() == 2 && c.ports.size() == 4 && c.active() && c.ifaces[0].guarded() && !c.ports[3].on);
	CHECK(save(parse(save(c))) == save(c));
	Port p; p.iface = "wan"; p.port = "80"; CHECK(problem(c, p).find("Webserver") != std::string::npos); CHECK(problem(c, c.ports[0], 0).empty());
	p.port = "5001"; CHECK(problem(c, p).empty()); p.proto = "udp"; CHECK(!problem(c, p).empty()); p.proto = "tcp";
	for (const char* x : { "", "0", "70000", "a", "5-1", "80,81", "80x", "-5" }) { p.port = x; CHECK(!problem(c, p).empty()); }
	p.port = "9000-9010"; p.target = "10.0.1.5"; CHECK(problem(c, p).empty()); p.targetPort = "1"; CHECK(!problem(c, p).empty());
	p.port = "9000"; CHECK(problem(c, p).empty()); p.target = "server"; CHECK(!problem(c, p).empty()); p.target = ""; CHECK(!problem(c, p).empty());
	const std::string r = nft(c, { "udp 51820" });
	CHECK(r.find("dnat ip to 10.0.1.2:8080") != std::string::npos && r.find("dport 81 ") == std::string::npos && r.find("dport 2222 accept") != std::string::npos);
	Config pool = c;
	pool.ifaces[0].poolFirst = "203.0.113.10"; pool.ifaces[0].poolLast = "203.0.113.12";
	pool.ports[0].publicAddress = "203.0.113.10"; pool.ports[0].hairpin = true;
	CHECK(configProblem(pool).empty());
	CHECK(save(parse(save(pool))) == save(pool));
	auto rp = nft(pool, {});
	CHECK(rp.find("snat ip to 203.0.113.10-203.0.113.12") != std::string::npos);
	CHECK(rp.find("iifname \"wan\" ip daddr 203.0.113.10 tcp dport 80 dnat ip to 10.0.1.2:8080") != std::string::npos);
	CHECK(rp.find("iifname { \"lan\" } ip daddr 203.0.113.10 tcp dport 80 dnat") != std::string::npos);
	CHECK(rp.find("ct original ip daddr 203.0.113.10 ct original proto-dst 80 masquerade") != std::string::npos);
	CHECK(r.find("ct original") == std::string::npos && r.find("masquerade") != std::string::npos);
	Port second = pool.ports[0]; second.publicAddress = "203.0.113.11";
	CHECK(problem(pool, second).empty());
	second.publicAddress.clear(); second.hairpin = false; CHECK(!problem(pool, second).empty());
	pool.ports[0].publicAddress.clear(); CHECK(!configProblem(pool).empty());
	pool.ports[0].publicAddress = "203.0.113.10"; pool.ifaces[0].poolLast = "203.0.113.9";
	CHECK(!configProblem(pool).empty());
	pool.ifaces[0].poolLast = "203.0.113.12"; pool.remove("lan"); CHECK(!configProblem(pool).empty());
	CHECK(!usablePublic("127.0.0.1") && !usablePublic("169.254.1.2") && !usablePublic("1.2.3.999"));
	int aa, bb; CHECK(!range("99999999999999999999", aa, bb)); // bounded input
	Config e; e.ifaces.push_back({ "lan", PRIVATE, false }); CHECK(nft(e, {}).find("chain") == std::string::npos);
	c.remove("wan"); CHECK(c.ports.empty() && c.ifaces.size() == 1 && !c.active());
	CHECK(blockedBy("table ip filter {\n\tchain FORWARD {\n\t\ttype filter hook forward priority filter; policy drop;\n") == "ip filter");
	CHECK(blockedBy("table inet ice2k_nat {\n\tchain f {\n\t\ttype filter hook forward priority 0; policy accept;\n").empty());
	auto m = mappings("tcp      6 431999 ESTABLISHED src=10.0.1.2 dst=1.1.1.1 sport=4000 dport=443 src=1.1.1.1 dst=203.0.113.5 sport=443 dport=4001 [ASSURED] mark=0 use=1\n"
		"tcp 6 3 TIME_WAIT src=9.9.9.9 dst=203.0.113.5 sport=5 dport=80 src=10.0.1.2 dst=9.9.9.9 sport=8080 dport=5 [ASSURED]\n"
		"udp 17 3 src=10.0.1.2 dst=10.0.1.1 sport=5 dport=53 src=10.0.1.1 dst=10.0.1.2 sport=53 dport=5\n");
	CHECK(m.size() == 2 && m[0].direction == "Ausgehend" && m[0].outsidePort == "4001" && m[0].state == "ESTABLISHED" && m[1].direction == "Eingehend" && m[1].insidePort == "8080" && m[1].remote == "9.9.9.9");
	auto hair = mappings("tcp 6 90 ESTABLISHED src=10.0.1.3 dst=203.0.113.10 sport=4000 dport=80 src=10.0.1.2 dst=10.0.1.1 sport=8080 dport=4000 [ASSURED]\n");
	CHECK(hair.size() == 1 && hair[0].direction == "Hairpin / doppelt" && hair[0].insidePort == "8080");
	pool = c; pool.ifaces[0].poolFirst = "169.253.1.1"; pool.ifaces[0].poolLast = "169.255.1.1";
	CHECK(!configProblem(pool).empty());
	printf("nat: %d Prüfungen, %d Fehler\n", n, bad);
	return bad != 0;
}
