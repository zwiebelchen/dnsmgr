// imcore.cpp -- siehe imcore.h
#include "imcore.h"

#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <unistd.h>

namespace imcore {

static const char* MARK = "-- ice2k-im-";

static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

static std::vector<std::string> lines(const std::string& s) {
	std::vector<std::string> out;
	std::istringstream in(s);
	std::string l;
	while (std::getline(in, l)) {
		if (!l.empty() && l.back() == '\r') l.pop_back();
		out.push_back(l);
	}
	return out;
}

// Einfache Anführungszeichen für sh -c
static std::string q(const std::string& s) {
	std::string r = "'";
	for (char c : s) { if (c == '\'') r += "'\\''"; else r += c; }
	return r + "'";
}

static bool sh(const Runner& root, const std::string& script, std::string& out) {
	return root({ "sh", "-c", script }, out) == 0;
}

static std::string lower(std::string s) {
	for (auto& c : s) c = (char)std::tolower((unsigned char)c);
	return s;
}

bool validDomain(const std::string& d) {
	if (d.empty() || d.size() > 253 || d.front() == '.' || d.back() == '.' || d.find("..") != std::string::npos) return false;
	for (char c : d)
		if (!(std::islower((unsigned char)c) || std::isdigit((unsigned char)c) || c == '.' || c == '-')) return false;
	return true;
}

bool validUser(const std::string& u) {
	if (u.empty() || u.size() > 64) return false;
	for (char c : u)
		if (!(std::isalnum((unsigned char)c) || c == '.' || c == '-' || c == '_')) return false;
	return true;
}

std::string fileFor(const Paths& p, const std::string& domain) {
	return p.confDir + "/ice2k-im-" + domain + ".cfg.lua";
}

std::string encodeStoreName(const std::string& s) {
	std::string out;
	char buf[8];
	for (unsigned char c : s) {
		if (std::isalnum(c)) out += (char)c;
		else { snprintf(buf, sizeof(buf), "%%%02x", c); out += buf; }
	}
	return out;
}

std::string decodeStoreName(const std::string& s) {
	std::string out;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == '%' && i + 2 < s.size()) {
			out += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
			i += 2;
		} else out += s[i];
	}
	return out;
}

// Ein Anzeigename landet in einer Kommentarzeile: keine Zeilenumbrüche.
static std::string oneLine(const std::string& s) {
	std::string r;
	for (char c : s) r += (c == '\n' || c == '\r') ? ' ' : c;
	return trim(r);
}

static std::string luaEscape(const std::string& s) {
	std::string r;
	for (char c : s) { if (c == '\\' || c == '"') r += '\\'; r += c; }
	return r;
}

std::string renderConfig(const VirtualServer& vs) {
	std::ostringstream o;
	o << "-- Virtueller Instant Messaging-Server, verwaltet von ice2k (Exchange System-Manager).\n"
	     "-- Bitte dort ändern: Die Datei wird beim Speichern neu geschrieben.\n";
	o << MARK << "name: " << oneLine(vs.displayName) << "\n";
	o << MARK << "web: " << (vs.web ? 1 : 0) << "\n";
	o << "\nVirtualHost \"" << vs.domain << "\"\n";
	o << "\tenabled = " << (vs.enabled ? "true" : "false") << "\n";
	if (vs.home && vs.ad) {
		// Konten aus Active Directory: Suche mit dem Dienstkonto, Anmeldung
		// per Bind mit dem Kennwort des Benutzers. Zugelassen ist nur, wer
		// für diesen Server freigeschaltet ist (proxyAddresses XMPP:).
		o << "\t-- Stammserver: Benutzerkonten aus Active Directory (Exchange-Features)\n";
		o << "\tauthentication = \"ldap\"\n";
		o << "\tldap_server = \"127.0.0.1\"\n";
		o << "\tldap_tls = true\n";
		o << "\tldap_mode = \"bind\"\n";
		o << "\tldap_base = \"" << vs.adBase << "\"\n";
		o << "\tldap_rootdn = \"" << vs.adBindUser << "\"\n";
		o << "\tldap_password = \"" << luaEscape(vs.adBindPassword) << "\"\n";
		o << "\tldap_filter = \"(&(objectClass=user)(sAMAccountName=$user)(proxyAddresses=XMPP:$user@" << vs.domain << "))\"\n";
	} else if (vs.home) {
		o << "\t-- Stammserver: führt die Benutzerkonten selbst\n";
		o << "\tauthentication = \"internal_hashed\"\n";
	} else {
		o << "\t-- kein Stammserver: keine eigenen Benutzerkonten, nur Gastzugänge\n";
		o << "\tauthentication = \"anonymous\"\n";
	}
	if (vs.web)
		o << "\t-- Standardwebsite: Prosodys HTTP-Dienst (Port " << WEB_PORT << ", /http-bind und /xmpp-websocket)\n";
	if (vs.msn && vs.home)
		o << "\t-- MSN Messenger Service (Windows 2000): mod_msnp auf Anschluss " << MSN_PORT << "\n";
	if (vs.web || (vs.msn && vs.home)) {
		o << "\tmodules_enabled = {";
		if (vs.web) o << " \"bosh\"; \"websocket\";";
		if (vs.msn && vs.home) o << " \"msnp\";";
		o << " }\n";
	}
	return o.str();
}

