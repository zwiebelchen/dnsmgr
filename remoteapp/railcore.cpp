// railcore.cpp -- siehe railcore.h
#include "railcore.h"

#include <cstdlib>
#include <strings.h>
#include <cctype>
#include <cstring>
#include <sstream>

namespace rail {

// Der Bau dauert einige Minuten. Quellen liegen unter /usr/local/src/ice2k,
// ein zweiter Lauf aktualisiert sie.
#define FETCH \
	"set -e\nexport DEBIAN_FRONTEND=noninteractive\n" \
	"fetch() {\n" \
	"  dir=/usr/local/src/ice2k/$1; mkdir -p /usr/local/src/ice2k\n" \
	"  command -v git >/dev/null || { apt-get update; apt-get install -y git; }\n" \
	"  if [ -d \"$dir/.git\" ]; then echo \"== $1 wird aktualisiert\"; git -C \"$dir\" fetch --depth 1 origin ${2:-HEAD}; git -C \"$dir\" checkout -q -f FETCH_HEAD\n" \
	"  else echo \"== $1 wird geladen\"; git clone --depth 1 ${2:+--branch $2} https://github.com/zwiebelchen/$1 \"$dir\"; fi\n" \
	"  cd \"$dir\"\n}\n"

const char* const INSTALL_SERVER = FETCH
	"fetch weston-mirror freerdp3-debian13\n"
	"echo '== Pakete'; apt-get update\n"
	"bash ./scripts/install-deps.sh ${ICE2K_RAIL_FORCE:+--force}\n"
	"echo '== Bau (einige Minuten)'; bash ./build.sh install\n"
	"systemctl daemon-reload\n"
	"systemctl try-restart weston-rail-broker weston-rail-feed || true\n"
	"systemctl try-restart cups || true\n"
	"echo '== Fertig'\n";

const char* const INSTALL_WEB = FETCH
	"fetch weston-rail-web\n"
	"apt-get update\n"
	"sh ./install.sh\n"
	"systemctl daemon-reload\n"
	"systemctl try-restart weston-rail-web || true\n"
	"echo '== Fertig'\n";

static std::string trim(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r"), b = s.find_last_not_of(" \t\r");
	return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

AppsFile::AppsFile(const std::string& text) {
	std::istringstream in(text);
	for (std::string l; std::getline(in, l); ) lines.push_back(l);
	parse();
}

void AppsFile::parse() {
	apps.clear();
	workspaceName.clear();
	groups.clear(); webGroups.clear(); rdpGroups.clear(); restrictRdp = restrictWeb = requireAppGroups = false;
	address.clear();
	std::string section;
	for (size_t i = 0; i < lines.size(); i++) {
		const std::string l = trim(lines[i]);
		if (l.empty() || l[0] == '#' || l[0] == ';') continue;
		if (l[0] == '[') {
			section = l;
			if (section == "[app]") { App a; a.first = a.last = (int)i; apps.push_back(a); }
			if (section == "[app-group]") groups.push_back({});
			continue;
		}
		const size_t e = l.find('=');
		if (e == std::string::npos) continue;
		const std::string k = trim(l.substr(0, e)), v = trim(l.substr(e + 1));
		if (section == "[workspace]") { if (k == "name") workspaceName = v; else if (k == "address") address = v; }
		if (section == "[access]") {
			if (k == "web-groups") { restrictWeb = true; webGroups = v; }
			else if (k == "rdp-groups") { restrictRdp = true; rdpGroups = v; }
			else if (k == "app-policy" && v == "required") requireAppGroups = true;
		}
		if (section == "[app-group]") {
			if (k == "name") groups.back().name = v;
			else if (k == "allowed-groups") groups.back().allowedGroups = v;
		}
		if (section != "[app]") continue;
		App& a = apps.back();
		a.last = (int)i;
		if (k == "name") a.name = v;
		else if (k == "title") a.title = v;
		else if (k == "command") a.command = v;
		else if (k == "icon") a.icon = v;
		else if (k == "group") a.group = v;
		else if (k == "allowed-groups") { a.restrictGroups = true; a.allowedGroups = v; }
		else if (k == "client-arguments") a.clientArguments = v == "true" || v == "1" || v == "yes";
	}
}

std::string AppsFile::text() const { std::string s; for (auto& l : lines) s += l + "\n"; return s; }
bool AppsFile::has(const std::string& name) const { for (auto& a : apps) if (!strcasecmp(a.name.c_str(), name.c_str())) return true; return false; }

static std::vector<std::string> section(const App& a) {
	std::vector<std::string> v = { "[app]", "name=" + a.name };
	if (!a.title.empty()) v.push_back("title=" + a.title);
	v.push_back("command=" + a.command);
	if (!a.icon.empty()) v.push_back("icon=" + a.icon);
	if (!a.group.empty()) v.push_back("group=" + a.group);
	if (a.restrictGroups) v.push_back("allowed-groups=" + a.allowedGroups);
	v.push_back(std::string("client-arguments=") + (a.clientArguments ? "true" : "false"));
	return v;
}

void AppsFile::add(const App& a) {
	if (!lines.empty() && !trim(lines.back()).empty()) lines.push_back("");
	for (auto& l : section(a)) lines.push_back(l);
	parse();
}

void AppsFile::replace(size_t n, const App& a) {
	if (n >= apps.size()) return;
	std::vector<std::string> neu = section(a);
	// Was das Programm nicht kennt, bleibt stehen.
	for (int i = apps[n].first + 1; i <= apps[n].last; i++) {
		const std::string l = trim(lines[i]), k = trim(l.substr(0, l.find('=')));
		if (l.empty() || (k != "name" && k != "title" && k != "command" && k != "icon" && k != "client-arguments" && k != "group" && k != "allowed-groups")) neu.push_back(lines[i]);
	}
	lines.erase(lines.begin() + apps[n].first, lines.begin() + apps[n].last + 1);
	lines.insert(lines.begin() + apps[n].first, neu.begin(), neu.end());
	parse();
}

void AppsFile::remove(size_t n) {
	if (n >= apps.size()) return;
	int last = apps[n].last;
	if (last + 1 < (int)lines.size() && trim(lines[last + 1]).empty()) last++;
	lines.erase(lines.begin() + apps[n].first, lines.begin() + last + 1);
	parse();
}

void AppsFile::setWorkspace(const std::string& key, const std::string& value) {
	int start = -1, end = (int)lines.size();
	for (size_t i = 0; i < lines.size(); i++) {
		const std::string l = trim(lines[i]);
		if (l.empty() || l[0] != '[') continue;
		if (l == "[workspace]") start = (int)i;
		else if (start >= 0) { end = (int)i; break; }
	}
	if (start < 0) { lines.insert(lines.begin(), { "[workspace]", key + "=" + value, "" }); parse(); return; }
	for (int i = start + 1; i < end; i++) if (trim(lines[i]).compare(0, key.size() + 1, key + "=") == 0) { lines[i] = key + "=" + value; parse(); return; }
	lines.insert(lines.begin() + start + 1, key + "=" + value);
	parse();
}

bool AppsFile::policyConfigured() const {
	if (restrictWeb || restrictRdp || requireAppGroups || !groups.empty()) return true;
	for (const auto& a : apps) if (!a.group.empty() || a.restrictGroups) return true;
	return false;
}

void AppsFile::setAccess(bool restrict, const std::string& web, bool required, const std::vector<AppGroup>& newGroups) {
	// Only the two policy section types are replaced; the app and workspace
	// sections, and arbitrary other sections, stay byte-for-byte unchanged.
	std::vector<std::string> kept;
	bool skip = false;
	for (const auto& line : lines) {
		const auto l = trim(line);
		if (!l.empty() && l[0] == '[') skip = l == "[access]" || l == "[app-group]";
		if (!skip) kept.push_back(line);
	}
	lines.swap(kept);
	if (restrict || restrictRdp || required) {
		lines.insert(lines.end(), {"", "[access]"});
		if (restrict) lines.push_back("web-groups=" + web);
		if (restrictRdp) lines.push_back("rdp-groups=" + rdpGroups);
		if (required) lines.push_back("app-policy=required");
	}
	for (const auto& g : newGroups) {
		lines.insert(lines.end(), {"", "[app-group]", "name=" + g.name, "allowed-groups=" + g.allowedGroups});
	}
	parse();
}

std::string checkApp(const App& a) {
	if (a.name.empty() || a.name.size() >= 64 || a.command.empty()) return "Geben Sie einen Namen und den Befehl des Programms an.";
	for (unsigned char c : a.name) if (!isalnum(c) && !strchr("-_.", c)) return "Der Aliasname darf nur aus Buchstaben (ohne Umlaute), Ziffern, Punkt,\nBindestrich und Unterstrich bestehen.";
	if (a.command[0] != '/') return "Geben Sie den Befehl mit vollständigem Pfad an, z. B. /usr/bin/firefox.";
	for (auto* s : { &a.title, &a.command, &a.icon, &a.group, &a.allowedGroups }) if (s->find_first_of("\r\n") != std::string::npos) return "Zeilenumbrüche sind nicht erlaubt.";
	for (unsigned char c : a.group) if (!isalnum(c) && !strchr("-_.", c)) return "Ungültiger Anwendungsgruppenname.";
	return "";
}

bool parseDesktop(const std::string& text, App& a) {
	a = App();
	std::istringstream in(text);
	bool main = false, ok = true, app = false;
	std::string name, nameDe, exec;
	for (std::string l; std::getline(in, l); ) {
		l = trim(l);
		if (!l.empty() && l[0] == '[') { main = l == "[Desktop Entry]"; continue; }
		const size_t e = l.find('=');
		if (!main || e == std::string::npos) continue;
		const std::string k = trim(l.substr(0, e)), v = trim(l.substr(e + 1));
		if (k == "Name") name = v;
		else if (k == "Name[de]") nameDe = v;
		else if (k == "Exec") exec = v;
		else if (k == "Type") app = v == "Application";
		else if ((k == "NoDisplay" || k == "Hidden" || k == "Terminal") && v == "true") ok = false;
	}
	for (size_t i = 0; i < exec.size(); i++) {   // %u, %F ... sind Platzhalter für Dateien
		if (exec[i] == '%' && i + 1 < exec.size()) { i++; if (exec[i] == '%') a.command += '%'; }
		else a.command += exec[i];
	}
	a.command = trim(a.command);
	a.title = nameDe.empty() ? name : nameDe;
	a.name = makeName(name);
	return ok && app && !a.command.empty() && !a.name.empty();
}

std::string makeName(const std::string& title) {
	std::string r;
	for (size_t i = 0; i < title.size(); i++) {
		const unsigned char c = title[i], d = i + 1 < title.size() ? title[i + 1] : 0;
		if (c == 0xc3 && d) {
			i++;
			switch (d) { case 0xa4: case 0x84: r += "ae"; break; case 0xb6: case 0x96: r += "oe"; break; case 0xbc: case 0x9c: r += "ue"; break; case 0x9f: r += "ss"; break; }
		} else if (c < 128 && isalnum(c)) r += (char)tolower(c);
		else if (!r.empty() && r.back() != '-') r += '-';
	}
	while (!r.empty() && r.back() == '-') r.pop_back();
	return r;
}

static std::vector<std::string> words(const std::string& t) { std::istringstream in(t); std::vector<std::string> v; for (std::string w; in >> w; ) v.push_back(w); return v; }

int portFromArgs(const std::string& args) {
	int port = 3389;
	auto w = words(args);
	for (size_t i = 0; i < w.size(); i++) {
		if (w[i].compare(0, 7, "--port=") == 0) port = atoi(w[i].c_str() + 7);
		else if ((w[i] == "--port" || w[i] == "-p") && i + 1 < w.size()) port = atoi(w[i + 1].c_str());
	}
	return port;
}

std::string argsWithPort(const std::string& args, int port) {
	std::string r;
	auto w = words(args);
	for (size_t i = 0; i < w.size(); i++) {
		if (w[i].compare(0, 7, "--port=") == 0) continue;
		if (w[i] == "--port" || w[i] == "-p") { i++; continue; }
		r += (r.empty() ? "" : " ") + w[i];
	}
	if (port != 3389) r += (r.empty() ? "" : " ") + ("--port=" + std::to_string(port));
	return r;
}

// Environment=HOME=/root "BROKER_ARGS=--name=rdp.example.org --port=3390"
std::string brokerArgs(const std::string& env) {
	size_t p = env.find("BROKER_ARGS=");
	if (p == std::string::npos) return "";
	const bool quoted = p > 0 && env[p - 1] == '"';
	p += 12;
	size_t e = env.find_first_of(quoted ? "\"\n" : " \n", p);
	return env.substr(p, e == std::string::npos ? e : e - p);
}

std::string dropIn(const std::string& args) { return "# Von \"RemoteApp\" (ice2k) geschrieben\n[Service]\nEnvironment=\"BROKER_ARGS=" + args + "\"\n"; }

std::string adjustAddress(const std::string& address, const std::string& host, int oldPort, int newPort) {
	if (oldPort == newPort) return "";
	const std::string suffix = newPort == 3389 ? "" : ":" + std::to_string(newPort);
	if (address.empty()) return suffix.empty() ? "" : host + suffix;
	const size_t c = address.rfind(':');
	const int now = c == std::string::npos ? 3389 : atoi(address.c_str() + c + 1);
	// Ein anderer Port dort ist Absicht (Portweiterleitung in der Firewall).
	return now == oldPort ? address.substr(0, c) + suffix : "";
}

std::string listener(const std::string& ss, int port) {
	std::istringstream in(ss);
	const std::string end = ":" + std::to_string(port);
	for (std::string l; std::getline(in, l); ) {
		auto w = words(l);
		if (w.size() < 4) continue;
		const std::string& a = w[3];
		if (a.size() < end.size() || a.compare(a.size() - end.size(), end.size(), end) != 0) continue;
		const size_t q = l.find("((\"");
		return q == std::string::npos ? "unbekannt" : l.substr(q + 3, l.find('"', q + 3) - q - 3);
	}
	return "";
}

std::string rdpFile(const App& a, const std::string& host, int port) {
	const std::string title = a.title.empty() ? a.name : a.title;
	return "full address:s:" + host + ":" + std::to_string(port) + "\r\nremoteapplicationmode:i:1\r\nremoteapplicationprogram:s:||" + a.name +
	       "\r\nremoteapplicationname:s:" + title + "\r\nenablecredsspsupport:i:1\r\nprompt for credentials:i:1\r\nauthentication level:i:0\r\n"
	       "disableconnectionsharing:i:1\r\ndrivestoredirect:s:*\r\nredirectprinters:i:1\r\n";
}

// ---------------------------------------------------------------------
// Web Access hinter Apache
// ---------------------------------------------------------------------
const char* const WEB_SITE = "/etc/apache2/sites-available/ice2k-webaccess.conf";
const char* const WEB_CERT = "/etc/ice2k/webaccess/web.crt";
const char* const WEB_KEY = "/etc/ice2k/webaccess/web.key";

std::string webSite(const WebSite& w) {
	const std::string p = std::to_string(w.port), b = "127.0.0.1:" + std::to_string(w.backend);
	std::string s = "# RemoteApp Web Access -- angelegt vom RemoteApp-Manager (ice2k).\n"
	                "# Aenderungen gehen beim naechsten Veroeffentlichen verloren.\n";
	if (w.redirect) s += "<VirtualHost *:80>\n\tServerName " + w.host + "\n\tRedirect permanent / " + w.url() + "\n</VirtualHost>\n";
	s += "<VirtualHost *:" + p + ">\n\tServerName " + w.host + "\n\tSSLEngine on\n"
	     "\tSSLCertificateFile \"" + w.cert + "\"\n\tSSLCertificateKeyFile \"" + w.key + "\"\n"
	     "\tProxyRequests Off\n\tProxyPreserveHost On\n"
	     // Die Sitzung läuft über einen WebSocket und kann lange still sein
	     "\tProxyPass /ws ws://" + b + "/ws timeout=86400\n"
	     "\tProxyPass / http://" + b + "/\n\tProxyPassReverse / http://" + b + "/\n"
	     "\tErrorLog ${APACHE_LOG_DIR}/ice2k-webaccess-error.log\n"
	     "\tCustomLog ${APACHE_LOG_DIR}/ice2k-webaccess-access.log combined\n</VirtualHost>\n";
	return s;
}
bool readWebSite(const std::string& text, WebSite& w) {
	std::istringstream in(text);
	w = WebSite();
	w.redirect = false;
	bool ssl = false;
	for (std::string l; std::getline(in, l); ) {
		std::istringstream i(l);
		std::string k, v;
		i >> k;
		std::getline(i, v);
		v = trim(v);
		if (v.size() > 1 && v[0] == '"') v = v.substr(1, v.size() - 2);
		if (k == "<VirtualHost") { const int p = atoi(v.c_str() + v.find(':') + 1); if (p == 80) w.redirect = true; else w.port = p; }
		else if (k == "ServerName") w.host = v;
		else if (k == "SSLCertificateFile") { w.cert = v; ssl = true; }
		else if (k == "SSLCertificateKeyFile") w.key = v;
		else if (k == "ProxyPassReverse") { const size_t c = v.rfind(':'); if (c != std::string::npos) w.backend = atoi(v.c_str() + c + 1); }
	}
	return ssl && !w.host.empty();
}
std::string checkHost(const std::string& h) {
	bool ok = !h.empty() && h.size() < 64 && h.find('.') != std::string::npos && h.find("..") == std::string::npos;
	for (size_t i = 0; i < h.size(); i++) {
		const char c = h[i];
		const bool edge = i == 0 || i + 1 == h.size() || h[i - 1] == '.' || h[i + 1] == '.';
		ok = ok && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-') && !(edge && (c == '-' || (c == '.' && (i == 0 || i + 1 == h.size()))));
	}
	if (ok && h.find_first_not_of("0123456789.") == std::string::npos) return "Geben Sie einen Namen ein, keine IP-Adresse. Apache unterscheidet die Websites am Namen.";
	return ok ? "" : "Geben Sie einen vollständigen Namen ein, zum Beispiel apps.firma.example.";
}
int backendPort(const std::string& e) {
	size_t p = e.find("--port");
	if (p == std::string::npos) return 8081;
	p = e.find_first_of("0123456789", p);
	const int n = p == std::string::npos ? 0 : atoi(e.c_str() + p);
	return n > 0 && n < 65536 ? n : 8081;
}

// Scheitert etwas, steht danach wieder der vorherige Stand.
const char* const PUBLISH = R"SH(host=$1 port=$2 mode=$3 cert=$4 key=$5
site=/etc/apache2/sites-available/ice2k-webaccess.conf; on=/etc/apache2/sites-enabled/ice2k-webaccess.conf
umask 077; T=$(mktemp -d) || exit 1; trap 'rm -rf "$T"' EXIT
cat > "$T/site"
export LC_ALL=C.UTF-8 DEBIAN_FRONTEND=noninteractive
if ! command -v apache2ctl > /dev/null; then
	echo "== Apache wird installiert"
	apt-get update -q > "$T/out" 2>&1; apt-get install -y -q apache2 > "$T/out" 2>&1 || { tail -n 15 "$T/out"; exit 1; }
fi
if [ "$mode" = file ]; then
	a=$(openssl x509 -noout -pubkey -in "$cert" 2> /dev/null) || { echo "Das Zertifikat kann nicht gelesen werden: $cert"; exit 1; }
	b=$(openssl pkey -pubout -in "$key" -passin pass: 2> /dev/null) || { echo "Der private Schlüssel kann nicht gelesen werden oder ist mit einem Kennwort geschützt: $key"; exit 1; }
	[ "$a" = "$b" ] || { echo "Zertifikat und privater Schlüssel gehören nicht zusammen."; exit 1; }
	openssl x509 -noout -checkend 0 -in "$cert" > /dev/null || { echo "Das Zertifikat ist abgelaufen."; exit 1; }
else
	cat > "$T/cnf" <<X
[ req ]
distinguished_name = dn
prompt = no
[ dn ]
CN = $host
[ stelle ]
basicConstraints = critical, CA:TRUE, pathlen:0
keyUsage = critical, keyCertSign, cRLSign
subjectKeyIdentifier = hash
[ web ]
basicConstraints = critical, CA:FALSE
keyUsage = critical, digitalSignature, keyEncipherment
extendedKeyUsage = serverAuth
subjectAltName = DNS:$host
X
	{
	openssl req -config "$T/cnf" -newkey rsa:2048 -nodes -keyout "$T/key" -out "$T/csr" &&
	if [ "$mode" = ca ]; then
		openssl ca -batch -notext -config /etc/ice2k/ca/openssl.cnf -extfile "$T/cnf" -extensions web -days 730 -in "$T/csr" -out "$T/crt"
	else
		# Aussteller nur für dieses Zertifikat; sein Schlüssel wird sofort weggeworfen
		openssl req -x509 -config "$T/cnf" -extensions stelle -newkey rsa:2048 -nodes -days 825 -sha256 -subj "/CN=Aussteller $host" -keyout "$T/cakey" -out "$T/ca" &&
		openssl x509 -req -in "$T/csr" -CA "$T/ca" -CAkey "$T/cakey" -set_serial "0x$(openssl rand -hex 16)" -days 825 -sha256 -extfile "$T/cnf" -extensions web -out "$T/crt"
	fi
	} > "$T/out" 2>&1 || { echo "Das Zertifikat konnte nicht ausgestellt werden:"; tail -n 8 "$T/out"; exit 1; }
fi
for f in "$site" "$cert" "$key"; do [ ! -e "$f" ] || cp -p "$f" "$T/alt-${f##*/}"; done
was=; [ ! -e "$on" ] || was=1
mods=$(ls /etc/apache2/mods-enabled 2> /dev/null)
undo() {
	if [ -e "$T/alt-${site##*/}" ]; then cp -p "$T/alt-${site##*/}" "$site"; else rm -f "$site" "$on"; fi
	[ -n "$was" ] || rm -f "$on"
	if [ "$mode" != file ]; then for f in "$cert" "$key"; do if [ -e "$T/alt-${f##*/}" ]; then cp -p "$T/alt-${f##*/}" "$f"; else rm -f "$f"; fi; done; fi
	for m in ssl proxy proxy_http proxy_wstunnel; do echo "$mods" | grep -qx "$m.load" || a2dismod -q -f "$m" > /dev/null 2>&1; done
	systemctl reload-or-restart apache2 > /dev/null 2>&1
}
if [ "$mode" != file ]; then
	install -d -m 700 "${cert%/*}"
	install -m 644 "$T/crt" "$cert" && install -m 600 "$T/key" "$key" || { undo; exit 1; }
	[ "$mode" != own ] || install -m 644 "$T/ca" "${cert%.crt}.ca"
fi
# Andere Anschlüsse als 443 kennt Apache von sich aus nicht
if [ "$port" != 443 ] && ! grep -rhsE "^[[:space:]]*Listen[[:space:]]+([^[:space:]]*:)?$port([[:space:]]|\$)" /etc/apache2/ports.conf /etc/apache2/conf-enabled $(ls -d /etc/apache2/sites-enabled/* 2> /dev/null | grep -v ice2k-webaccess) | grep -q .; then
	{ echo "Listen $port"; cat "$T/site"; } > "$T/site2" && mv "$T/site2" "$T/site"
fi
install -m 644 "$T/site" "$site"
{ a2enmod -q ssl proxy proxy_http proxy_wstunnel && a2ensite -q ice2k-webaccess; } > "$T/out" 2>&1 || { cat "$T/out"; undo; exit 1; }
if ! apache2ctl configtest > "$T/out" 2>&1; then echo "Apache lehnt die Konfiguration ab:"; grep -v AH00558 "$T/out"; undo; exit 1; fi
systemctl enable -q apache2 2> /dev/null
# Neue Module und Anschlüsse brauchen einen Neustart, kein bloßes Neuladen
if ! systemctl restart apache2 > "$T/out" 2>&1; then
	echo "Apache startet mit der neuen Website nicht:"; cat "$T/out"; journalctl -u apache2 -n 6 --no-pager -o cat 2> /dev/null; undo; exit 1
fi
python3 - "$host" "$port" <<'X'
import socket, ssl, sys, time
host, port = sys.argv[1], int(sys.argv[2])
c = ssl.create_default_context(); c.check_hostname = False; c.verify_mode = ssl.CERT_NONE
for i in range(10):
    try:
        s = c.wrap_socket(socket.create_connection(('127.0.0.1', port), 5), server_hostname=host)
        s.sendall(('GET /api/me HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n' % host).encode())
        r = s.recv(200).split(b'\r\n')[0].decode('latin-1')
        if ' 200 ' in r + ' ': sys.exit(0)
    except OSError as e: r = str(e)
    time.sleep(1)
print('Die Website ist eingerichtet, antwortet aber nicht richtig: ' + r)
sys.exit(2)
X
r=$?
[ "$r" = 0 ] || exit 2
getent ahosts "$host" > /dev/null || exit 3
)SH";

const char* const UNPUBLISH = R"SH(a2dissite -q ice2k-webaccess > /dev/null 2>&1
rm -f /etc/apache2/sites-available/ice2k-webaccess.conf /etc/apache2/sites-enabled/ice2k-webaccess.conf
rm -rf /etc/ice2k/webaccess
systemctl restart apache2 2>&1
)SH";

} // namespace rail
