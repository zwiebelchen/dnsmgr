// Test für setupcore (exsetup) gegen ein echtes Samba-AD (als root):
//   g++ -std=c++17 test_setupcore.cpp setupcore.cpp excore.cpp imcore.cpp -o test_setupcore && ./test_setupcore
// Ohne Domänencontroller laufen nur die reinen Tests. Achtung: legt im AD
// die Organisation "Testorg" an, falls noch keine vorhanden ist.
#include "setupcore.h"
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
	std::string why;
	assert(exsetup::validOrgName("Firma GmbH", why));
	assert(exsetup::validOrgName("Müller & Söhne", why) == false);   // & ist nicht erlaubt
	assert(exsetup::validOrgName("Müller und Söhne", why));
	assert(!exsetup::validOrgName("", why) && !exsetup::validOrgName("a,b", why));
	assert(!exsetup::validOrgName(std::string(65, 'x'), why));
	assert(exsetup::serversDN("CN=X,CN=Microsoft Exchange") ==
	       "CN=Servers,CN=Erste administrative Gruppe,CN=Administrative Groups,CN=X,CN=Microsoft Exchange");
	exch::AdInfo t; t.baseDN = "DC=test,DC=lan";
	assert(exsetup::exchangeDN(t) == "CN=Microsoft Exchange,CN=Services,CN=Configuration,DC=test,DC=lan");
	std::cout << "reine Tests: OK\n";

	std::string conf;
	{ std::ifstream in("/etc/samba/smb.conf"); std::stringstream ss; ss << in.rdbuf(); conf = ss.str(); }
	exch::AdInfo ad = exch::detectAd(conf);
	if (!ad.isDC || geteuid() != 0) { std::cout << "kein DC oder kein root -- Integrationstest übersprungen\n"; return 0; }

	std::string host = "EXTEST";
	exsetup::OrgState st = exsetup::readState(run, ad, host);
	std::string org = st.forestPrepped ? st.orgName : "Testorg Ä";
	std::string log, err;
	bool ok = exsetup::forestPrep(run, ad, org, ad.netbios + "\\Administrator", log, err);
	std::cout << log; if (!ok) std::cout << "FEHLER: " << err << "\n";
	assert(ok);
	// Zweiter Lauf: nichts Neues, andere Organisation abgelehnt
	log.clear();
	assert(exsetup::forestPrep(run, ad, org, "", log, err) && log.find("Angelegt") == std::string::npos);
	assert(!exsetup::forestPrep(run, ad, "Andere", "", log, err));
	assert(!exsetup::forestPrep(run, ad, org + "x", "gibtsnicht", log, err));
	st = exsetup::readState(run, ad, host);
	assert(st.forestPrepped && st.orgName == org);
	assert(st.adminAccount == ad.netbios + "\\Administrator");
	std::cout << "ForestPrep: OK (" << st.orgDN << ")\n";

	log.clear();
	ok = exsetup::domainPrep(run, ad, log, err);
	std::cout << log; if (!ok) std::cout << "FEHLER: " << err << "\n";
	assert(ok && exsetup::readState(run, ad, host).domainPrepped);
	assert(exsetup::domainPrep(run, ad, log, err));
	std::cout << "DomainPrep: OK\n";

	log.clear();
	ok = exsetup::registerServer(run, ad, host, log, err);
	std::cout << log; if (!ok) std::cout << "FEHLER: " << err << "\n";
	assert(ok && exsetup::readState(run, ad, host).serverRegistered);
	std::cout << "Server eintragen: OK\n";

	exsetup::Plan pl;
	pl.server = true;
	pl.install[exsetup::C_IM] = true;
	auto steps = exsetup::buildSteps(run, ad, host, pl);
	assert(steps.size() == 3);
	return 0;
}