static bool virtualHostLine(const std::string& line, std::string& domain) {
	std::string t = trim(line);
	if (t.compare(0, 11, "VirtualHost") != 0) return false;
	size_t a = t.find_first_of("\"'", 11);
	if (a == std::string::npos) return false;
	size_t b = t.find(t[a], a + 1);
	if (b == std::string::npos) return false;
	domain = t.substr(a + 1, b - a - 1);
	return true;
}

bool parseConfig(const std::string& text, VirtualServer& vs) {
	bool marked = false, haveHost = false;
	vs.home = true; vs.web = false; vs.enabled = true;
	for (auto& l : lines(text)) {
		std::string t = trim(l);
		if (t.compare(0, strlen(MARK), MARK) == 0) {
			marked = true;
			std::string rest = t.substr(strlen(MARK));
			size_t c = rest.find(':');
			if (c == std::string::npos) continue;
			std::string k = trim(rest.substr(0, c)), v = trim(rest.substr(c + 1));
			if (k == "name") vs.displayName = v;
			else if (k == "web") vs.web = (v == "1");
			continue;
		}
		if (t.compare(0, 2, "--") == 0) continue;
		std::string d;
		if (virtualHostLine(t, d)) { vs.domain = d; haveHost = true; continue; }
		std::string nospace;
		for (char c : t) if (c != ' ' && c != '\t') nospace += c;
		if (nospace == "enabled=false") vs.enabled = false;
		if (nospace == "authentication=\"anonymous\"") vs.home = false;
		if (nospace == "authentication=\"ldap\"") vs.ad = true;
		if (nospace.compare(0, 16, "modules_enabled=") == 0 && nospace.find("\"msnp\"") != std::string::npos) vs.msn = true;
		if (nospace.compare(0, 10, "ldap_base=") == 0 && nospace.size() > 12) vs.adBase = nospace.substr(11, nospace.size() - 12);
	}
	if (vs.displayName.empty()) vs.displayName = vs.domain;
	vs.managed = marked;
	return haveHost;
}

