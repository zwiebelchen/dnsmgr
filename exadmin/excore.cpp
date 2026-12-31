// excore.cpp -- siehe excore.h
#include "excore.h"
#include "../common/exchange/dynlist.h"
#include "imcore.h"

#include <algorithm>
#include <arpa/inet.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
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

static std::string fqdn(const Runner& root) { return exch::hostName(root); }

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
	cfg.limits.warn = atol(kv["limit_warn"].c_str());
	cfg.limits.send = atol(kv["limit_send"].c_str());
	cfg.limits.receive = atol(kv["limit_receive"].c_str());
	cfg.ownAddressOnly = kv["own_address_only"] == "1";
	return kv.count("maildomain") > 0;
}

bool saveConfig(const Runner& root, const MailConfig& cfg, std::string& error) {
	std::string text = readFile(root, exch::confFile()), out;
	std::map<std::string, std::string> set = {
		{ "maildomain", cfg.mailDomain }, { "pop3", cfg.pop3 ? "1" : "0" }, { "imap", cfg.imap ? "1" : "0" },
		{ "cleartext_only_tls", cfg.cleartextOnlyTls ? "1" : "0" }, { "idle_minutes", std::to_string(cfg.idleMinutes) },
		{ "limit_warn", std::to_string(cfg.limits.warn) }, { "limit_send", std::to_string(cfg.limits.send) },
		{ "limit_receive", std::to_string(cfg.limits.receive) }, { "own_address_only", cfg.ownAddressOnly ? "1" : "0" },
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

// Erkennungszeile: Fehlt sie, stammt die Datei von einem älteren Stand
static const char* const DOVECOT_MARK = "# Fassung 2 (Grenzwerte je Postfach)";
static const char* const QUOTA_TEXT = "Das Postfach des Empfaengers ist voll.";

std::string renderDovecot(const MailConfig& cfg, const exch::AdInfo& ad, int version, const std::string& vmailUid,
                          const Paths& p) {
	std::ostringstream o;
	std::string protocols = std::string(cfg.imap ? "imap " : "") + (cfg.pop3 ? "pop3 " : "") + "lmtp" + (cfg.sieve ? " sieve" : "");
	o << "# Exchange System-Manager (ice2k): POP3, IMAP4 und Zustellung (LMTP)\n"
	     "# Diese Datei wird beim Speichern neu geschrieben.\n"
	  << DOVECOT_MARK << "\n"
	     "protocols = " << protocols << "\n";
	// Grenzwerte: je Postfach aus der Tabelle ice2k-users, ohne Wert unbegrenzt
	if (version >= 24)
		o << "mail_plugins {\n  quota = yes\n}\n"
		     "protocol imap {\n  mail_plugins {\n    imap_quota = yes\n  }\n}\n"
		     "quota \"Postfach\" {\n  quota_storage_size = 0\n}\n"
		     "quota_exceeded_message = " << QUOTA_TEXT << "\n";
	else
		o << "mail_plugins = $mail_plugins quota\n"
		     "protocol imap {\n  mail_plugins = $mail_plugins imap_quota\n}\n"
		     "plugin {\n  quota = count:Postfach\n  quota_vsizes = yes\n"
		     "  quota_exceeded_message = " << QUOTA_TEXT << "\n}\n";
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
	mbxopt::Options opt;
	bool disabled = false;
};

static std::vector<AdUser> readUsers(const Runner& root, const exch::AdInfo& ad) {
	std::vector<AdUser> out;
	for (auto& r : exch::ldapiSearch(root, ad.baseDN,
	         "(&(objectCategory=person)(objectClass=user)(!(objectClass=computer)))",
	         { "sAMAccountName", "givenName", "sn", "displayName", "proxyAddresses", "memberOf", "userAccountControl", mbxopt::ATTR })) {
		AdUser u;
		u.dn = exch::first(r, "dn");
		u.sam = exch::first(r, "sAMAccountName");
		u.given = exch::first(r, "givenName");
		u.sn = exch::first(r, "sn");
		u.display = exch::first(r, "displayName");
		u.proxies = exch::all(r, "proxyAddresses");
		u.memberOf = exch::all(r, "memberOf");
		u.opt = mbxopt::parse(exch::all(r, mbxopt::ATTR));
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

// Verteilergruppen mit E-Mail-Adresse: "adresse mitglied, mitglied ..." für
// virtual_alias_maps. Verschachtelte Gruppen werden aufgelöst, abfrage-
// basierte (dynlist.h) über ihren Filter.
static std::string groupTable(const Runner& root, const exch::AdInfo& ad, const std::vector<std::string>& domains, int& count) {
	struct Obj { std::string mail; bool group = false; std::vector<std::string> addrs, members; std::string filter, base; };
	std::map<std::string, Obj> objs;                 // DN (klein) -> Empfänger
	auto accepted = [&](const std::string& a) {
		size_t at = a.rfind('@');
		return exch::validSmtp(a) && std::find(domains.begin(), domains.end(), a.substr(at + 1)) != domains.end();
	};
	for (auto& r : exch::ldapiSearch(root, ad.baseDN,
	         "(|(&(objectCategory=person)(|(mail=*)(proxyAddresses=SMTP:*)))(objectClass=group))",
	         { "objectClass", "mail", "proxyAddresses", "member", dynlist::ATTR_FILTER, dynlist::ATTR_BASE })) {
		Obj o;
		std::vector<std::string> px = exch::all(r, "proxyAddresses");
		o.mail = lower(exch::primarySmtp(px));
		if (o.mail.empty()) o.mail = lower(trim(exch::first(r, "mail")));
		for (auto& c : exch::all(r, "objectClass")) if (lower(c) == "group") o.group = true;
		if (o.group) {
			for (auto& s : px) { exch::Proxy p = exch::parseProxy(s); if (p.type == "SMTP" && accepted(lower(p.address))) o.addrs.push_back(lower(p.address)); }
			if (accepted(o.mail) && std::find(o.addrs.begin(), o.addrs.end(), o.mail) == o.addrs.end()) o.addrs.push_back(o.mail);
			for (auto& m : exch::all(r, "member")) o.members.push_back(lower(m));
			o.filter = exch::first(r, dynlist::ATTR_FILTER);
			o.base = exch::first(r, dynlist::ATTR_BASE);
		}
		objs[lower(exch::first(r, "dn"))] = o;
	}
	// Mitglieder einer Gruppe als Adressen; "seen" beendet Kreise
	std::function<void(const std::string&, std::set<std::string>&, std::set<std::string>&)> expand =
	[&](const std::string& dn, std::set<std::string>& seen, std::set<std::string>& out) {
		if (!seen.insert(dn).second || !objs.count(dn)) return;
		Obj& o = objs[dn];
		if (!o.group) { if (exch::validSmtp(o.mail)) out.insert(o.mail); return; }
		if (dynlist::validFilter(o.filter))
			for (auto& r : exch::ldapiSearch(root, o.base.empty() ? ad.baseDN : o.base, o.filter, { "dn" })) expand(lower(exch::first(r, "dn")), seen, out);
		else for (auto& m : o.members) expand(m, seen, out);
	};
	std::string text;
	for (auto& kv : objs) {
		if (kv.second.addrs.empty()) continue;
		std::set<std::string> seen, out;
		expand(kv.first, seen, out);
		if (out.empty()) continue;
		count++;
		std::string list;
		for (auto& a : out) list += (list.empty() ? "" : ", ") + a;
		for (auto& a : kv.second.addrs) text += a + " " + list + "\n";
	}
	return text;
}

std::map<std::string, long long> mailboxSizes(const Runner& root, const Paths& p) {
	std::map<std::string, long long> m;
	std::string out;
	sh(root, "cd " + q(p.vmail) + " 2>/dev/null || exit 0\nfor d in */; do d=\"${d%/}\"; printf '%s ' \"$d\"; "
	         "find \"$d/Maildir\" -type f \\( -path '*/cur/*' -o -path '*/new/*' \\) -printf '%s\\n' 2>/dev/null | awk '{s+=$1} END {printf \"%.0f\\n\", s}'; done", out);
	for (auto& l : lines(out)) { const size_t s = l.rfind(' '); if (s != std::string::npos) m[l.substr(0, s)] = atoll(l.c_str() + s + 1); }
	return m;
}

// Größe der Postfächer prüfen: Liefert die Sperrliste für das Senden und
// verschickt höchstens einmal am Tag eine Warnung. Das Empfangen begrenzt Dovecot.
static std::string quotaCheck(const Runner& root, const Paths& p, const std::map<std::string, mbxopt::Limits>& limits,
                              const std::map<std::string, std::string>& primary, RusResult& result) {
	bool any = false;
	for (auto& kv : limits) any |= kv.second.warn || kv.second.send || kv.second.receive;
	if (!any) return "";
	auto sizes = mailboxSizes(root, p);
	const std::string state = p.vmail + "/.ice2k-warnungen";
	std::string blocked, sent, today, out;
	root({ "date", "+%Y-%m-%d" }, today);
	today = trim(today);
	const std::string old = "\n" + readFile(root, state);
	for (auto& kv : limits) {
		const mbxopt::Limits& l = kv.second;
		const auto it = sizes.find(kv.first);
		if (it == sizes.end()) continue;
		const long long kb = it->second / 1024;
		const bool noSend = (l.send && kb >= l.send) || (l.receive && kb >= l.receive), warn = (l.warn && kb >= l.warn) || noSend;
		if (noSend) { result.blocked++; blocked += kv.first + " REJECT Ihr Postfach ist voll (" + std::to_string(kb) + " KB). Loeschen Sie Nachrichten, dann koennen Sie wieder senden.\n"; }
		if (!warn) continue;
		if (old.find("\n" + today + " " + kv.first + "\n") != std::string::npos) { sent += today + " " + kv.first + "\n"; continue; }
		const auto a = primary.find(kv.first);
		if (!p.services || a == primary.end() || !exch::validSmtp(a->second)) continue;
		std::string text = "From: Systemadministrator <postmaster@" + a->second.substr(a->second.rfind('@') + 1) + ">\nTo: " + a->second +
			"\nSubject: Ihr Postfach ist fast voll\nMIME-Version: 1.0\nContent-Type: text/plain; charset=utf-8\nContent-Transfer-Encoding: 8bit\nAuto-Submitted: auto-generated\n\n"
			"Ihr Postfach hat mindestens einen Grenzwert überschritten.\n\nGröße Ihres Postfachs: " + std::to_string(kb) + " KB\n";
		if (l.warn) text += "  Warnung ab:                      " + std::to_string(l.warn) + " KB\n";
		if (l.send) text += "  Senden nicht mehr möglich ab:    " + std::to_string(l.send) + " KB\n";
		if (l.receive) text += "  Empfangen nicht mehr möglich ab: " + std::to_string(l.receive) + " KB\n";
		text += "\n" + std::string(noSend ? "Sie können zurzeit keine Nachrichten senden.\n" : "") + "Löschen Sie nicht mehr benötigte Nachrichten und leeren Sie den Ordner \"Gelöschte Objekte\".\n";
		out.clear();
		if (root({ "sh", "-c", "printf '%s' \"$1\" | sendmail -f '' -- \"$2\"", "sh", text, a->second }, out) == 0) { result.warned++; sent += today + " " + kv.first + "\n"; }
		else result.log.push_back(kv.first + ": Größenwarnung nicht verschickt: " + trim(out));
	}
	std::string e;
	bool changed;
	updateFile(root, state, sent, changed, e, "600");
	return blocked;
}

// Sperrliste und Absenderprüfung vor eigene Regeln des Administrators setzen
static bool applySenderRules(const Runner& root, const MailConfig& cfg, const Paths& p) {
	auto now = postconfGet(root, { "smtpd_sender_restrictions", "smtpd_sender_login_maps" });
	const std::string block = "check_sasl_access texthash:" + p.postfixDir + "/ice2k-overquota", own = "reject_authenticated_sender_login_mismatch",
	                  maps = "texthash:" + p.postfixDir + "/ice2k-senders";
	std::string rest = now["smtpd_sender_restrictions"];
	for (auto& x : { block, own }) for (size_t i; (i = rest.find(x)) != std::string::npos;) rest.erase(i, x.size());
	const size_t a = rest.find_first_not_of(" ,\t");
	rest = a == std::string::npos ? "" : rest.substr(a);
	const std::string want = block + (cfg.ownAddressOnly ? " " + own : "") + (rest.empty() ? "" : " " + rest);
	std::vector<std::string> args = { "postconf", "-e" };
	if (now["smtpd_sender_restrictions"] != want) args.push_back("smtpd_sender_restrictions=" + want);
	if (now["smtpd_sender_login_maps"] != maps) args.push_back("smtpd_sender_login_maps=" + maps);
	std::string out;
	return args.size() > 2 && root(args, out) == 0;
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

	MailConfig cfg;
	loadConfig(root, cfg);
	const int dovecot = dovecotVersion(root);
	std::string mailboxes, dovecotUsers, domainList, senders, forwards;
	std::map<std::string, std::string> primary;       // Anmeldename -> Hauptadresse
	std::map<std::string, mbxopt::Limits> limits;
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
		const mbxopt::Limits lim = u.opt.ownLimits ? u.opt.limits : cfg.limits;
		limits[lower(u.sam)] = lim;
		primary[lower(u.sam)] = lower(exch::primarySmtp(u.proxies));
		const std::string extra = !lim.receive ? "" : dovecot >= 24 ? "userdb_quota_storage_size=" + std::to_string(lim.receive) + "K"
		                                                             : "userdb_quota_rule=*:storage=" + std::to_string(lim.receive) + "K";
		std::string logins = lower(u.sam);
		for (auto& d : u.opt.delegates) logins += "," + lower(d);
		const std::string forward = lower(u.opt.forward);
		dovecotUsers += lower(u.sam) + "::" + uid + ":" + gid + "::" + home + "::" + extra + "\n";
		for (auto& s : u.proxies) {
			exch::Proxy px = exch::parseProxy(s);
			if (px.type != "SMTP") continue;
			std::string a = lower(px.address);
			size_t at = a.rfind('@');
			if (at == std::string::npos) continue;
			if (std::find(domains.begin(), domains.end(), a.substr(at + 1)) == domains.end()) continue;
			mailboxes += a + " OK\n";
			dovecotUsers += a + "::" + uid + ":" + gid + "::" + home + "::" + extra + "\n";
			senders += a + " " + logins + "\n";
			// Die eigene Adresse darf im Ergebnis wieder vorkommen, Postfix löst sie nur einmal auf
			if (!forward.empty() && forward != a) forwards += a + " " + forward + (u.opt.keepCopy ? ", " + a : "") + "\n";
		}
	}
	std::string groups = groupTable(root, ad, domains, result.groups);
	std::string head = "# Vom Empfängeraktualisierungsdienst (ice2k) erzeugt -- nicht von Hand ändern.\n";
	bool c1 = false, c2 = false, c3 = false, c4 = false;
	if (!updateFile(root, p.postfixDir + "/ice2k-domains", head + domainList, c1, error)) return false;
	if (!updateFile(root, p.postfixDir + "/ice2k-mailboxes", head + mailboxes, c2, error)) return false;
	if (!updateFile(root, p.dovecotDir + "/ice2k-users", head + dovecotUsers, c3, error)) return false;
	if (!updateFile(root, p.postfixDir + "/ice2k-groups", head + groups + forwards, c4, error)) return false;
	bool c5 = false, c6 = false;
	if (!updateFile(root, p.postfixDir + "/ice2k-senders", head + senders, c5, error)) return false;
	if (!updateFile(root, p.postfixDir + "/ice2k-overquota", head + quotaCheck(root, p, limits, primary, result), c6, error)) return false;
	// Installationen aus der Zeit vor den Verteilergruppen kennen die Tabelle noch nicht
	// (oder verlieren den Eintrag, wenn Postfix neu eingerichtet wird).
	bool mapSet = false;
	if (p.services) {
		std::string map = "texthash:" + p.postfixDir + "/ice2k-groups", now = postconfGet(root, { "virtual_alias_maps" })["virtual_alias_maps"], o;
		if (now.find(map) == std::string::npos)
			root({ "postconf", "-e", "virtual_alias_maps=" + (now.empty() || now == "$virtual_maps" ? map : now + " " + map) }, o), mapSet = true;
		mapSet |= applySenderRules(root, cfg, p);
		// Installationen von vor den Grenzwerten: Dovecot-Datei einmal erneuern
		if (readFile(root, p.dovecotDir + "/conf.d/99-ice2k-exchange.conf").find(DOVECOT_MARK) == std::string::npos) {
			std::string e;
			if (!applyDovecot(root, cfg, ad, e, p)) result.log.push_back("Dovecot: " + e);
		}
	}
	result.tablesChanged = c1 || c2 || c3 || c4 || c5 || c6;
	if ((c1 || c2 || c4 || c5 || c6 || mapSet) && p.services) {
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
	MailConfig fresh = cfg, before;
	if (!loadConfig(root, before)) fresh.ownAddressOnly = true;     // Neueinrichtung: wie im Original
	if (!saveConfig(root, fresh, error)) return false;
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
	// "Keine Konfiguration" bei der Paketinstallation: main.cf fehlt oder
	// Postfix läuft nicht -- mit der Vorlage von Debian nachholen, sonst
	// bricht schon "postconf -e" ab.
	if (root({ "test", "-s", p.postfixDir + "/main.cf" }, out) != 0) {
		std::string base;
		if (root({ "cat", "/usr/share/postfix/main.cf.debian" }, base) != 0) base = "compatibility_level = 3.6\n";
		if (!writeFile(root, p.postfixDir + "/main.cf", base, error)) return false;
	}
	if (root({ "test", "-s", p.postfixDir + "/master.cf" }, out) != 0) {
		std::string base;
		if (root({ "cat", "/usr/share/postfix/master.cf.dist" }, base) == 0 && !writeFile(root, p.postfixDir + "/master.cf", base, error)) return false;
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

bool queueFreeze(const Runner& root, const std::string& id, bool freeze, std::string& error) {
	if (!validQueueId(id)) { error = "Ungültige Nachrichten-ID."; return false; }
	std::string out;
	if (root({ "postsuper", freeze ? "-h" : "-H", id }, out) != 0) { error = trim(out); return false; }
	return true;
}

// -f statt -e: löst zugleich eine Fixierung, sonst bliebe die Nachricht liegen
bool queueExpire(const Runner& root, const std::string& id, std::string& error) {
	if (!validQueueId(id)) { error = "Ungültige Nachrichten-ID."; return false; }
	std::string out;
	if (root({ "postsuper", "-f", id }, out) != 0) { error = trim(out); return false; }
	out.clear();
	root({ "postqueue", "-i", id }, out);      // sofort bearbeiten: der Bericht geht gleich hinaus
	return true;
}

std::vector<QueueGroup> groupQueue(const std::vector<QueueItem>& items, const std::vector<std::string>& localDomains) {
	std::vector<QueueGroup> out;
	// Namen der Exchange-Warteschlangen, die es auch bei Postfix gibt
	auto add = [&](const std::string& name, const std::string& state, size_t i) {
		for (auto& g : out) if (g.name == name && g.state == state) {
			if (g.items.empty() || g.items.back() != i) {
				g.items.push_back(i); g.count++; g.size += items[i].size;
				if (items[i].arrival < g.oldest) g.oldest = items[i].arrival;
			}
			if (g.reason.empty()) g.reason = items[i].reason;
			return;
		}
		QueueGroup g;
		g.name = name; g.state = state; g.count = 1; g.size = items[i].size; g.oldest = items[i].arrival; g.reason = items[i].reason;
		g.items.push_back(i);
		out.push_back(g);
	};
	for (size_t i = 0; i < items.size(); i++) {
		const QueueItem& q = items[i];
		std::string state = q.queue == "hold" ? "Fixiert" : q.queue == "deferred" ? "Wiederholung" : "Aktiv";
		if (q.queue == "incoming" || q.queue == "maildrop") { add("Nachrichten mit ausstehender Verzeichnissuche", state, i); continue; }
		if (q.sender.empty() || lower(q.sender).compare(0, 13, "mailer-daemon") == 0) { add("DSN-Nachrichten mit ausstehender Übermittlung", state, i); continue; }
		std::istringstream in(q.recipients);
		std::string a;
		while (std::getline(in, a, ';')) {
			a = lower(trim(a));
			size_t at = a.rfind('@');
			std::string d = at == std::string::npos ? "" : a.substr(at + 1);
			bool local = d.empty() || std::find(localDomains.begin(), localDomains.end(), d) != localDomains.end();
			add(local ? "Lokale Übermittlung" : d, state, i);
		}
	}
	std::sort(out.begin(), out.end(), [](const QueueGroup& a, const QueueGroup& b) { return a.name != b.name ? a.name < b.name : a.state < b.state; });
	return out;
}

bool outboundDisabled(const Runner& root) {
	std::string v = " " + postconfGet(root, { "defer_transports" })["defer_transports"] + " ";
	for (char& c : v) if (c == ',') c = ' ';
	return v.find(" smtp ") != std::string::npos;
}

bool setOutboundDisabled(const Runner& root, bool off, std::string& error) {
	std::string v = postconfGet(root, { "defer_transports" })["defer_transports"], out, w;
	for (char& c : v) if (c == ',') c = ' ';
	std::istringstream in(v);
	std::string keep;
	while (in >> w) if (w != "smtp" && w != "relay") keep += (keep.empty() ? "" : " ") + w;
	if (off) keep += (keep.empty() ? "" : " ") + std::string("smtp relay");
	if (root({ "postconf", "-e", "defer_transports=" + keep }, out) != 0) { error = trim(out); return false; }
	root({ "systemctl", "reload", "postfix" }, out);
	if (!off) root({ "postqueue", "-f" }, out);   // Angestautes gleich senden
	return true;
}

// ---------------------------------------------------------------------
// Absender-, Empfänger- und Verbindungsfilter
// ---------------------------------------------------------------------
static const char* FILTER_CONF = "/etc/ice2k/exchange-filter.conf";

FilterConfig parseFilter(const std::string& text) {
	FilterConfig c;
	for (auto& l : lines(text)) {
		std::string t = trim(l);
		size_t eq = t.find('=');
		if (t.empty() || t[0] == '#' || eq == std::string::npos) continue;
		std::string k = trim(t.substr(0, eq)), v = trim(t.substr(eq + 1));
		bool on = v == "1";
		if (k == "sender") c.senders.push_back(v);
		else if (k == "recipient") c.recipients.push_back(v);
		else if (k == "exception") c.exceptions.push_back(v);
		else if (k == "accept") c.accept.push_back(v);
		else if (k == "deny") c.deny.push_back(v);
		else if (k == "blocklist") {
			std::vector<std::string> p;
			std::string x;
			std::istringstream in(v);
			while (std::getline(in, x, '|')) p.push_back(trim(x));
			p.resize(3);
			c.blocklists.push_back({ p[0], p[1], p[2] });
		}
		else if (k == "blank_sender") c.blankSender = on;
		else if (k == "silent") c.silent = on;
		else if (k == "drop_connection") c.dropConnection = on;
		else if (k == "apply_sender") c.useSender = on;
		else if (k == "apply_recipient") c.useRecipient = on;
		else if (k == "apply_connection") c.useConnection = on;
	}
	return c;
}

std::string renderFilter(const FilterConfig& c) {
	std::ostringstream o;
	o << "# Nachrichtenfilter des Exchange System-Managers (ice2k)\n";
	auto flag = [&](const char* k, bool v) { o << k << "=" << (v ? 1 : 0) << "\n"; };
	auto list = [&](const char* k, const std::vector<std::string>& v) { for (auto& x : v) o << k << "=" << x << "\n"; };
	list("sender", c.senders);
	flag("blank_sender", c.blankSender); flag("silent", c.silent); flag("drop_connection", c.dropConnection);
	list("recipient", c.recipients);
	for (auto& b : c.blocklists) o << "blocklist=" << b.name << "|" << b.suffix << "|" << b.code << "\n";
	list("exception", c.exceptions); list("accept", c.accept); list("deny", c.deny);
	flag("apply_sender", c.useSender); flag("apply_recipient", c.useRecipient); flag("apply_connection", c.useConnection);
	return o.str();
}

FilterConfig loadFilter(const Runner& root) { return parseFilter(readFile(root, FILTER_CONF)); }

static std::string filterDomain(const std::string& s) {      // "@x.de" und "*@x.de" -> "x.de"
	if (s.compare(0, 2, "*@") == 0) return lower(s.substr(2));
	if (!s.empty() && s[0] == '@') return lower(s.substr(1));
	return "";
}

bool validSenderEntry(const std::string& s) {
	std::string d = filterDomain(s);
	if (d.compare(0, 2, "*.") == 0) d = d.substr(2);
	return exch::validSmtp(d.empty() ? s : "x@" + d);
}

bool validNetwork(const std::string& s) {
	size_t sl = s.find('/');
	std::string ip = s.substr(0, sl);
	unsigned char buf[16];
	int max = inet_pton(AF_INET, ip.c_str(), buf) == 1 ? 32 : inet_pton(AF_INET6, ip.c_str(), buf) == 1 ? 128 : 0;
	if (!max) return false;
	if (sl == std::string::npos) return true;
	std::string b = s.substr(sl + 1);
	if (b.empty() || b.size() > 3 || b.find_first_not_of("0123456789") != std::string::npos || atoi(b.c_str()) > max) return false;
	// Postfix lehnt Netze mit gesetzten Hostbits ab (10.0.0.1/8)
	int bits = atoi(b.c_str());
	for (int i = bits; i < max; i++) if (buf[i / 8] & (0x80 >> (i % 8))) return false;
	return true;
}

// Regulärer Ausdruck für die Tabellen "regexp:"; Groß-/Kleinschreibung zählt dort nicht
static std::string addressPattern(const std::string& s) {
	std::string d = filterDomain(s), head = "^";
	std::string rest = d.empty() ? lower(s) : "@" + d;
	if (d.compare(0, 2, "*.") == 0) { rest = d.substr(1); head = "@.+"; }
	std::string out = head;
	if (!d.empty() && head == "^") out = "";
	for (char ch : rest) {
		if (!isalnum((unsigned char)ch) && ch != '@' && ch != '-' && ch != '_') out += '\\';
		out += ch;
	}
	return "/" + out + "$/";
}

FilterFiles renderFilterFiles(const FilterConfig& c, const Paths& p) {
	FilterFiles f;
	std::string head = "# Vom Exchange System-Manager (ice2k) erzeugt -- nicht von Hand ändern.\n";
	// 421 beendet die Verbindung; DISCARD nimmt an und verwirft still
	std::string act = c.silent ? "DISCARD Absenderfilter" : c.dropConnection ? "521 5.7.1 Absender gesperrt" : "REJECT Absender gesperrt";
	f.sender = f.recipient = f.exceptions = f.network = head;
	if (c.useSender) {
		for (auto& s : c.senders) if (validSenderEntry(s)) f.sender += addressPattern(s) + " " + act + "\n";
		if (c.blankSender) f.sender += "/^<>$/ " + act + "\n";
	}
	if (c.useRecipient) for (auto& s : c.recipients) if (validSenderEntry(s)) f.recipient += addressPattern(s) + " REJECT Adresse gesperrt\n";
	if (c.useConnection) {
		for (auto& s : c.exceptions) if (validSenderEntry(s)) f.exceptions += addressPattern(s) + " OK\n";
		for (auto& s : c.accept) if (validNetwork(s)) f.network += s + " OK\n";
		for (auto& s : c.deny) if (validNetwork(s)) f.network += s + " REJECT Verbindung nicht erlaubt\n";
	}
	// Wie im Original gelten die Filter nur für anonyme Verbindungen, und
	// die Zulassungsliste umgeht alle weiteren Filter.
	std::string r = "permit_mynetworks permit_sasl_authenticated";
	if (c.useConnection) r += " check_client_access cidr:" + p.postfixDir + "/ice2k-filter-network";
	if (c.useSender) r += " check_sender_access regexp:" + p.postfixDir + "/ice2k-filter-sender";
	if (c.useRecipient) {
		r += " check_recipient_access regexp:" + p.postfixDir + "/ice2k-filter-recipient";
	}
	if (c.useConnection && !c.blocklists.empty()) {
		r += " check_recipient_access regexp:" + p.postfixDir + "/ice2k-filter-exceptions";
		for (auto& b : c.blocklists) if (exch::validSmtp("x@" + b.suffix)) r += " reject_rbl_client " + b.suffix + (b.code.empty() ? "" : "=" + b.code);
	}
	f.restrictions = c.useSender || c.useRecipient || c.useConnection ? r : "";
	return f;
}

bool saveFilter(const Runner& root, const FilterConfig& c, std::string& error, const Paths& p) {
	FilterFiles f = renderFilterFiles(c, p);
	if (!writeFile(root, FILTER_CONF, renderFilter(c), error)) return false;
	std::pair<const char*, const std::string*> files[] = { { "sender", &f.sender }, { "recipient", &f.recipient },
	                                                       { "exceptions", &f.exceptions }, { "network", &f.network } };
	for (auto& x : files) if (!writeFile(root, p.postfixDir + "/ice2k-filter-" + x.first, *x.second, error)) return false;
	if (!p.services) return true;
	return postconfSet(root, { { "smtpd_recipient_restrictions", f.restrictions } }, error, p);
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
