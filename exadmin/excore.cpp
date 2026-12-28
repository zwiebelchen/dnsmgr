// excore.cpp -- siehe excore.h
#include "excore.h"
#include "imcore.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <random>
#include <set>
#include <sstream>
#include <unistd.h>

namespace excore {

using exch::trim;
using exch::lower;
using exch::lines;

static std::string q(const std::string& s) {
	std::string r = "'";
	for (char c : s) { if (c == '\'') r += "'\\''"; else r += c; }
	return r + "'";
}

static bool sh(const Runner& root, const std::string& script, std::string& out) {
	return root({ "sh", "-c", script }, out) == 0;
}

static std::string readFile(const Runner& root, const std::string& path) {
	std::string out;
	if (root({ "cat", path }, out) != 0) return "";
	return out;
}

static bool writeFile(const Runner& root, const std::string& path, const std::string& content, std::string& error,
                      const std::string& mode = "644") {
	char tmpl[] = "/tmp/ice2k-excore-XXXXXX";
	int fd = mkstemp(tmpl);
	if (fd < 0) { error = "Temporäre Datei konnte nicht angelegt werden."; return false; }
	bool ok = write(fd, content.data(), content.size()) == (ssize_t)content.size();
	close(fd);
	std::string out;
	if (ok) ok = root({ "install", "-D", "-m", mode, tmpl, path }, out) == 0;
	unlink(tmpl);
	if (!ok) error = "Die Datei konnte nicht geschrieben werden:\n" + path + "\n\n" + trim(out);
	return ok;
}

// Schreibt nur, wenn sich der Inhalt ändert. changed: ob geschrieben wurde.
static bool updateFile(const Runner& root, const std::string& path, const std::string& content, bool& changed,
                       std::string& error, const std::string& mode = "644") {
	std::string out;
	bool exists = root({ "test", "-f", path }, out) == 0;
	changed = !exists || readFile(root, path) != content;
	return !changed || writeFile(root, path, content, error, mode);
}

static std::string fqdn(const Runner& root) {
	std::string out;
	root({ "hostname", "-f" }, out);
	out = lower(trim(out));
	if (out.empty()) {
		char host[256] = { 0 };
		gethostname(host, sizeof(host) - 1);
		out = lower(host);
	}
	return out;
}

// ---------------------------------------------------------------------
// /etc/ice2k/exchange.conf
// ---------------------------------------------------------------------
static std::map<std::string, std::string> readKv(const std::string& text) {
	std::map<std::string, std::string> kv;
	for (auto& l : lines(text)) {
		std::string t = trim(l);
		if (t.empty() || t[0] == '#') continue;
		size_t eq = t.find('=');
		if (eq != std::string::npos) kv[trim(t.substr(0, eq))] = trim(t.substr(eq + 1));
	}
	return kv;
}

bool loadConfig(const Runner& root, MailConfig& cfg) {
	auto kv = readKv(readFile(root, exch::confFile()));
	if (kv.count("maildomain")) cfg.mailDomain = kv["maildomain"];
	if (kv.count("pop3")) cfg.pop3 = kv["pop3"] == "1";
	if (kv.count("imap")) cfg.imap = kv["imap"] == "1";
	if (kv.count("cleartext_only_tls")) cfg.cleartextOnlyTls = kv["cleartext_only_tls"] == "1";
	if (kv.count("idle_minutes")) cfg.idleMinutes = atoi(kv["idle_minutes"].c_str());
	return kv.count("maildomain") > 0;
}

bool saveConfig(const Runner& root, const MailConfig& cfg, std::string& error) {
	std::string text = readFile(root, exch::confFile()), out;
	std::map<std::string, std::string> set = {
		{ "maildomain", cfg.mailDomain }, { "pop3", cfg.pop3 ? "1" : "0" }, { "imap", cfg.imap ? "1" : "0" },
		{ "cleartext_only_tls", cfg.cleartextOnlyTls ? "1" : "0" }, { "idle_minutes", std::to_string(cfg.idleMinutes) },
	};
	std::set<std::string> done;
	for (auto& l : lines(text)) {
		std::string t = trim(l);
		size_t eq = t.find('=');
		std::string k = eq == std::string::npos ? "" : trim(t.substr(0, eq));
		if (!t.empty() && t[0] != '#' && set.count(k)) { out += k + "=" + set[k] + "\n"; done.insert(k); }
		else out += l + "\n";
	}
	if (text.empty()) out = "# Exchange System-Manager (ice2k)\n";
	for (auto& kv : set) if (!done.count(kv.first)) out += kv.first + "=" + kv.second + "\n";
	return writeFile(root, exch::confFile(), out, error);
}

bool isSetUp(const Runner& root, const Paths& p) {
	std::string out;
	return root({ "test", "-f", p.dovecotDir + "/conf.d/99-ice2k-exchange.conf" }, out) == 0 &&
	       root({ "test", "-f", p.postfixDir + "/ice2k-mailboxes" }, out) == 0;
}

int dovecotVersion(const Runner& root) {
	std::string out;
	if (root({ "dovecot", "--version" }, out) != 0) return 0;
	int major = 0, minor = 0;
	if (sscanf(trim(out).c_str(), "%d.%d", &major, &minor) != 2) return 0;
	return major * 10 + minor;
}

// ---------------------------------------------------------------------
// Dovecot
// ---------------------------------------------------------------------
std::string renderDovecotLdap23(const exch::AdInfo& ad) {
	std::ostringstream o;
	o << "# Anmeldung am Active Directory (ice2k, Exchange System-Manager)\n"
	     "uris = ldap://127.0.0.1\n"
	     "tls = yes\n"
	     "# Sambas Zertifikat ist selbstsigniert; verbunden wird nur lokal.\n"
	     "tls_require_cert = never\n"
	     "base = " << ad.baseDN << "\n"
	     "auth_bind = yes\n"
	     "auth_bind_userdn = %n@" << ad.realm << "\n";
	return o.str();
}

std::string renderDovecot(const MailConfig& cfg, const exch::AdInfo& ad, int version, const std::string& vmailUid,
                          const Paths& p) {
	std::ostringstream o;
	std::string protocols = std::string(cfg.imap ? "imap " : "") + (cfg.pop3 ? "pop3 " : "") + "lmtp" + (cfg.sieve ? " sieve" : "");
	o << "# Exchange System-Manager (ice2k): POP3, IMAP4 und Zustellung (LMTP)\n"
	     "# Diese Datei wird beim Speichern neu geschrieben.\n"
	     "protocols = " << protocols << "\n";
	if (version >= 24) {
		o << "mail_driver = maildir\n"
		     "mail_path = ~/Maildir\n"
		     "mail_inbox_path =\n"
		     "mail_uid = vmail\n"
		     "mail_gid = vmail\n"
		     "first_valid_uid = " << vmailUid << "\n"
		     "auth_allow_cleartext = " << (cfg.cleartextOnlyTls ? "no" : "yes") << "\n"
		     "auth_mechanisms = plain login\n"
		     "# Anmeldung mit dem Windows-Benutzernamen (auch name@domäne)\n"
		     "auth_username_format = %{user|username|lower}\n"
		     "ssl = yes\n"
		     "ssl_server_cert_file = " << p.certDir << "/mail.crt\n"
		     "ssl_server_key_file = " << p.certDir << "/mail.key\n"
		     "ldap_uris = ldap://127.0.0.1\n"
		     "ldap_starttls = yes\n"
		     "ldap_base = " << ad.baseDN << "\n"
		     "passdb ice2k_ad {\n"
		     "  driver = ldap\n"
		     "  ldap_bind = yes\n"
		     "  ldap_bind_userdn = %{user|username}@" << ad.realm << "\n"
		     "  # Dovecot 2.4 verlangt einen Filter, auch wenn mit der DN-Vorlage\n"
		     "  # oben direkt als Benutzer angemeldet wird (ohne Suche).\n"
		     "  ldap_filter = (&(objectClass=user)(sAMAccountName=%{user|username}))\n"
		     "  # Sambas Zertifikat ist selbstsigniert; verbunden wird nur lokal.\n"
		     "  ssl_client_require_valid_cert = no\n"
		     "}\n"
		     "userdb ice2k_mailboxes {\n"
		     "  driver = passwd-file\n"
		     "  passwd_file_path = " << p.dovecotDir << "/ice2k-users\n"
		     "}\n"
		     "protocol lmtp {\n"
		     "  # Zustellung an jede Adresse des Postfachs\n"
		     "  auth_username_format = %{user|lower}\n"
		  << (cfg.sieve ? "  mail_plugins {\n    sieve = yes\n  }\n" : "")
		  << "}\n"
		     "# Sambas LDAP-Zertifikat ist selbstsigniert (Verbindung nur an 127.0.0.1)\n"
		     "import_environment {\n"
		     "  LDAPTLS_REQCERT = never\n"
		     "}\n";
	} else {
		o << "mail_location = maildir:~/Maildir\n"
		     "mail_uid = vmail\n"
		     "mail_gid = vmail\n"
		     "first_valid_uid = " << vmailUid << "\n"
		     "disable_plaintext_auth = " << (cfg.cleartextOnlyTls ? "yes" : "no") << "\n"
		     "auth_mechanisms = plain login\n"
		     "# Anmeldung mit dem Windows-Benutzernamen (auch name@domäne)\n"
		     "auth_username_format = %Ln\n"
		     "ssl = yes\n"
		     "ssl_cert = <" << p.certDir << "/mail.crt\n"
		     "ssl_key = <" << p.certDir << "/mail.key\n"
		     "passdb {\n"
		     "  driver = ldap\n"
		     "  args = " << p.dovecotDir << "/ice2k-ad.conf.ext\n"
		     "}\n"
		     "userdb {\n"
		     "  driver = passwd-file\n"
		     "  args = " << p.dovecotDir << "/ice2k-users\n"
		     "}\n"
		     "protocol lmtp {\n"
		     "  # Zustellung an jede Adresse des Postfachs\n"
		     "  auth_username_format = %Lu\n"
		  << (cfg.sieve ? "  mail_plugins = $mail_plugins sieve\n" : "")
		  << "}\n"
		     "# Sambas LDAP-Zertifikat ist selbstsigniert (Verbindung nur an 127.0.0.1);\n"
		     "# tls_require_cert allein reicht libldap mit GnuTLS nicht.\n"
		     "import_environment = $import_environment LDAPTLS_REQCERT=never\n";
	}
	if (cfg.sieve) {
		// Regeln, Abwesenheits-Assistent und Junk-E-Mail-Listen aus Outlook Web Access.
		// ManageSieve lauscht nur lokal; die Weboberfläche läuft auf demselben Server.
		if (version >= 24)
			o << "sieve_script personal {\n"
			     "  driver = file\n"
			     "  path = ~/sieve\n"
			     "  active_path = ~/.dovecot.sieve\n"
			     "}\n";
		else
			o << "plugin {\n"
			     "  sieve = file:~/sieve;active=~/.dovecot.sieve\n"
			     "}\n";
		o << "service managesieve-login {\n"
		     "  inet_listener sieve {\n"
		     "    " << (version >= 24 ? "listen" : "address") << " = 127.0.0.1\n"
		     "    port = 4190\n"
		     "  }\n"
		     "}\n";
	}
	o << "service lmtp {\n"
	     "  unix_listener /var/spool/postfix/private/dovecot-lmtp {\n"
	     "    mode = 0600\n    user = postfix\n    group = postfix\n  }\n"
	     "}\n"
	     "service auth {\n"
	     "  # Anmeldung für Postfix (SMTP-Authentifizierung)\n"
	     "  unix_listener /var/spool/postfix/private/auth {\n"
	     "    mode = 0660\n    user = postfix\n    group = postfix\n  }\n"
	     "}\n";
	return o.str();
}

static bool writeDovecot(const Runner& root, const MailConfig& cfg, const exch::AdInfo& ad, std::string& error,
                         const Paths& p) {
	int ver = dovecotVersion(root);
	if (ver == 0) { error = "Dovecot ist nicht installiert."; return false; }
	std::string uid;
	root({ "id", "-u", "vmail" }, uid);
	uid = trim(uid);
	if (uid.empty()) { error = "Das Konto \"vmail\" fehlt."; return false; }
	std::string out;
	// Debians Standardanmeldung (Systemkonten, PAM) abschalten: sonst fände
	// Dovecot AD-Benutzer über winbind als Systemkonten mit /home-Verzeichnis.
	sh(root, "sed -i 's|^!include auth-system.conf.ext|#!include auth-system.conf.ext  # ice2k: abgeschaltet|' " +
	         q(p.dovecotDir + "/conf.d/10-auth.conf"), out);
	if (ver < 24 && !writeFile(root, p.dovecotDir + "/ice2k-ad.conf.ext", renderDovecotLdap23(ad), error, "600")) return false;
	std::string conf = p.dovecotDir + "/conf.d/99-ice2k-exchange.conf", old = readFile(root, conf);
	MailConfig c = cfg;
	c.sieve = sh(root, "test -x /usr/lib/dovecot/managesieve && test -e /usr/lib/dovecot/modules/lib90_sieve_plugin.so", out);
	if (!writeFile(root, conf, renderDovecot(c, ad, ver, uid, p), error)) return false;
	std::string users = p.dovecotDir + "/ice2k-users";
	if (root({ "test", "-f", users }, out) != 0) writeFile(root, users, "", error, "644");
	out.clear();
	if (root({ "doveconf", "-n" }, out) != 0) {
		std::string e2;
		if (!old.empty()) writeFile(root, conf, old, e2);
		error = "Dovecot lehnt die Konfiguration ab; die Änderung wurde zurückgenommen.\n\n" + trim(out);
		return false;
	}
	return true;
}

bool applyDovecot(const Runner& root, const MailConfig& cfg, const exch::AdInfo& ad, std::string& error,
                  const Paths& p) {
	if (!writeDovecot(root, cfg, ad, error, p)) return false;
	if (p.services) {
		std::string out;
		root({ "systemctl", "reload-or-restart", "dovecot" }, out);
	}
	return true;
}

// ---------------------------------------------------------------------
// Postfix
// ---------------------------------------------------------------------
std::map<std::string, std::string> postconfGet(const Runner& root, const std::vector<std::string>& keys) {
	std::map<std::string, std::string> r;
	std::vector<std::string> args = { "postconf", "-x" };   // -x: Ausdrücke wie ${stress?{10}:{300}}s auflösen
	args.insert(args.end(), keys.begin(), keys.end());
	std::string out;
	root(args, out);
	for (auto& l : lines(out)) {
		size_t eq = l.find(" = ");
		if (eq != std::string::npos) r[trim(l.substr(0, eq))] = trim(l.substr(eq + 3));
		else if (!l.empty() && l.back() == '=') r[trim(l.substr(0, l.size() - 1))] = "";
	}
	return r;
}

bool postconfSet(const Runner& root, const std::map<std::string, std::string>& values, std::string& error,
                 const Paths& p) {
	if (values.empty()) return true;
	std::vector<std::string> args = { "postconf", "-e" };
	for (auto& kv : values) args.push_back(kv.first + "=" + kv.second);
	std::string out;
	if (root(args, out) != 0) { error = "postconf meldet einen Fehler:\n" + trim(out); return false; }
	out.clear();
	if (root({ "postfix", "check" }, out) != 0) { error = "\"postfix check\" meldet Fehler:\n" + trim(out); return false; }
	if (p.services) root({ "systemctl", "reload", "postfix" }, out);
	return true;
}

// ---------------------------------------------------------------------
// Empfängerrichtlinien
// ---------------------------------------------------------------------
std::vector<exch::Policy> loadPolicies(const Runner& root) {
	return exch::parsePolicies(readFile(root, exch::policyFile()));
}

bool savePolicies(const Runner& root, const std::vector<exch::Policy>& policies, std::string& error) {
	return writeFile(root, exch::policyFile(), exch::renderPolicies(policies), error);
}

// ---------------------------------------------------------------------
// Empfängeraktualisierungsdienst
// ---------------------------------------------------------------------
struct AdUser {
	std::string dn, sam, given, sn, display;
	std::vector<std::string> proxies, memberOf;
	bool disabled = false;
};

static std::vector<AdUser> readUsers(const Runner& root, const exch::AdInfo& ad) {
	std::vector<AdUser> out;
	for (auto& r : exch::ldapiSearch(root, ad.baseDN,
	         "(&(objectCategory=person)(objectClass=user)(!(objectClass=computer)))",
	         { "sAMAccountName", "givenName", "sn", "displayName", "proxyAddresses", "memberOf", "userAccountControl" })) {
		AdUser u;
		u.dn = exch::first(r, "dn");
		u.sam = exch::first(r, "sAMAccountName");
		u.given = exch::first(r, "givenName");
		u.sn = exch::first(r, "sn");
		u.display = exch::first(r, "displayName");
		u.proxies = exch::all(r, "proxyAddresses");
		u.memberOf = exch::all(r, "memberOf");
		u.disabled = (atol(exch::first(r, "userAccountControl").c_str()) & 2) != 0;
		if (!u.sam.empty() && !u.dn.empty()) out.push_back(u);
	}
	return out;
}

static bool ldbModify(const Runner& root, const std::string& ldif, std::string& error) {
	char tmpl[] = "/tmp/ice2k-excore-ldif-XXXXXX";
	int fd = mkstemp(tmpl);
	if (fd < 0) { error = "Temporäre Datei konnte nicht angelegt werden."; return false; }
	bool ok = write(fd, ldif.data(), ldif.size()) == (ssize_t)ldif.size();
	close(fd);
	std::string out;
	if (ok) ok = root({ "ldbmodify", "-H", exch::samLdb(), tmpl }, out) == 0;
	unlink(tmpl);
	if (!ok) error = "Active Directory konnte nicht geändert werden:\n" + trim(out);
	return ok;
}

bool runRus(const Runner& root, const exch::AdInfo& ad, RusResult& result, std::string& error, const Paths& p) {
	if (!ad.isDC) { error = "Dieser Server ist kein Domänencontroller. Exchange setzt Active Directory voraus."; return false; }
	std::vector<exch::Policy> policies = loadPolicies(root);
	std::vector<std::string> domains = exch::acceptedDomains(policies);
	std::vector<AdUser> users = readUsers(root, ad);
	if (users.empty()) { error = "Aus Active Directory konnten keine Benutzer gelesen werden (ldapsearch über ldapi)."; return false; }
	std::string uid, gid;
	root({ "id", "-u", "vmail" }, uid);
	root({ "id", "-g", "vmail" }, gid);
	uid = trim(uid); gid = trim(gid);

	std::string mailboxes, dovecotUsers, domainList;
	for (auto& d : domains) domainList += d + "\n";
	result.users = (int)users.size();
	for (auto& u : users) {
		if (!exch::hasMailbox(u.proxies)) continue;
		result.mailboxes++;
		// Adressen nach Richtlinie ergänzen
		const exch::Policy* pol = exch::policyFor(policies, u.memberOf);
		if (pol) {
			exch::UserFields f{ u.sam, u.given, u.sn, u.display };
			std::vector<std::string> want = exch::applyPolicy(*pol, f, u.proxies);
			if (want != u.proxies) {
				std::string ldif = exch::ldifLine("dn", u.dn) + "changetype: modify\nreplace: proxyAddresses\n";
				for (auto& a : want) ldif += exch::ldifLine("proxyAddresses", a);
				std::string prim = exch::primarySmtp(want);
				if (!prim.empty()) ldif += "-\nreplace: mail\n" + exch::ldifLine("mail", prim);
				std::string e;
				if (ldbModify(root, ldif, e)) {
					result.updated++;
					result.log.push_back(u.sam + ": Adressen nach \"" + pol->name + "\" aktualisiert");
					u.proxies = want;
				} else result.log.push_back(u.sam + ": " + e);
			}
		}
		// Tabellen
		std::string home = p.vmail + "/" + lower(u.sam);
		dovecotUsers += lower(u.sam) + "::" + uid + ":" + gid + "::" + home + "::\n";
		for (auto& s : u.proxies) {
			exch::Proxy px = exch::parseProxy(s);
			if (px.type != "SMTP") continue;
			std::string a = lower(px.address);
			size_t at = a.rfind('@');
			if (at == std::string::npos) continue;
			if (std::find(domains.begin(), domains.end(), a.substr(at + 1)) == domains.end()) continue;
			mailboxes += a + " OK\n";
			dovecotUsers += a + "::" + uid + ":" + gid + "::" + home + "::\n";
		}
	}
	std::string head = "# Vom Empfängeraktualisierungsdienst (ice2k) erzeugt -- nicht von Hand ändern.\n";
	bool c1 = false, c2 = false, c3 = false;
	if (!updateFile(root, p.postfixDir + "/ice2k-domains", head + domainList, c1, error)) return false;
	if (!updateFile(root, p.postfixDir + "/ice2k-mailboxes", head + mailboxes, c2, error)) return false;
	if (!updateFile(root, p.dovecotDir + "/ice2k-users", head + dovecotUsers, c3, error)) return false;
	result.tablesChanged = c1 || c2 || c3;
	if ((c1 || c2) && p.services) {
		std::string out;
		root({ "systemctl", "reload", "postfix" }, out);
	}
	return true;
}

std::vector<Mailbox> listMailboxes(const Runner& root, const exch::AdInfo& ad, const Paths& p) {
	std::vector<Mailbox> out;
	if (!ad.isDC) return out;
	std::string du;
	sh(root, "cd " + q(p.vmail) + " 2>/dev/null && du -sk -- * 2>/dev/null", du);
	std::map<std::string, long> sizes;
	for (auto& l : lines(du)) {
		std::istringstream in(l);
		long kb; std::string name;
		if (in >> kb >> name) sizes[name] = kb;
	}
	for (auto& u : readUsers(root, ad)) {
		if (!exch::hasMailbox(u.proxies)) continue;
		Mailbox m;
		m.sam = u.sam;
		m.display = u.display.empty() ? u.sam : u.display;
		m.primary = exch::primarySmtp(u.proxies);
		m.disabled = u.disabled;
		auto it = sizes.find(lower(u.sam));
		if (it != sizes.end()) m.sizeKB = it->second;
		out.push_back(m);
	}
	return out;
}

// ---------------------------------------------------------------------
// Einrichten
// ---------------------------------------------------------------------
bool setup(const Runner& root, const MailConfig& cfg, const exch::AdInfo& ad, const std::string& exadminPath,
           std::string& log, std::string& error, const Paths& p) {
	if (!ad.isDC) { error = "Dieser Server ist kein Domänencontroller. Exchange setzt Active Directory voraus."; return false; }
	if (!exch::validSmtp("x@" + cfg.mailDomain)) { error = "Die E-Mail-Domäne \"" + cfg.mailDomain + "\" ist ungültig."; return false; }
	std::string out;
	auto step = [&](const std::string& s) { log += s + "\n"; };

	// 1. Konto und Ablage für die Postfächer
	if (!sh(root, "getent passwd vmail >/dev/null || useradd --system --user-group --home-dir " + q(p.vmail) +
	              " --shell /usr/sbin/nologin vmail\nmkdir -p " + q(p.vmail) + "\nchown vmail:vmail " + q(p.vmail) +
	              "\nchmod 750 " + q(p.vmail), out)) {
		error = "Das Konto \"vmail\" konnte nicht angelegt werden:\n" + trim(out);
		return false;
	}
	step("Konto \"vmail\" und " + p.vmail + " eingerichtet");

	// 2. Zertifikat für SMTP, POP3 und IMAP4
	std::string host = fqdn(root), source;
	std::vector<std::string> names = { host };
	for (auto& n : { cfg.mailDomain, "mail." + cfg.mailDomain }) if (std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
	out.clear();
	if (root({ "test", "-s", p.certDir + "/mail.crt" }, out) != 0) {
		if (!imcore::issueCertificate(root, p.caDir, names, p.certDir + "/mail.crt", p.certDir + "/mail.key", "", source, error))
			return false;
		step("Zertifikat " + p.certDir + "/mail.crt (" + source + ")");
	}

	// 3. Einstellungen und Standardrichtlinie
	if (!saveConfig(root, cfg, error)) return false;
	std::vector<exch::Policy> pol = loadPolicies(root);
	if (pol.empty()) {
		pol.push_back(exch::defaultPolicy(cfg.mailDomain));
		if (!savePolicies(root, pol, error)) return false;
		step("Empfängerrichtlinie \"Default Policy\" mit SMTP:@" + cfg.mailDomain);
	}

	// 4. Dovecot
	if (!writeDovecot(root, cfg, ad, error, p)) return false;
	step("Dovecot: " + p.dovecotDir + "/conf.d/99-ice2k-exchange.conf");

	// 5. Postfix
	std::string mydest = "$myhostname, localhost.$mydomain, localhost";
	std::map<std::string, std::string> pc = {
		{ "myhostname", host },
		{ "mydestination", mydest },
		{ "virtual_mailbox_domains", p.postfixDir + "/ice2k-domains" },
		{ "virtual_mailbox_maps", "texthash:" + p.postfixDir + "/ice2k-mailboxes" },
		{ "virtual_transport", "lmtp:unix:private/dovecot-lmtp" },
		{ "smtpd_sasl_type", "dovecot" },
		{ "smtpd_sasl_path", "private/auth" },
		{ "smtpd_sasl_auth_enable", "yes" },
		{ "smtpd_tls_cert_file", p.certDir + "/mail.crt" },
		{ "smtpd_tls_key_file", p.certDir + "/mail.key" },
		{ "smtpd_tls_security_level", "may" },
		{ "smtpd_tls_auth_only", "yes" },
		{ "smtpd_relay_restrictions", "permit_mynetworks permit_sasl_authenticated defer_unauth_destination" },
	};
	// Erst die Tabellen anlegen, sonst meckert "postfix check".
	RusResult rr;
	for (auto& f : { "/ice2k-domains", "/ice2k-mailboxes" }) {
		if (root({ "test", "-f", p.postfixDir + f }, out) != 0 && !writeFile(root, p.postfixDir + f, "", error)) return false;
	}
	out.clear();
	std::vector<std::string> args = { "postconf", "-e" };
	for (auto& kv : pc) args.push_back(kv.first + "=" + kv.second);
	if (root(args, out) != 0) { error = "postconf meldet einen Fehler:\n" + trim(out); return false; }
	// Übermittlungsanschluss 587 für Mailprogramme (Anmeldung Pflicht, nur TLS)
	out.clear();
	root({ "postconf", "-M", "submission/inet=submission inet n - y - - smtpd" }, out);
	root({ "postconf", "-P", "submission/inet/syslog_name=postfix/submission",
	       "submission/inet/smtpd_tls_security_level=encrypt",
	       "submission/inet/smtpd_sasl_auth_enable=yes",
	       "submission/inet/smtpd_client_restrictions=permit_sasl_authenticated,reject" }, out);
	step("Postfix: virtuelle Postfächer über Dovecot (LMTP), SMTP-Authentifizierung, Anschluss 587");

	// 6. Empfängeraktualisierungsdienst
	if (!runRus(root, ad, rr, error, p)) return false;
	step("Empfängeraktualisierungsdienst: " + std::to_string(rr.mailboxes) + " Postfach/Postfächer");
	if (p.services && !exadminPath.empty()) {
		std::string svc =
			"[Unit]\nDescription=Exchange-Empfängeraktualisierungsdienst (ice2k)\n"
			"After=samba-ad-dc.service\n\n"
			"[Service]\nType=oneshot\nExecStart=" + exadminPath + " --rus\n";
		std::string timer =
			"[Unit]\nDescription=Exchange-Empfängeraktualisierungsdienst alle 5 Minuten (ice2k)\n\n"
			"[Timer]\nOnBootSec=2min\nOnUnitActiveSec=5min\n\n[Install]\nWantedBy=timers.target\n";
		if (!writeFile(root, "/etc/systemd/system/ice2k-exchange-rus.service", svc, error)) return false;
		if (!writeFile(root, "/etc/systemd/system/ice2k-exchange-rus.timer", timer, error)) return false;
		root({ "systemctl", "daemon-reload" }, out);
		root({ "systemctl", "enable", "--now", "ice2k-exchange-rus.timer" }, out);
		step("Zeitplan: alle 5 Minuten (ice2k-exchange-rus.timer)");
	}

	// 7. Dienste
	if (p.services) {
		out.clear();
		if (root({ "systemctl", "enable", "--now", "dovecot" }, out) != 0 ||
		    root({ "systemctl", "restart", "dovecot" }, out) != 0) {
			error = "Dovecot konnte nicht gestartet werden:\n" + trim(out);
			return false;
		}
		out.clear();
		if (root({ "systemctl", "enable", "--now", "postfix" }, out) != 0 ||
		    root({ "systemctl", "restart", "postfix" }, out) != 0) {
			error = "Postfix konnte nicht gestartet werden:\n" + trim(out);
			return false;
		}
		step("Dovecot und Postfix gestartet");
	}
	return true;
}

// ---------------------------------------------------------------------
// Warteschlangen
// ---------------------------------------------------------------------
// Minimaler Leser für die JSON-Zeilen von "postqueue -j": Zeichenketten
// und Zahlen zu einem Schlüssel; "recipients" ist ein Feld von Objekten.
static std::string jsonString(const std::string& j, const std::string& key, size_t from = 0, size_t* end = nullptr) {
	size_t k = j.find("\"" + key + "\"", from);
	if (k == std::string::npos) return "";
	size_t c = j.find(':', k);
	if (c == std::string::npos) return "";
	size_t v = j.find_first_not_of(" \t", c + 1);
	if (v == std::string::npos) return "";
	std::string out;
	if (j[v] == '"') {
		for (size_t i = v + 1; i < j.size(); i++) {
			if (j[i] == '\\' && i + 1 < j.size()) { out += j[++i]; continue; }
			if (j[i] == '"') { if (end) *end = i; break; }
			out += j[i];
		}
	} else {
		size_t e = j.find_first_of(",}]", v);
		out = trim(j.substr(v, e - v));
		if (end) *end = e;
	}
	return out;
}

std::vector<QueueItem> listQueue(const Runner& root) {
	std::vector<QueueItem> out;
	std::string raw;
	root({ "postqueue", "-j" }, raw);
	for (auto& l : lines(raw)) {
		if (l.empty() || l[0] != '{') continue;
		QueueItem q;
		q.queue = jsonString(l, "queue_name");
		q.id = jsonString(l, "queue_id");
		q.sender = jsonString(l, "sender");
		q.size = atol(jsonString(l, "message_size").c_str());
		q.arrival = atol(jsonString(l, "arrival_time").c_str());
		size_t pos = l.find("\"recipients\"");
		while (pos != std::string::npos) {
			size_t e = 0;
			std::string a = jsonString(l, "address", pos, &e);
			if (a.empty()) break;
			q.recipients += (q.recipients.empty() ? "" : "; ") + a;
			size_t next = l.find("\"address\"", e);
			size_t r = l.find("\"delay_reason\"", e);
			if (r != std::string::npos && (next == std::string::npos || r < next) && q.reason.empty())
				q.reason = jsonString(l, "delay_reason", e);
			pos = next == std::string::npos ? std::string::npos : next - 1;
		}
		out.push_back(q);
	}
	return out;
}

static bool validQueueId(const std::string& id) {
	if (id.empty()) return false;
	for (unsigned char c : id) if (!std::isalnum(c)) return false;
	return true;
}

bool queueFlushAll(const Runner& root, std::string& error) {
	std::string out;
	if (root({ "postqueue", "-f" }, out) != 0) { error = trim(out); return false; }
	return true;
}

bool queueRetry(const Runner& root, const std::string& id, std::string& error) {
	if (!validQueueId(id)) { error = "Ungültige Nachrichten-ID."; return false; }
	std::string out;
	if (root({ "postqueue", "-i", id }, out) != 0) { error = trim(out); return false; }
	return true;
}

bool queueDelete(const Runner& root, const std::string& id, std::string& error) {
	if (!validQueueId(id)) { error = "Ungültige Nachrichten-ID."; return false; }
	std::string out;
	if (root({ "postsuper", "-d", id }, out) != 0) { error = trim(out); return false; }
	return true;
}

// ---------------------------------------------------------------------
// Dienstkonto
// ---------------------------------------------------------------------
static std::string randomPassword() {
	static const char* lowerC = "abcdefghijkmnpqrstuvwxyz";
	static const char* upperC = "ABCDEFGHJKLMNPQRSTUVWXYZ";
	static const char* digits = "23456789";
	std::random_device rd;
	std::string pw;
	for (int i = 0; i < 8; i++) {
		pw += upperC[rd() % strlen(upperC)];
		pw += lowerC[rd() % strlen(lowerC)];
		pw += digits[rd() % strlen(digits)];
	}
	return pw;
}

bool ensureServiceAccount(const Runner& root, const exch::AdInfo& ad, std::string& upn, std::string& password,
                          std::string& error) {
	const std::string secret = "/etc/ice2k/exchange-service.conf", name = "ice2k-exchange";
	upn = name + "@" + ad.realm;
	auto kv = readKv(readFile(root, secret));
	std::string out;
	bool exists = root({ "samba-tool", "user", "show", name }, out) == 0;
	if (exists && kv.count("password")) { password = kv["password"]; return true; }
	password = randomPassword();
	out.clear();
	int rc = exists ? root({ "samba-tool", "user", "setpassword", name, "--newpassword=" + password }, out)
	                : root({ "samba-tool", "user", "create", name, password,
	                         "--description=Dienstkonto des Exchange System-Managers (ice2k)" }, out);
	if (rc != 0) { error = "Das Dienstkonto \"" + name + "\" konnte nicht angelegt werden:\n" + trim(out); return false; }
	root({ "samba-tool", "user", "setexpiry", name, "--noexpiry" }, out);
	if (!writeFile(root, secret, "# Dienstkonto für Prosody (LDAP-Suche), ice2k\nuser=" + upn + "\npassword=" + password + "\n",
	               error, "600"))
		return false;
	return true;
}

long timeValue(const std::string& v, char unit) {
	if (v.empty()) return 0;
	char* end = nullptr;
	double n = strtod(v.c_str(), &end);
	char u = (end && *end) ? *end : 's';
	double sec = n * (u == 'w' ? 604800 : u == 'd' ? 86400 : u == 'h' ? 3600 : u == 'm' ? 60 : 1);
	double div = unit == 'd' ? 86400 : unit == 'h' ? 3600 : unit == 'm' ? 60 : 1;
	return (long)(sec / div + 0.5);
}

} // namespace excore