std::vector<VirtualServer> listServers(const Runner& root, const Paths& p) {
	std::vector<VirtualServer> out;
	std::set<std::string> seen;
	std::string ls;
	sh(root, "ls -1 " + q(p.confDir) + " 2>/dev/null", ls);
	std::vector<std::pair<std::string, std::string>> files;   // Datei, Inhalt
	for (auto& name : lines(ls)) {
		if (name.size() < 9 || name.compare(name.size() - 8, 8, ".cfg.lua") != 0) continue;
		std::string path = p.confDir + "/" + name, text;
		root({ "cat", path }, text);
		files.push_back({ path, text });
	}
	// Eigene Dateien zuerst, damit sie bei doppelter Domäne gewinnen.
	for (auto& f : files) {
		if (f.first.find("/ice2k-im-") == std::string::npos) continue;
		VirtualServer vs;
		if (!parseConfig(f.second, vs) || !vs.managed) continue;
		vs.file = f.first;
		if (seen.insert(vs.domain).second) out.push_back(vs);
	}
	std::string mainText;
	root({ "cat", p.mainConf }, mainText);
	files.push_back({ p.mainConf, mainText });
	for (auto& f : files) {
		for (auto& l : lines(f.second)) {
			std::string d;
			if (!virtualHostLine(l, d) || !seen.insert(d).second) continue;
			VirtualServer vs;
			vs.domain = d; vs.displayName = d; vs.managed = false; vs.file = f.first; vs.web = false;
			out.push_back(vs);
		}
	}
	return out;
}

static bool writeAsRoot(const Runner& root, const std::string& path, const std::string& content, std::string& error,
                        const std::string& mode = "644", const std::string& group = "") {
	char tmpl[] = "/tmp/ice2k-exadmin-XXXXXX";
	int fd = mkstemp(tmpl);
	if (fd < 0) { error = "Temporäre Datei konnte nicht angelegt werden."; return false; }
	close(fd);
	{
		std::ofstream o(tmpl, std::ios::binary);
		o << content;
	}
	std::string out;
	int rc = root({ "install", "-D", "-m", mode, tmpl, path }, out);
	if (rc == 0 && !group.empty()) root({ "chgrp", group, path }, out);
	unlink(tmpl);
	if (rc != 0) { error = "Die Datei konnte nicht geschrieben werden:\n" + path + "\n\n" + trim(out); return false; }
	return true;
}

// "prosodyctl check config": 0 = in Ordnung. Ausgabe für die Fehlermeldung.
static int checkConfig(const Runner& root, std::string& out) {
	return root({ "prosodyctl", "check", "config" }, out);
}

static bool prosodyRunning(const Runner& root) {
	std::string out;
	return root({ "systemctl", "is-active", "--quiet", "prosody" }, out) == 0;
}

static void shellHost(const Runner& root, const char* verb, const std::string& domain) {
	std::string out;
	root({ "prosodyctl", "shell", std::string("host:") + verb + "(\"" + domain + "\")" }, out);
}

// Konfiguration neu laden und den Host im laufenden Prosody (de)aktivieren.
// "reload" allein nimmt neue VirtualHosts nicht auf (Prosody 13 legt
// Benutzer aber nur noch über den laufenden Dienst an) und wendet
// geänderte Einstellungen eines Hosts nicht auf dessen Module an -- daher
// Host aus- und wieder einschalten. Das trennt nur die Sitzungen dieses
// einen Hosts.
static void applyHost(const Runner& root, const Paths& p, const std::string& domain, bool active) {
	if (!p.reloadService || !prosodyRunning(root)) return;
	std::string out;
	root({ "systemctl", "reload", "prosody" }, out);
	shellHost(root, "deactivate", domain);
	if (active) shellHost(root, "activate", domain);
}

