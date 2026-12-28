// Unit-Test für imcore gegen ein echtes Prosody in einem Testverzeichnis:
//   g++ -std=c++17 test_imcore.cpp imcore.cpp -o test_imcore && ./test_imcore
// Ohne Prosody laufen nur die reinen Tests (Rendern, Parsen, Kodierung).
#include "imcore.h"
#include <cassert>
#include <cstdio>
#include <iostream>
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
	using namespace imcore;
	assert(validDomain("win2k-server.zwiebelchen.org"));
	assert(!validDomain("Win2k.org") && !validDomain("a..b") && !validDomain("x;rm"));
	assert(encodeStoreName("win2k-server.example.org") == "win2k%2dserver%2eexample%2eorg");
	{	// Zertifikat ohne eigene Zertifizierungsstelle: nicht selbstsigniert
		// (das lehnt Pidgin ab), gegen <name>.ca prüfbar, Schlüssel passt.
		std::string dir = "/tmp/ice2k-imcert-test-" + std::to_string(getpid()), src, e, o;
		assert(issueCertificate(run, dir + "/keine-ca", { "firma.example", "*.firma.example" },
		                        dir + "/c.crt", dir + "/c.key", "", src, e) || (std::cout << e << "\n", false));
		auto sh = [&](const std::string& c) { std::string x; return run({ "sh", "-c", "cd " + dir + " && " + c }, x) == 0; };
		assert(sh("openssl verify -CAfile c.ca -purpose sslserver -verify_hostname srv1.firma.example c.crt"));
		assert(!sh("openssl verify -CAfile c.crt c.crt"));
		assert(sh("test \"$(openssl x509 -in c.crt -noout -subject | sed 's/^[a-z]*=//')\" != \"$(openssl x509 -in c.crt -noout -issuer | sed 's/^[a-z]*=//')\""));
		assert(sh("test \"$(openssl x509 -in c.crt -noout -pubkey)\" = \"$(openssl pkey -in c.key -pubout)\""));
		assert(sh("test \"$(ls | tr '\\n' ' ')\" = 'c.ca c.crt c.key '"));	// Schlüssel der Stelle ist weg
		sh("rm -f c.ca c.crt c.key"); rmdir(dir.c_str());
		std::cout << "Zertifikat: OK\n";
	}
	assert(decodeStoreName("lars%2ew") == "lars.w");

	VirtualServer vs;
	vs.domain = "im.example.org"; vs.displayName = "Lars Messaging Server"; vs.home = false; vs.web = true; vs.enabled = false;
	std::string text = renderConfig(vs);
	VirtualServer back;
	assert(parseConfig(text, back));
	assert(back.domain == vs.domain && back.displayName == vs.displayName);
	assert(!back.home && back.web && !back.enabled && back.managed);
	std::cout << text;
	// MSN Messenger (mod_msnp) nur bei Stammserver
	VirtualServer m;
	m.domain = "im.example.org"; m.msn = true; m.web = true;
	std::string mt = renderConfig(m);
	assert(mt.find("modules_enabled = { \"bosh\"; \"websocket\"; \"msnp\"; }") != std::string::npos);
	VirtualServer mb;
	assert(parseConfig(mt, mb) && mb.msn && mb.web);
	m.web = false; mt = renderConfig(m);
	assert(mt.find("modules_enabled = { \"msnp\"; }") != std::string::npos);
	m.home = false; mt = renderConfig(m);
	assert(mt.find("msnp") == std::string::npos);
	std::cout << "reine Tests: OK\n";

	std::string out;
	if (run({ "sh", "-c", "command -v prosodyctl" }, out) != 0 || geteuid() != 0) {
		std::cout << "prosodyctl fehlt oder kein root -- Integrationstest übersprungen\n";
		return 0;
	}
	Paths p;
	p.reloadService = false;
	VirtualServer s;
	s.domain = "ice2k-test.example.org"; s.displayName = "Testserver";
	std::string err;
	bool ok = saveServer(run, p, s, err);
	if (!ok) std::cout << err << "\n";
	assert(ok);
	auto list = listServers(run, p);
	bool found = false;
	for (auto& v : list) { std::cout << "  " << v.domain << " [" << v.displayName << "] " << (v.managed ? "ice2k" : "fremd") << "\n"; if (v.domain == s.domain && v.managed) found = true; }
	assert(found);
	assert(addAccount(run, "lars", s.domain, "Geheim123", err) || (std::cout << err << "\n", false));
	auto acc = listAccounts(run, p, s.domain);
	assert(acc.size() == 1 && acc[0].jid == "lars@" + s.domain);
	assert(setPassword(run, "lars", s.domain, "Anders456", err) || (std::cout << err << "\n", false));
	// Messenger-Kennwörter
	p.msnPasswordFile = "/tmp/ice2k-test-msnp.passwd";
	unlink(p.msnPasswordFile.c_str());
	assert(setMsnPassword(run, p, "Lars@" + s.domain, "Geheim:123", err) || (std::cout << err << "\n", false));
	assert(setMsnPassword(run, p, "anna@" + s.domain, "x", err));
	assert(setMsnPassword(run, p, "lars@" + s.domain, "Neu:456", err));
	assert(!setMsnPassword(run, p, "lars@" + s.domain, "a\nb", err));
	auto ma = msnAccounts(run, p);
	assert(ma.size() == 2 && ma[0] == "lars@" + s.domain);
	{ std::string f; run({ "cat", p.msnPasswordFile }, f); assert(f.find("lars@" + s.domain + ":Neu:456\n") != std::string::npos); }
	assert(removeMsnPasswords(run, p, "lars@" + s.domain, err) && msnAccounts(run, p).size() == 1);
	assert(removeMsnPasswords(run, p, s.domain, err) && msnAccounts(run, p).empty());
	unlink(p.msnPasswordFile.c_str());
	assert(deleteAccount(run, "lars", s.domain, err) || (std::cout << err << "\n", false));
	assert(listAccounts(run, p, s.domain).empty());
	assert(deleteServer(run, p, list[0].domain == s.domain ? list[0] : s, true, err));
	std::cout << "Integrationstest: OK\n";
	return 0;
}
