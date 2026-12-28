// Test gegen ein installiertes rspamd (als root; ändert /etc/rspamd/local.d und Postfix)
#include "spamcore.h"
#include <cstdio>
static int run(const std::vector<std::string>& a, std::string& out) {
	std::string c;
	for (auto& x : a) { c += "'"; for (char ch : x) if (ch == '\'') c += "'\\''"; else c += ch; c += "' "; }
	FILE* f = popen((c + "2>&1").c_str(), "r"); char b[4096]; size_t n;
	while ((n = fread(b, 1, sizeof(b), f)) > 0) out.append(b, n);
	return WEXITSTATUS(pclose(f));
}
static int bad = 0;
static void ok(bool b, const std::string& t) { printf("%s %s\n", b ? "ok    " : "FEHLER", t.c_str()); bad += !b; }
int main(int argc, char** argv) {
	std::string e;
	const std::string dom = argc > 1 ? argv[1] : "example.org";
	spamcore::Config c = spamcore::load(run);
	c.on = true; c.gateway = 5; c.store = 5; c.action = spamcore::ACT_REJECT;
	ok(!spamcore::save(run, c, e), "Schwellen vertauscht: " + e);
	c.gateway = 9; e.clear();
	ok(spamcore::save(run, c, e), "einschalten " + e);
	auto c2 = spamcore::load(run);
	ok(c2.on && c2.gateway == 9 && c2.store == 5 && c2.action == spamcore::ACT_REJECT, "zurücklesen");
	ok(!spamcore::createKey(run, "../x", e), "ungültige Domäne"); e.clear();
	ok(spamcore::createKey(run, dom, e) && spamcore::createKey(run, "zwei." + dom, e), "Schlüssel " + e);
	ok(spamcore::applyMilter(run, e), "Milter " + e);
	auto k = spamcore::keys(run, { dom, "ohne.example" });
	ok(k.size() == 2 && !k[0].selector.empty() && k[0].record.size() > 380 && k[1].selector.empty(), k[0].name() + " TXT " + k[0].record.substr(0, 40));
	ok(spamcore::removeKey(run, "zwei." + dom, e) && spamcore::keys(run, { "zwei." + dom })[0].selector.empty() && !spamcore::keys(run, { dom })[0].selector.empty(), "nur eine Domäne entfernen " + e);
	printf("%d Fehler\n", bad);
	return bad;
}