bool issueCertificate(const Runner& root, const std::string& caDir, const std::vector<std::string>& names,
                      const std::string& crtPath, const std::string& keyPath, const std::string& group,
                      std::string& source, std::string& error) {
	if (names.empty()) { error = "Kein Name für das Zertifikat."; return false; }
	std::string out, san;
	for (auto& n : names) san += (san.empty() ? "DNS:" : ", DNS:") + n;
	bool haveCa = root({ "test", "-f", caDir + "/ca.crt" }, out) == 0 &&
	              root({ "test", "-f", caDir + "/openssl.cnf" }, out) == 0;
	std::string dir = crtPath.substr(0, crtPath.rfind('/'));
	std::string script =
		"set -e\numask 077\nT=$(mktemp -d)\ntrap 'rm -rf \"$T\"' EXIT\n"
		"mkdir -p " + q(dir) + "\n";
	if (haveCa) {
		// Server- und Clientauthentifizierung (Server-zu-Server), Namen im SAN.
		script +=
			"printf '%s\\n' '[ ice2k_server ]' 'basicConstraints = CA:FALSE' "
			"'keyUsage = digitalSignature, keyEncipherment' "
			"'extendedKeyUsage = serverAuth, clientAuth' "
			"'subjectAltName = " + san + "' > \"$T/ext\"\n"
			"openssl req -newkey rsa:2048 -nodes -keyout \"$T/key\" -out \"$T/csr\" -subj " + q("/CN=" + names[0]) + " 2>&1\n"
			"openssl ca -batch -notext -config " + q(caDir + "/openssl.cnf") +
			" -extfile \"$T/ext\" -extensions ice2k_server -days 730 -in \"$T/csr\" -out \"$T/crt\" 2>&1\n";
		// Nur das Serverzertifikat ausliefern, ohne die Zertifizierungsstelle:
		// Clients, die ihr vertrauen, haben sie ohnehin; Pidgin dagegen
		// verwirft eine mitgeschickte, ihm unbekannte Stelle als "ungültige
		// Zertifizierungskette", statt wie bei einem einzelnen Zertifikat
		// nachzufragen.
		source = "ice2k-Zertifizierungsstelle";
	} else {
		// Keine Zertifizierungsstelle da: eine nur für dieses eine Zertifikat
		// erzeugen und ihren Schlüssel sofort wieder wegwerfen. Ein wirklich
		// selbstsigniertes Zertifikat geht nicht: NSS (Pidgin) prüft es als
		// seine eigene Ausstellerin, findet darin keine (CA:FALSE) und bricht
		// ab ("ungültige Zertifizierungskette"), ohne nachzufragen; mit
		// CA:TRUE lehnt es das als Serverzertifikat ab. Ein Zertifikat einer
		// unbekannten Stelle dagegen lässt sich annehmen.
		// Das Zertifikat der Stelle bleibt als <name>.ca liegen: Wer die
		// Nachfrage vermeiden will, verteilt es an die Clients.
		script +=
			"printf '%s\\n' '[ req ]' 'distinguished_name = dn' 'prompt = no' "
			"'[ dn ]' " + q("CN = " + names[0]) + " "
			"'[ stelle ]' 'basicConstraints = critical, CA:TRUE, pathlen:0' "
			"'keyUsage = critical, keyCertSign, cRLSign' 'subjectKeyIdentifier = hash' "
			"'[ ice2k_server ]' 'basicConstraints = critical, CA:FALSE' "
			"'keyUsage = critical, digitalSignature, keyEncipherment' "
			"'extendedKeyUsage = serverAuth, clientAuth' "
			"'subjectKeyIdentifier = hash' 'authorityKeyIdentifier = keyid' "
			"'subjectAltName = " + san + "' > \"$T/req.cnf\"\n"
			"openssl req -x509 -config \"$T/req.cnf\" -extensions stelle -newkey rsa:2048 -nodes -days 3650 -sha256 "
			"-subj " + q("/CN=Aussteller " + names[0]) + " -keyout \"$T/cakey\" -out \"$T/ca\" 2>&1\n"
			"openssl req -config \"$T/req.cnf\" -newkey rsa:2048 -nodes -keyout \"$T/key\" -out \"$T/csr\" 2>&1\n"
			"openssl x509 -req -in \"$T/csr\" -CA \"$T/ca\" -CAkey \"$T/cakey\" -set_serial \"0x$(openssl rand -hex 16)\" "
			"-days 3650 -sha256 -extfile \"$T/req.cnf\" -extensions ice2k_server -out \"$T/crt\" 2>&1\n"
			"install -m 644 \"$T/ca\" " + q((crtPath.size() > 4 && crtPath.compare(crtPath.size() - 4, 4, ".crt") == 0
			                                  ? crtPath.substr(0, crtPath.size() - 4) : crtPath) + ".ca") + "\n";
		source = "eigener Aussteller";
	}
	script +=
		"install -m 644 \"$T/crt\" " + q(crtPath) + "\n" +
		(group.empty() ? "install -m 600 \"$T/key\" " + q(keyPath) + "\n"
		               : "install -m 640 \"$T/key\" " + q(keyPath) + "\nchgrp " + q(group) + " " + q(keyPath) + " 2>/dev/null || true\n");
	if (!sh(root, script, out)) {
		error = "Das Zertifikat für " + names[0] + " konnte nicht erstellt werden:\n" + trim(out);
		return false;
	}
	return true;
}

