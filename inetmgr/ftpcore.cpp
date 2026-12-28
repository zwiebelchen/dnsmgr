#include "ftpcore.h"
#include "iiscore.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>

namespace ftp {

static const char* const MSG = "/etc/proftpd/ice2k";

static std::string trim(const std::string& s) {
	const size_t a = s.find_first_not_of(" \t\r\n");
	return a == std::string::npos ? "" : s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}
static std::string esc(const std::string& s) { std::string r; for (char c : s) if (c == '\n') r += "\\n"; else if (c == '\\') r += "\\\\"; else if (c != '\r') r += c; return r; }
static std::string unesc(const std::string& s) {
	std::string r;
	for (size_t i = 0; i < s.size(); i++) if (s[i] == '\\' && i + 1 < s.size()) { i++; r += s[i] == 'n' ? '\n' : s[i]; } else r += s[i];
	return r;
}

// ---------------------------------------------------------------------
// Datei
// ---------------------------------------------------------------------
Config parse(const std::string& text) {
	Config c;
	std::istringstream in(text);
	for (std::string l; std::getline(in, l); ) {
		l = trim(l);
		if (l.empty() || l[0] == '#') continue;
		if (l == "[site]") { c.sites.push_back(Site()); c.sites.back().ips.clear(); continue; }
		const size_t e = l.find('=');
		if (e == std::string::npos) continue;
		const std::string k = l.substr(0, e), v = l.substr(e + 1);
		const int n = atoi(v.c_str());
		if (k == "replace-main") { c.replaceMain = n; continue; }
		if (c.sites.empty()) continue;
		Site& s = c.sites.back();
		if (k == "id") s.id = n; else if (k == "name") s.name = v; else if (k == "enabled") s.enabled = n;
		else if (k == "ip") s.ip = v; else if (k == "port") s.port = n; else if (k == "max-clients") s.maxClients = n;
		else if (k == "timeout") s.timeout = n; else if (k == "log") s.log = n;
		else if (k == "anonymous") s.anonymous = n; else if (k == "only-anonymous") s.onlyAnonymous = n;
		else if (k == "banner") s.banner = unesc(v); else if (k == "welcome") s.welcome = unesc(v); else if (k == "goodbye") s.goodbye = unesc(v); else if (k == "full") s.full = unesc(v);
		else if (k == "root") s.root = v; else if (k == "read") s.read = n; else if (k == "write") s.write = n; else if (k == "log-access") s.logAccess = n;
		else if (k == "isolation") s.isolation = v == "users" ? Site::USERS : Site::NONE;
		else if (k == "grant-by-default") s.grantByDefault = n; else if (k == "ip-exception") s.ips.push_back(v);
		else if (k == "tls") s.tls = v == "require" ? Site::REQUIRE : v == "allow" ? Site::ALLOW : Site::OFF;
		else if (k == "sftp-port") s.sftpPort = n; else if (k == "no-shell") s.noShell = n;
		else if (k == "passive") { s.passiveFrom = n; const size_t d = v.find('-'); s.passiveTo = d == std::string::npos ? n : atoi(v.c_str() + d + 1); }
		else if (k == "external") s.external = v;
		else if (k == "vdir") {
			// Rechte|Alias|Pfad
			const size_t a = v.find('|'), b = v.find('|', a + 1);
			if (b == std::string::npos) continue;
			Vdir d;
			d.read = v.substr(0, a).find('r') != std::string::npos;
			d.write = v.substr(0, a).find('w') != std::string::npos;
			d.alias = v.substr(a + 1, b - a - 1);
			d.path = v.substr(b + 1);
			s.vdirs.push_back(d);
		}
	}
	return c;
}

std::string format(const Config& c) {
	std::ostringstream o;
	o << "# FTP-Sites (ice2k). Bearbeitet vom Internetdienste-Manager; daraus\n# entsteht /etc/proftpd/conf.d/ice2k-ftp.conf.\nreplace-main=" << c.replaceMain << "\n";
	for (auto& s : c.sites) {
		o << "\n[site]\nid=" << s.id << "\nname=" << s.name << "\nenabled=" << s.enabled << "\nip=" << s.ip << "\nport=" << s.port
		  << "\nmax-clients=" << s.maxClients << "\ntimeout=" << s.timeout << "\nlog=" << s.log << "\nanonymous=" << s.anonymous << "\nonly-anonymous=" << s.onlyAnonymous
		  << "\nbanner=" << esc(s.banner) << "\nwelcome=" << esc(s.welcome) << "\ngoodbye=" << esc(s.goodbye) << "\nfull=" << esc(s.full)
		  << "\nroot=" << s.root << "\nread=" << s.read << "\nwrite=" << s.write << "\nlog-access=" << s.logAccess << "\nisolation=" << (s.isolation == Site::USERS ? "users" : "none")
		  << "\ngrant-by-default=" << s.grantByDefault << "\ntls=" << (s.tls == Site::REQUIRE ? "require" : s.tls == Site::ALLOW ? "allow" : "off") << "\nsftp-port=" << s.sftpPort << "\nno-shell=" << s.noShell << "\n";
		if (s.passiveFrom) o << "passive=" << s.passiveFrom << "-" << s.passiveTo << "\n";
		if (!s.external.empty()) o << "external=" << s.external << "\n";
		for (auto& i : s.ips) o << "ip-exception=" << i << "\n";
		for (auto& v : s.vdirs) o << "vdir=" << (v.read ? "r" : "") << (v.write ? "w" : "") << "|" << v.alias << "|" << v.path << "\n";
	}
	return o.str();
}

// ---------------------------------------------------------------------
// ProFTPD
// ---------------------------------------------------------------------
// In der Konfiguration in Anführungszeichen
static std::string q(const std::string& s) { std::string r = "\""; for (char c : s) if (c == '"') r += "\\\""; else if (c == '\n' || c == '\r') r += ' '; else r += c; return r + "\""; }

static void limits(std::ostream& o, const std::string& t, bool read, bool write) {
	// Navigieren muss auch ohne "Lesen" gehen, sonst wäre ein reiner
	// Briefkasten (nur Schreiben) nicht benutzbar.
	if (!read) o << t << "<Limit READ LIST NLST MLSD MLST STAT>\n" << t << "  DenyAll\n" << t << "</Limit>\n";
	o << t << "<Limit WRITE SITE_CHMOD SITE_CHGRP MFMT>\n" << t << "  " << (write ? "AllowAll" : "DenyAll") << "\n" << t << "</Limit>\n";
}

static void login(std::ostream& o, const Site& s, const std::string& t, bool deny) {
	if (deny) { o << t << "<Limit LOGIN>\n" << t << "  DenyAll\n" << t << "</Limit>\n"; return; }
	o << t << "<Limit LOGIN>\n";
	if (s.ips.empty()) o << t << "  " << (s.grantByDefault ? "AllowAll" : "DenyAll") << "\n";
	else {
		// "allow,deny" lässt zu, was nicht verboten ist, "deny,allow" umgekehrt
		o << t << "  Order " << (s.grantByDefault ? "allow,deny" : "deny,allow") << "\n";
		for (auto& i : s.ips) o << t << (s.grantByDefault ? "  Deny from " : "  Allow from ") << i << "\n";
	}
	o << t << "</Limit>\n";
}

static void server(std::ostream& o, const Site& s, bool sftp, bool ipv6) {
	const std::string id = std::to_string(s.id), m = std::string(MSG) + "/" + id;
	const std::string base = s.isolation == Site::USERS ? s.root + "/LocalUser/%u" : s.root;
	o << "\n<VirtualHost " << (s.ip == "*" ? ipv6 ? "0.0.0.0 ::" : "0.0.0.0" : s.ip) << ">\n"
	  << "  ServerName " << q(s.name) << "\n  Port " << (sftp ? s.sftpPort : s.port) << "\n"
	  << "  ServerIdent on " << q(s.banner.empty() ? "FTP-Dienst bereit" : s.banner) << "\n"
	  << "  User proftpd\n  Group nogroup\n  Umask 022 022\n  AllowOverwrite on\n"
	  << "  TimeoutIdle " << s.timeout << "\n  TimeoutNoTransfer " << s.timeout << "\n";
	if (s.maxClients) o << "  MaxClients " << s.maxClients << (s.full.empty() ? "" : " " + q(s.full)) << "\n";
	if (!s.welcome.empty()) o << "  DisplayLogin " << m << ".welcome\n";
	if (!s.goodbye.empty()) o << "  DisplayQuit " << m << ".goodbye\n";
	if (s.noShell) o << "  RequireValidShell off\n";
	if (s.log) o << "  ExtendedLog /var/log/proftpd/ice2k-" << id << ".log AUTH" << (s.logAccess ? ",READ,WRITE,DIRS" : "") << " ice2kw3c\n";
	if (!s.vdirs.empty()) {
		o << "  VRootEngine on\n";
		for (auto& v : s.vdirs) o << "  VRootAlias " << q(v.path) << " " << q("~" + v.alias) << "\n";
	}
	o << "  DefaultRoot " << q(base) << "\n  DefaultChdir " << q(s.isolation == Site::USERS ? "/" : "/%u") << "\n  AuthPAMConfig ice2k-ftp\n";
	if (sftp) {
		o << "  SFTPEngine on\n  SFTPLog /var/log/proftpd/sftp.log\n  SFTPAuthMethods password\n";
		for (const char* k : { "ed25519", "rsa" }) o << "  SFTPHostKey " << MSG << "/host_" << k << "_key\n";
	} else {
		if (s.tls != Site::OFF) o << "  TLSEngine on\n  TLSRequired " << (s.tls == Site::REQUIRE ? "on" : "off") << "\n  TLSProtocol TLSv1.2 TLSv1.3\n  TLSRSACertificateFile " << MSG << "/server.crt\n  TLSRSACertificateKeyFile " << MSG
			<< "/server.key\n  TLSOptions NoSessionReuseRequired\n  TLSVerifyClient off\n  TLSRenegotiate none\n  TLSLog /var/log/proftpd/tls.log\n";
		if (s.passiveFrom) o << "  PassivePorts " << s.passiveFrom << " " << s.passiveTo << "\n";
		if (!s.external.empty()) o << "  MasqueradeAddress " << s.external << "\n";
	}
	login(o, s, "  ", s.onlyAnonymous);
	o << "  <Directory />\n";
	limits(o, "    ", s.read, s.write);
	o << "  </Directory>\n";
	for (auto& v : s.vdirs) {
		o << "  <Directory " << q(v.alias) << ">\n";      // mod_vroot prüft den Pfad, den der Client sieht
		limits(o, "    ", v.read, v.write);
		o << "  </Directory>\n";
	}
	if (s.anonymous && !sftp) {
		o << "  <Anonymous " << q(s.isolation == Site::USERS ? s.root + "/LocalUser/Public" : s.root) << ">\n    User ftp\n    Group nogroup\n    UserAlias anonymous ftp\n    RequireValidShell off\n";
		// DisplayLogin sucht ProFTPD hier erst im Basisverzeichnis der Site
		if (!s.welcome.empty()) o << "    AccessGrantMsg " << q(s.welcome) << "\n";
		login(o, s, "    ", false);
		limits(o, "    ", s.read, s.write);
		o << "  </Anonymous>\n";
	}
	o << "</VirtualHost>\n";
}

std::string proftpd(const Config& c, bool ipv6) {
	std::ostringstream o;
	bool tls = false, sftp = false, vroot = false, any = false;
	for (auto& s : c.sites) if (s.enabled) { any = true; tls |= s.tls != Site::OFF; sftp |= s.sftpPort > 0; vroot |= !s.vdirs.empty(); }
	o << "# FTP-Sites des Internetdienste-Managers (ice2k).\n# NICHT VON HAND ÄNDERN: Die Datei entsteht aus /etc/ice2k/ftp.conf.\n";
	auto module = [&](const char* m) { o << "<IfModule !" << m << ">\n  LoadModule " << m << "\n</IfModule>\n"; };
	if (tls) module("mod_tls.c");
	if (sftp) module("mod_sftp.c");
	if (vroot) module("mod_vroot.c");
	if (any) o << "\nLogFormat ice2kw3c \"%{%Y-%m-%d}t %{%H:%M:%S}t %a %u %m \\\"%J\\\" %s\"\n";
	for (auto& s : c.sites) if (s.enabled) { server(o, s, false, ipv6); if (s.sftpPort) server(o, s, true, ipv6); }
	return o.str();
}

std::vector<std::pair<std::string, std::string> > messages(const Config& c) {
	std::vector<std::pair<std::string, std::string> > r;
	for (auto& s : c.sites) {
		const std::string id = std::to_string(s.id);
		if (!s.welcome.empty()) r.push_back({ id + ".welcome", s.welcome + "\n" });
		if (!s.goodbye.empty()) r.push_back({ id + ".goodbye", s.goodbye + "\n" });
	}
	return r;
}

// ---------------------------------------------------------------------
// Prüfen
// ---------------------------------------------------------------------
static bool badPath(const std::string& p) { if (p.empty() || p[0] != '/') return true; for (unsigned char c : p) if (c < ' ' || c == 127 || strchr("\"%*?[]~|\\", c)) return true; return ("/" + p + "/").find("/../") != std::string::npos; }

std::string check(const Site& s) {
	if (trim(s.name).empty()) return "Geben Sie eine Beschreibung für die FTP-Site ein.";
	for (unsigned char c : s.name) if (c < ' ' || c == '"' || c == '%') return "Die Beschreibung darf weder Anführungszeichen noch % enthalten.";
	if (s.ip != "*" && (!iis::checkIp(s.ip).empty() || s.ip.find('/') != std::string::npos)) return "Die IP-Adresse ist ungültig.";
	if (s.port < 1 || s.port > 65535) return "Der TCP-Anschluss muss zwischen 1 und 65535 liegen.";
	if (badPath(s.root)) return "Geben Sie einen vollständigen Pfad ohne Sonderzeichen wie \" % * ? an, z.B. /srv/ftp.";
	if (iis::normalPath(s.root) == "/") return "Das Wurzelverzeichnis des Servers kann nicht als Basisverzeichnis dienen.";
	if (s.maxClients < 0 || s.maxClients > 100000) return "Die Anzahl der Verbindungen muss zwischen 1 und 100000 liegen.";
	if (s.timeout < 30 || s.timeout > 65535) return "Das Verbindungstimeout muss zwischen 30 und 65535 Sekunden liegen.";
	for (const std::string* t : { &s.banner, &s.full }) if (t->find('\n') != std::string::npos) return "Banner und \"Maximale Anzahl Verbindungen\" dürfen nur eine Zeile lang sein.";
	for (auto& i : s.ips) { const std::string e = iis::checkIp(i); if (!e.empty()) return e; }
	if (s.sftpPort < 0 || s.sftpPort > 65535) return "Der SFTP-Anschluss muss zwischen 1 und 65535 liegen.";
	if (s.sftpPort && s.sftpPort == s.port) return "FTP und SFTP brauchen verschiedene Anschlüsse.";
	if (s.sftpPort && s.onlyAnonymous) return "SFTP kennt keine anonymen Verbindungen. Schalten Sie SFTP aus oder lassen Sie Benutzerkonten zu.";
	if (s.onlyAnonymous && !s.anonymous) return "\"Nur anonyme Verbindungen\" setzt anonyme Verbindungen voraus.";
	if (s.passiveFrom || s.passiveTo) if (s.passiveFrom < 1024 || s.passiveTo > 65535 || s.passiveTo < s.passiveFrom) return "Der Bereich für passive Verbindungen muss zwischen 1024 und 65535 liegen, z.B. 49152 bis 49252.";
	for (unsigned char c : s.external) if (!isalnum(c) && !strchr(".-:", c)) return "Die externe Adresse ist ungültig.";
	std::set<std::string> seen;
	for (auto& v : s.vdirs) { const std::string e = checkVdir(v); if (!e.empty()) return e; if (!seen.insert(v.alias).second) return "Ein virtuelles Verzeichnis mit diesem Namen ist bereits vorhanden."; }
	return "";
}

std::string checkVdir(const Vdir& v) {
	if (v.alias.size() < 2 || v.alias[0] != '/' || v.alias.find('/', 1) != std::string::npos) return "Geben Sie einen Alias ohne Schrägstrich ein.";
	if (badPath(v.alias)) return "Der Alias enthält ein ungültiges Zeichen.";
	if (badPath(v.path) || iis::normalPath(v.path) == "/") return "Geben Sie einen vollständigen Pfad ohne Sonderzeichen wie \" % * ? an.";
	return "";
}

const Site* clash(const Config& c, const Site& s) {
	auto hit = [&](const Site& o, int a) { for (int b : { o.port, o.sftpPort }) if (a && a == b) return true; return false; };
	for (auto& o : c.sites) if (o.enabled && o.id != s.id && (o.ip == s.ip || o.ip == "*" || s.ip == "*") && (hit(o, s.port) || hit(o, s.sftpPort))) return &o;
	return NULL;
}

std::vector<Session> sessions(const std::string& json, const Site& s) {
	std::vector<Session> r;
	size_t p = json.find("\"connections\"");
	while (p != std::string::npos && (p = json.find('{', p + 1)) != std::string::npos) {
		const size_t e = json.find('}', p);
		if (e == std::string::npos) break;
		const std::string b = json.substr(p, e - p);
		auto get = [&](const char* k) {
			size_t a = b.find("\"" + std::string(k) + "\":");
			if (a == std::string::npos) return std::string();
			a = b.find_first_not_of(" ", b.find(':', a) + 1);
			if (b[a] != '"') return b.substr(a, b.find_first_of(",\n}", a) - a);
			std::string v;
			for (a++; a < b.size() && b[a] != '"'; a++) { if (b[a] == '\\' && a + 1 < b.size()) a++; v += b[a]; }
			return v;
		};
		const int port = atoi(get("local_port").c_str());
		if ((port == s.port || (s.sftpPort && port == s.sftpPort)) && (s.ip == "*" || s.ip == get("local_address"))) {
			Session x;
			x.pid = atoi(get("pid").c_str());
			x.user = get("user");
			x.from = get("remote_address");
			x.since = (time_t)(atoll(get("connected_since_ms").c_str()) / 1000);
			x.sftp = port == s.sftpPort;
			if (x.pid > 1) r.push_back(x);
		}
		p = e;
	}
	return r;
}

int nextId(const Config& c) { int n = 1; for (auto& s : c.sites) n = std::max(n, s.id + 1); return n; }

int mainPort(const std::string& text) {
	int port = 21, depth = 0;
	std::istringstream in(text);
	for (std::string l; std::getline(in, l); ) {
		l = trim(l);
		if (l.empty() || l[0] == '#') continue;
		if (l[0] == '<') { depth += l[1] == '/' ? -1 : 1; continue; }
		if (depth == 0 && strncasecmp(l.c_str(), "Port", 4) == 0 && isspace((unsigned char)l[4])) port = atoi(l.c_str() + 4);
	}
	return port;
}

const char* const APPLY = R"SH(
T=$1; P=/etc/proftpd; F=$P/conf.d/ice2k-ftp.conf; I=/etc/ice2k/ftp.conf
S=$(mktemp -d /run/ice2k-ftp.XXXXXX) || exit 3
keep() { [ -e "$1" ] && cp -a "$1" "$S/$2"; }
back() { rm -rf "$1"; [ -e "$S/$2" ] && cp -a "$S/$2" "$1"; }
undo() { back "$P/proftpd.conf" main; back /etc/pam.d/ice2k-ftp pam; back "$F" gen; back "$I" conf; back "$P/ice2k" dir; }
end() { rm -rf "$S"; exit "$1"; }
keep "$P/proftpd.conf" main; keep /etc/pam.d/ice2k-ftp pam; keep "$F" gen; keep "$I" conf; keep "$P/ice2k" dir
mkdir -p "$P/conf.d" "$P/ice2k" /etc/ice2k /var/log/proftpd
# Hauptserver ab- oder wieder anschalten. Das geht nur in der proftpd.conf
# selbst: Ein zweites "Port" weiter unten beachtet ProFTPD nicht.
R=0; grep -qx 'replace-main=1' "$T/conf" && grep -q '^\[site\]' "$T/conf" && R=1
awk -v r=$R '
	/^[ \t]*<\// { d--; print; next }
	/^[ \t]*</ { d++; print; next }
	!d && /# ice2k: vorher / { sub(/^.*# ice2k: vorher /, "") }
	!d && r && tolower($1) == "port" && $2 != "0" { print "Port 0 # ice2k: vorher " $0; next }
	{ print }' "$S/main" >"$S/new" && cat "$S/new" >"$P/proftpd.conf" || { undo; end 3; }
cat >/etc/pam.d/ice2k-ftp <<'EOP'
# FTP-Sites des Internetdienste-Managers (ice2k)
auth	required	pam_listfile.so item=user sense=deny file=/etc/ftpusers onerr=succeed
auth	sufficient	pam_unix.so
-auth	sufficient	pam_winbind.so use_first_pass
auth	required	pam_deny.so
account	sufficient	pam_unix.so
-account	sufficient	pam_winbind.so
account	required	pam_deny.so
session	required	pam_permit.so
EOP
if [ -s "$T/cert" ]; then
	install -m 644 "$T/cert" "$P/ice2k/server.crt" && install -m 600 "$T/key" "$P/ice2k/server.key" || { undo; end 3; }
fi
if grep -q 'SFTPEngine on' "$T/proftpd"; then
	# dieselbe Kennung wie OpenSSH, falls vorhanden
	for k in ed25519 rsa; do
		H=$P/ice2k/host_${k}_key
		[ -s "$H" ] && continue
		if [ -s "/etc/ssh/ssh_host_${k}_key" ]; then install -m 600 "/etc/ssh/ssh_host_${k}_key" "$H"
		else ssh-keygen -q -t "$k" -N '' -f "$H" || { echo "Der SSH-Schlüssel konnte nicht erzeugt werden (Paket openssh-client)."; undo; end 3; }; fi
	done
fi
rm -f "$P"/ice2k/*.welcome "$P"/ice2k/*.goodbye
for m in "$T"/msg/*; do [ -f "$m" ] && install -m 644 "$m" "$P/ice2k/"; done
install -m 644 "$T/proftpd" "$F" && install -m 644 "$T/conf" "$I" || { undo; end 3; }
if ! proftpd --configtest -c "$P/proftpd.conf" >"$S/out" 2>&1; then grep -vE 'Syntax check|Checking syntax' "$S/out"; undo; end 1; fi
cat >/etc/logrotate.d/ice2k-ftp <<'EOP'
/var/log/proftpd/ice2k-*.log {
	monthly
	missingok
	rotate 12
	compress
	delaycompress
	notifempty
	create 640 root adm
	sharedscripts
	postrotate
		systemctl try-reload-or-restart proftpd >/dev/null 2>&1 || true
	endscript
}
EOP
if systemctl is-active -q proftpd; then
	# Neustart statt HUP: Nur so öffnet ProFTPD neue Anschlüsse verlässlich.
	if ! systemctl restart proftpd >"$S/out" 2>&1; then cat "$S/out"; undo; systemctl restart proftpd >/dev/null 2>&1; end 4; fi
fi
end 0
)SH";

} // namespace ftp
