// Test für excore gegen ein echtes Samba-AD, Postfix und Dovecot (als root):
//   g++ -std=c++17 test_excore.cpp excore.cpp imcore.cpp -o test_excore && ./test_excore
// Ohne Domänencontroller laufen nur die reinen Tests.
#include "excore.h"
#include <cassert>
#include <fstream>
#include <iostream>
#include <sstream>
#include <unistd.h>
#include <sys/wait.h>

static int run(const std::vector<std::string>& args, std::string& out) {
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back((char*)a.c_str());
	argv.push_back(nullptr);
	int fd[2]; if (pipe(fd)) return -1;
	pid_t pid = fork();
	if (pid == 0) { dup2(fd[1], 1); dup2(fd[1], 2); close(fd[0]); close(fd[1]); execvp(argv[0], argv.data()); _exit(127); }
	close(fd[1]);
	char buf[4096]; ssize_t n;
	while ((n = read(fd[0], buf, sizeof(buf))) > 0) out.append(buf, n);
	close(fd[0]);
	int st = 0; waitpid(pid, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

int main() {
	using namespace exch;
	// Richtlinien
	std::vector<Policy> pols = { defaultPolicy("test.lan") };
	Policy vertrieb; vertrieb.name = "Vertrieb"; vertrieb.group = "Vertrieb";
	vertrieb.addresses.push_back({ "SMTP", "%g.%s@vertrieb.test.lan", true });
	pols.push_back(vertrieb);
	std::string text = renderPolicies(pols);
	auto back = parsePolicies(text);
	assert(back.size() == 2 && back[0].name == "Vertrieb" && back[1].isDefault());
	assert(back[0].group == "Vertrieb" && back[0].addresses[0].primary);
	UserFields u{ "anna", "Anna", "Müller", "Anna Müller" };
	auto px = applyPolicy(back[1], u, { "smtp:anna.alt@test.lan" });
	assert(primarySmtp(px) == "anna@test.lan" && px.size() == 2);
	assert(policyFor(back, { "CN=Vertrieb,CN=Users,DC=test,DC=lan" }) == &back[0]);
	assert(policyFor(back, {})->isDefault());
	assert(excore::timeValue("5d", 'd') == 5 && excore::timeValue("300s", 'm') == 5 && excore::timeValue("4h", 'h') == 4);
	{
		// Dovecot 2.4: passdb ldap braucht einen Filter ("No passdb_ldap_filter given")
		AdInfo t; t.isDC = true; t.realm = "TEST.LAN"; t.baseDN = "DC=test,DC=lan";
		excore::MailConfig mc; mc.mailDomain = "test.lan";
		std::string d24 = excore::renderDovecot(mc, t, 24, "1000");
		assert(d24.find("ldap_filter = (&(objectClass=user)(sAMAccountName=%{user|username}))") != std::string::npos);
	}
	std::cout << "reine Tests: OK\n";

	std::string conf;
	{ std::ifstream in("/etc/samba/smb.conf"); std::stringstream ss; ss << in.rdbuf(); conf = ss.str(); }
	AdInfo ad = detectAd(conf);
	if (!ad.isDC || geteuid() != 0) { std::cout << "kein DC oder kein root -- Integrationstest übersprungen\n"; return 0; }

	excore::Paths p;
	p.services = false;
	excore::MailConfig cfg;
	cfg.mailDomain = ad.dnsDomain;
	std::string log, err;
	bool ok = excore::setup(run, cfg, ad, "", log, err, p);
	std::cout << log;
	if (!ok) std::cout << "FEHLER: " << err << "\n";
	assert(ok);
	assert(excore::isSetUp(run, p));
	std::cout << "Einrichten: OK\n";

	// Postfach für lars (wie in dsadmin: eine SMTP-Adresse eintragen)
	auto recs = ldapiSearch(run, ad.baseDN, "(sAMAccountName=lars)", { "dn" });
	if (recs.empty()) { std::cout << "Testbenutzer lars fehlt -- Rest übersprungen\n"; return 0; }
	std::string dn = first(recs[0], "dn"), out;
	{
		std::ofstream f("/tmp/t.ldif");
		f << "dn: " << dn << "\nchangetype: modify\nreplace: proxyAddresses\nproxyAddresses: smtp:lars.alt@" << ad.dnsDomain << "\n";
	}
	assert(run({ "ldbmodify", "-H", samLdb(), "/tmp/t.ldif" }, out) == 0);
	excore::RusResult rr;
	assert(excore::runRus(run, ad, rr, err, p) || (std::cout << err << "\n", false));
	for (auto& l : rr.log) std::cout << "  " << l << "\n";
	assert(rr.mailboxes >= 1 && rr.updated >= 1);
	auto r2 = ldapiSearch(run, ad.baseDN, "(sAMAccountName=lars)", { "proxyAddresses", "mail" });
	assert(primarySmtp(all(r2[0], "proxyAddresses")) == "lars@" + ad.dnsDomain);
	assert(first(r2[0], "mail") == "lars@" + ad.dnsDomain);
	auto mb = excore::listMailboxes(run, ad, p);
	assert(!mb.empty());
	// Zweiter Lauf ändert nichts mehr
	excore::RusResult rr2;
	assert(excore::runRus(run, ad, rr2, err, p) && rr2.updated == 0 && !rr2.tablesChanged);
	std::cout << "Empfängeraktualisierungsdienst: OK\n";
	return 0;
}