bool ensureCertificate(const Runner& root, const Paths& p, const std::string& domain, bool force,
                       std::string& source, std::string& error) {
	std::string crt = p.certDir + "/" + domain + ".crt", key = p.certDir + "/" + domain + ".key", out;
	if (!force && root({ "test", "-s", crt }, out) == 0 && root({ "test", "-s", key }, out) == 0) {
		source = "vorhanden";
		return true;
	}
	return issueCertificate(root, p.caDir, { domain, "*." + domain }, crt, key, "prosody", source, error);
}

bool saveServer(const Runner& root, const Paths& p, const VirtualServer& vs, std::string& error) {
	if (!validDomain(vs.domain)) {
		error = "Der DNS-Domänenname \"" + vs.domain + "\" ist ungültig. Erlaubt sind Kleinbuchstaben,\n"
		        "Ziffern, Bindestriche und Punkte.";
		return false;
	}
	std::string path = fileFor(p, vs.domain), oldText, out;
	bool existed = root({ "test", "-f", path }, out) == 0;
	if (existed) root({ "cat", path }, oldText);
	std::string before;
	int rcBefore = checkConfig(root, before);
	// Mit Kennwort des Dienstkontos nur für root und Prosody lesbar
	if (!writeAsRoot(root, path, renderConfig(vs), error, vs.ad ? "640" : "644", vs.ad ? "prosody" : "")) return false;
	if (vs.ad && p.reloadService) {
		// Sambas LDAP-Zertifikat ist selbstsigniert; die Verbindung geht nur an
		// 127.0.0.1. Ohne diese Einstellung lehnt lualdap StartTLS ab.
		std::string dropin = "/etc/systemd/system/prosody.service.d/ice2k-ldap.conf", have;
		root({ "cat", dropin }, have);
		std::string want = "# ice2k: Prosody meldet Benutzer am lokalen Samba-AD an (StartTLS, selbstsigniert)\n"
		                   "[Service]\nEnvironment=LDAPTLS_REQCERT=never\n";
		if (have != want) {
			std::string e2, o2;
			if (writeAsRoot(root, dropin, want, e2)) {
				root({ "systemctl", "daemon-reload" }, o2);
				if (prosodyRunning(root)) root({ "systemctl", "restart", "prosody" }, o2);
			}
		}
	}
	std::string source;
	if (!ensureCertificate(root, p, vs.domain, false, source, error)) {
		// Ohne Zertifikat lehnt Prosody verschlüsselte Anmeldungen ab -- der
		// Server bleibt angelegt, die Meldung sagt es.
		error = "Der virtuelle Server wurde angelegt, aber:\n\n" + error;
		applyHost(root, p, vs.domain, vs.enabled);
		return false;
	}
	std::string after;
	if (rcBefore == 0 && checkConfig(root, after) != 0) {
		std::string ignore;
		if (existed) writeAsRoot(root, path, oldText, ignore);
		else root({ "rm", "-f", path }, ignore);
		error = "Prosody lehnt die neue Konfiguration ab; die Änderung wurde zurückgenommen.\n\n" + trim(after);
		return false;
	}
	applyHost(root, p, vs.domain, vs.enabled);
	return true;
}

