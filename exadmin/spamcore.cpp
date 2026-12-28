#include "spamcore.h"
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <set>

namespace spamcore {

using exch::lines;
using exch::trim;
using exch::lower;

static const char* const MILTER = "inet:127.0.0.1:11332";
static const char* const HEAD = "# Vom Exchange System-Manager (ice2k) erzeugt; wird beim Speichern neu geschrieben.\n";
static const char* const ACTIONS[] = { "keine", "ablehnen", "loeschen", "archivieren" };

static std::string readFile(const Runner& root, const std::string& f) { std::string o; return root({ "cat", f }, o) == 0 ? o : ""; }
static bool run(const Runner& root, const char* script, std::vector<std::string> args, std::string& out) {
	std::vector<std::string> a = { "sh", "-c", script, "sh" };
	a.insert(a.end(), args.begin(), args.end());
	out.clear();
	return root(a, out) == 0;
}
static bool writeFile(const Runner& root, const std::string& f, const std::string& text, std::string& error) {
	std::string out;
	if (run(root, "set -e; mkdir -p \"$(dirname \"$1\")\"; t=$(mktemp \"$1.XXXXXX\"); printf '%s' \"$2\" > \"$t\"; chmod 644 \"$t\"; mv \"$t\" \"$1\"", { f, text }, out)) return true;
	error = f + " konnte nicht geschrieben werden:\n" + trim(out);
	return false;
}
static bool validDomain(const std::string& d) { return exch::validSmtp("x@" + d) && d.find('/') == std::string::npos; }

// rspamd: ab 6 Punkten gilt eine Nachricht als wahrscheinlich Spam, ab 15 als sicher
double score(int scl) {
	static const double t[] = { 2, 3, 4, 5, 6, 8, 10, 12, 15 };
	return t[std::max(1, std::min(9, scl)) - 1];
}

bool installed(const Runner& root) { std::string o; return run(root, "command -v rspamd >/dev/null || test -x /usr/bin/rspamd", {}, o); }

Config load(const Runner& root) {
	Config c;
	for (auto& l : lines(readFile(root, exch::confFile()))) {
		const size_t e = l.find('=');
		if (e == std::string::npos) continue;
		const std::string k = trim(l.substr(0, e)), v = trim(l.substr(e + 1));
		if (k == "spam") c.on = v == "1";
		else if (k == "spam_gateway") c.gateway = std::max(1, std::min(9, atoi(v.c_str())));
		else if (k == "spam_store") c.store = std::max(1, std::min(9, atoi(v.c_str())));
		else if (k == "spam_action") for (int i = 0; i < 4; i++) if (v == ACTIONS[i]) c.action = (Action)i;
	}
	return c;
}

static bool saveKeys(const Runner& root, const Config& c, std::string& error) {
	std::string out;
	for (auto& l : lines(readFile(root, exch::confFile()))) if (l.compare(0, 4, "spam") != 0) out += l + "\n";
	out += std::string("spam=") + (c.on ? "1" : "0") + "\nspam_gateway=" + std::to_string(c.gateway) + "\nspam_store=" + std::to_string(c.store) + "\nspam_action=" + ACTIONS[c.action] + "\n";
	return writeFile(root, exch::confFile(), out, error);
}

static bool restart(const Runner& root, const Paths& p, std::string& error) {
	std::string out;
	if (!run(root, "rspamadm configtest 2>&1", {}, out)) { error = "rspamd lehnt die Konfiguration ab:\n" + trim(out); return false; }
	if (!p.services) return true;
	root({ "systemctl", "enable", "rspamd" }, out);
	out.clear();
	if (root({ "systemctl", "restart", "rspamd" }, out) != 0) { error = "rspamd konnte nicht gestartet werden:\n" + trim(out); return false; }
	return true;
}

static std::string milterList(std::string now, bool on) {
	for (size_t i; (i = now.find(MILTER)) != std::string::npos;) now.erase(i, strlen(MILTER));
	std::string o;
	for (char& c : now) if (c == ',') c = ' ';
	std::istringstream in(now);
	for (std::string w; in >> w;) o += (o.empty() ? "" : " ") + w;
	return on ? (o.empty() ? "" : o + " ") + MILTER : o;
}

bool applyMilter(const Runner& root, std::string& error, const Paths& p, const excore::Paths& mp) {
	std::string out;
	const bool dkim = run(root, "ls \"$1\"/*.key >/dev/null 2>&1", { p.keyDir }, out), on = load(root).on || dkim;
	auto now = excore::postconfGet(root, { "smtpd_milters", "non_smtpd_milters", "milter_default_action" });
	std::map<std::string, std::string> set;
	for (auto k : { "smtpd_milters", "non_smtpd_milters" }) { const std::string v = milterList(now[k], on); if (v != now[k]) set[k] = v; }
	// Fällt rspamd aus, kommt die Post trotzdem an
	if (on && now["milter_default_action"] != "accept") set["milter_default_action"] = "accept";
	return excore::postconfSet(root, set, error, mp);
}

static bool writeBase(const Runner& root, const Config& c, std::string& error, const Paths& p) {
	const std::string d = p.rspamdDir + "/local.d/";
	char num[2][32];
	const bool act = c.on && c.action != ACT_NONE;
	snprintf(num[0], sizeof(num[0]), "%g", act ? score(c.gateway) : 10000.0);
	snprintf(num[1], sizeof(num[1]), "%g", c.on ? score(c.store) : 9999.0);
	// Ohne Redis bleibt Greylisting aus; das Original kannte es ebenfalls nicht
	if (!writeFile(root, d + "actions.conf", std::string(HEAD) + "reject = " + num[0] + ";\nadd_header = " + num[1] + ";\ngreylist = null;\nrewrite_subject = null;\n", error)) return false;
	if (!writeFile(root, d + "worker-proxy.inc", std::string(HEAD) + "bind_socket = \"127.0.0.1:11332\";\nmilter = yes;\ntimeout = 120s;\nupstream \"local\" {\n  default = yes;\n  self_scan = yes;\n}\n"
		"reject_message = \"Die Nachricht wurde als Spam eingestuft\";\ndiscard_on_reject = " + (act && c.action == ACT_DELETE ? "true" : "false") +
		";\nquarantine_on_reject = " + (act && c.action == ACT_ARCHIVE ? "true" : "false") + ";\n", error)) return false;
	return writeFile(root, d + "milter_headers.conf", std::string(HEAD) + "use = [\"x-spamd-bar\", \"x-spam-status\", \"authentication-results\"];\n", error);
}

bool save(const Runner& root, const Config& c, std::string& error, const Paths& p, const excore::Paths& mp) {
	if (!installed(root)) {
		if (!c.on) return saveKeys(root, c, error);
		error = "Der Inhaltsfilter braucht das Paket rspamd. Installieren Sie es zuerst.";
		return false;
	}
	if (c.on && c.action != ACT_NONE && c.gateway <= c.store) { error = "Die Bewertung für den Eingang muss höher sein als die für den Ordner Junk-E-Mail."; return false; }
	std::string out;
	if (!writeBase(root, c, error, p) || !restart(root, p, error)) return false;
	// Verschieben in "Junk-E-Mail": gilt für Postfächer ohne eigene Regeln; wer
	// Outlook Web Access benutzt, hat dieselbe Prüfung im eigenen Skript.
	const std::string script = p.dovecotDir + "/ice2k-junk.sieve", conf = p.dovecotDir + "/conf.d/98-ice2k-junk.conf";
	const int v = excore::dovecotVersion(root);
	if (c.on && v && run(root, "command -v sievec >/dev/null", {}, out)) {
		if (!writeFile(root, script, "# Exchange System-Manager (ice2k): vom Inhaltsfilter markierte Nachrichten\nrequire [\"fileinto\", \"mailbox\"];\n"
		                             "if header :is \"X-Spam\" \"Yes\" {\n  fileinto :create \"Junk-E-Mail\";\n}\n", error)) return false;
		if (!writeFile(root, conf, v >= 24 ? std::string(HEAD) + "sieve_script ice2k-junk {\n  type = default\n  name = ice2k-junk\n  driver = file\n  path = " + script + "\n}\n"
		                                   : std::string(HEAD) + "plugin {\n  sieve_default = " + script + "\n  sieve_default_name = ice2k-junk\n}\n", error)) return false;
		if (!run(root, "sievec \"$1\" && doveconf -n >/dev/null", { script }, out)) { std::string o2; run(root, "rm -f \"$1\"", { conf }, o2); error = "Dovecot lehnt die Regel für Junk-E-Mail ab:\n" + trim(out); return false; }
	} else run(root, "rm -f \"$1\" \"$2\" \"${2%.sieve}.svbin\"", { conf, script }, out);
	if (p.services && v) root({ "systemctl", "reload-or-restart", "dovecot" }, out);
	return saveKeys(root, c, error) && applyMilter(root, error, p, mp);
}

// ---------------------------------------------------------------------
std::vector<Key> keys(const Runner& root, const std::vector<std::string>& domains, const Paths& p) {
	std::vector<Key> v;
	std::string out;
	run(root, "for f in \"$1\"/*.key; do [ -f \"$f\" ] || continue; printf '%s ' \"$(basename \"$f\" .key)\"; openssl rsa -in \"$f\" -pubout -outform DER 2>/dev/null | openssl base64 -A; echo; done", { p.keyDir }, out);
	std::map<std::string, Key> have;
	for (auto& l : lines(out)) {
		const size_t s = l.find(' ');
		if (s == std::string::npos) continue;
		const std::string f = l.substr(0, s);
		// "<domäne>.<selektor>": der Selektor enthält keinen Punkt
		const size_t d = f.rfind('.');
		if (d == std::string::npos) continue;
		Key k;
		k.domain = f.substr(0, d); k.selector = f.substr(d + 1); k.record = "v=DKIM1; k=rsa; p=" + trim(l.substr(s + 1));
		have[k.domain] = k;
	}
	for (auto& d : domains) { auto it = have.find(lower(d)); if (it != have.end()) v.push_back(it->second); else { Key k; k.domain = lower(d); v.push_back(k); } }
	return v;
}

bool createKey(const Runner& root, const std::string& domain, std::string& error, const Paths& p) {
	const std::string d = lower(domain);
	if (!validDomain(d)) { error = "Der Domänenname ist ungültig."; return false; }
	if (!installed(root)) { error = "Für Signaturen wird das Paket rspamd gebraucht. Installieren Sie es zuerst."; return false; }
	std::string sel, out;
	root({ "date", "+ice2k%Y%m%d" }, sel);
	sel = trim(sel);
	// Der alte Schlüssel verschwindet erst, wenn der neue da ist
	if (!run(root, "set -e; umask 027; mkdir -p \"$1\"; t=$(mktemp \"$1/.neuXXXXXX\"); openssl genrsa -out \"$t\" 2048 2>/dev/null; [ -s \"$t\" ]; rm -f \"$1/$2\".*.key; mv \"$t\" \"$1/$2.$3.key\"; "
	               "if id _rspamd >/dev/null 2>&1; then chown -R _rspamd: \"$1\"; fi; chmod 750 \"$1\"; chmod 640 \"$1/$2.$3.key\"", { p.keyDir, d, sel }, out)) {
		error = "Der Schlüssel konnte nicht erzeugt werden:\n" + trim(out);
		return false;
	}
	std::string conf = std::string(HEAD) + "enabled = true;\nsign_authenticated = true;\nsign_local = true;\nuse_domain = \"header\";\nuse_esld = false;\nallow_hdrfrom_mismatch = false;\n"
		"allow_username_mismatch = true;\ntry_fallback = false;\ndomain {\n";
	std::string all;
	run(root, "ls \"$1\"", { p.keyDir }, all);
	for (auto& f : lines(all)) if (f.size() > 4 && f.compare(f.size() - 4, 4, ".key") == 0) {
		const std::string b = f.substr(0, f.size() - 4);
		const size_t s = b.rfind('.');
		if (s != std::string::npos) conf += "  \"" + b.substr(0, s) + "\" {\n    selector = \"" + b.substr(s + 1) + "\";\n    path = \"" + p.keyDir + "/" + f + "\";\n  }\n";
	}
	conf += "}\n";
	return writeBase(root, load(root), error, p) && writeFile(root, p.rspamdDir + "/local.d/dkim_signing.conf", conf, error) && restart(root, p, error);
}

bool removeKey(const Runner& root, const std::string& domain, std::string& error, const Paths& p) {
	const std::string d = lower(domain);
	std::string out;
	if (!validDomain(d)) { error = "Der Domänenname ist ungültig."; return false; }
	if (!run(root, "rm -f \"$1/$2\".*.key", { p.keyDir, d }, out)) { error = trim(out); return false; }
	// Abschnitt der Domäne aus der Konfiguration nehmen
	std::string conf, text = readFile(root, p.rspamdDir + "/local.d/dkim_signing.conf");
	bool skip = false;
	for (auto& l : lines(text)) { if (l == "  \"" + d + "\" {") skip = true; if (!skip) conf += l + "\n"; if (l == "  }") skip = false; }
	return writeFile(root, p.rspamdDir + "/local.d/dkim_signing.conf", conf, error) && restart(root, p, error);
}

} // namespace spamcore