bool deleteServer(const Runner& root, const Paths& p, const VirtualServer& vs, bool deleteAccounts, std::string& error) {
	if (!vs.managed) { error = "Dieser virtuelle Server wurde nicht mit ice2k angelegt und kann hier nicht gelöscht werden."; return false; }
	std::string out;
	if (p.reloadService && prosodyRunning(root)) shellHost(root, "deactivate", vs.domain);
	if (root({ "rm", "-f", vs.file.empty() ? fileFor(p, vs.domain) : vs.file }, out) != 0) {
		error = "Die Konfigurationsdatei konnte nicht gelöscht werden:\n" + trim(out);
		return false;
	}
	if (deleteAccounts && validDomain(vs.domain)) {
		root({ "rm", "-rf", p.dataDir + "/" + encodeStoreName(vs.domain) }, out);
		std::string ignore;
		removeMsnPasswords(root, p, vs.domain, ignore);
	}
	if (p.reloadService && prosodyRunning(root)) root({ "systemctl", "reload", "prosody" }, out);
	return true;
}

std::vector<Account> listAccounts(const Runner& root, const Paths& p, const std::string& domain) {
	std::vector<Account> out;
	std::string ls;
	sh(root, "ls -1 " + q(p.dataDir + "/" + encodeStoreName(domain) + "/accounts") + " 2>/dev/null", ls);
	for (auto& f : lines(ls)) {
		if (f.size() < 5 || f.compare(f.size() - 4, 4, ".dat") != 0) continue;
		Account a;
		a.user = decodeStoreName(f.substr(0, f.size() - 4));
		a.jid = a.user + "@" + domain;
		out.push_back(a);
	}
	return out;
}

// prosodyctl liest das Kennwort zweimal von der Standardeingabe. Es geht
// über eine Datei (nur für den Benutzer lesbar), nicht über die
// Befehlszeile, wo jeder es in "ps" sähe.
static bool prosodyctlWithPassword(const Runner& root, const std::string& cmd, const std::string& jid,
                                   const std::string& password, std::string& out) {
	char tmpl[] = "/tmp/ice2k-exadmin-pw-XXXXXX";
	int fd = mkstemp(tmpl);
	if (fd < 0) { out = "Temporäre Datei konnte nicht angelegt werden."; return false; }
	std::string twice = password + "\n" + password + "\n";
	bool ok = write(fd, twice.data(), twice.size()) == (ssize_t)twice.size();
	close(fd);
	if (ok) ok = root({ "sh", "-c", "prosodyctl \"$1\" \"$2\" < \"$3\" 2>&1", "sh", cmd, jid, tmpl }, out) == 0;
	unlink(tmpl);
	return ok;
}

bool addAccount(const Runner& root, const std::string& user, const std::string& domain, const std::string& password, std::string& error) {
	if (!validUser(user)) { error = "Der Benutzername darf nur Buchstaben, Ziffern, Punkt, Bindestrich und Unterstrich enthalten."; return false; }
	if (password.empty()) { error = "Geben Sie ein Kennwort ein."; return false; }
	std::string out;
	if (prosodyctlWithPassword(root, "adduser", lower(user) + "@" + domain, password, out)) return true;
	// Host im laufenden Dienst noch nicht aktiv (z. B. Server mit älterer
	// Fassung angelegt): aktivieren und noch einmal.
	if (out.find("No such host") != std::string::npos) {
		shellHost(root, "activate", domain);
		out.clear();
		if (prosodyctlWithPassword(root, "adduser", lower(user) + "@" + domain, password, out)) return true;
	}
	// Prosody 13 legt Konten nur über den laufenden Dienst an; läuft er
	// nicht, direkt im Speicher anlegen.
	if (out.find("Unable to connect") != std::string::npos) {
		std::string o2;
		if (root({ "prosodyctl", "register", lower(user), domain, password }, o2) == 0) return true;
		out += "\n" + o2;
	}
	error = "Das Benutzerkonto konnte nicht angelegt werden:\n" + trim(out);
	return false;
}

bool setPassword(const Runner& root, const std::string& user, const std::string& domain, const std::string& password, std::string& error) {
	if (password.empty()) { error = "Geben Sie ein Kennwort ein."; return false; }
	std::string out;
	bool ok = prosodyctlWithPassword(root, "passwd", user + "@" + domain, password, out);
	if (!ok && out.find("No such host") != std::string::npos) {
		shellHost(root, "activate", domain);
		out.clear();
		ok = prosodyctlWithPassword(root, "passwd", user + "@" + domain, password, out);
	}
	if (!ok) {
		error = "Das Kennwort konnte nicht festgelegt werden:\n" + trim(out);
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// Messenger-Kennwörter (mod_msnp)

static std::vector<std::pair<std::string, std::string>> readMsnFile(const Runner& root, const Paths& p) {
	std::vector<std::pair<std::string, std::string>> out;
	std::string text;
	if (!sh(root, "cat " + q(p.msnPasswordFile) + " 2>/dev/null", text)) return out;
	for (auto& l : lines(text)) {
		if (l.empty() || l[0] == '#') continue;
		size_t c = l.find(':');
		if (c == std::string::npos) continue;
		out.push_back({ lower(l.substr(0, c)), l.substr(c + 1) });
	}
	return out;
}

static bool writeMsnFile(const Runner& root, const Paths& p, const std::vector<std::pair<std::string, std::string>>& entries, std::string& error) {
	std::string text = "# Messenger-Kennwörter für mod_msnp (MSN Messenger Service), verwaltet von\n"
	                   "# ice2k (Exchange System-Manager). Format: benutzer@domäne:kennwort\n";
	for (auto& e : entries) text += e.first + ":" + e.second + "\n";
	return writeAsRoot(root, p.msnPasswordFile, text, error, "640", "prosody");
}

bool setMsnPassword(const Runner& root, const Paths& p, const std::string& jid, const std::string& password, std::string& error) {
	std::string j = lower(jid);
	size_t at = j.find('@');
	if (at == std::string::npos || !validUser(j.substr(0, at)) || !validDomain(j.substr(at + 1))) {
		error = "Ungültige Instant Messaging-Adresse: " + jid;
		return false;
	}
	if (password.find_first_of("\r\n") != std::string::npos) { error = "Das Kennwort darf keinen Zeilenumbruch enthalten."; return false; }
	auto entries = readMsnFile(root, p);
	bool done = false;
	for (auto it = entries.begin(); it != entries.end();) {
		if (it->first == j) {
			if (password.empty() || done) { it = entries.erase(it); continue; }
			it->second = password;
			done = true;
		}
		++it;
	}
	if (!done && !password.empty()) entries.push_back({ j, password });
	return writeMsnFile(root, p, entries, error);
}

bool removeMsnPasswords(const Runner& root, const Paths& p, const std::string& domainOrJid, std::string& error) {
	std::string key = lower(domainOrJid);
	bool isJid = key.find('@') != std::string::npos;
	auto entries = readMsnFile(root, p);
	size_t before = entries.size();
	for (auto it = entries.begin(); it != entries.end();) {
		bool match = isJid ? it->first == key
		                   : (it->first.size() > key.size() + 1 && it->first.compare(it->first.size() - key.size() - 1, std::string::npos, "@" + key) == 0);
		if (match) it = entries.erase(it); else ++it;
	}
	if (entries.size() == before) return true;
	return writeMsnFile(root, p, entries, error);
}

std::vector<std::string> msnAccounts(const Runner& root, const Paths& p) {
	std::vector<std::string> out;
	for (auto& e : readMsnFile(root, p)) out.push_back(e.first);
	return out;
}

bool deleteAccount(const Runner& root, const std::string& user, const std::string& domain, std::string& error) {
	std::string out;
	int rc = root({ "prosodyctl", "deluser", user + "@" + domain }, out);
	if (rc != 0 && out.find("No such host") != std::string::npos) {
		shellHost(root, "activate", domain);
		out.clear();
		rc = root({ "prosodyctl", "deluser", user + "@" + domain }, out);
	}
	if (rc != 0) {
		error = "Das Benutzerkonto konnte nicht gelöscht werden:\n" + trim(out);
		return false;
	}
	return true;
}

} // namespace imcore
