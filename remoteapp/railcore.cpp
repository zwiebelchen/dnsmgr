// railcore.cpp -- siehe railcore.h
#include "railcore.h"

#include <cstdlib>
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
	address.clear();
	std::string section;
	for (size_t i = 0; i < lines.size(); i++) {
		const std::string l = trim(lines[i]);
		if (l.empty() || l[0] == '#') continue;
		if (l[0] == '[') {
			section = l;
			if (section == "[app]") { App a; a.first = a.last = (int)i; apps.push_back(a); }
			continue;
		}
		const size_t e = l.find('=');
		if (e == std::string::npos) continue;
		const std::string k = trim(l.substr(0, e)), v = trim(l.substr(e + 1));
		if (section == "[workspace]") { if (k == "name") workspaceName = v; else if (k == "address") address = v; }
		if (section != "[app]") continue;
		App& a = apps.back();
		a.last = (int)i;
		if (k == "name") a.name = v;
		else if (k == "title") a.title = v;
		else if (k == "command") a.command = v;
		else if (k == "icon") a.icon = v;
		else if (k == "client-arguments") a.clientArguments = v == "true" || v == "1" || v == "yes";
	}
}

std::string AppsFile::text() const { std::string s; for (auto& l : lines) s += l + "\n"; return s; }
bool AppsFile::has(const std::string& name) const { for (auto& a : apps) if (a.name == name) return true; return false; }

static std::vector<std::string> section(const App& a) {
	std::vector<std::string> v = { "[app]", "name=" + a.name };
	if (!a.title.empty()) v.push_back("title=" + a.title);
	v.push_back("command=" + a.command);
	if (!a.icon.empty()) v.push_back("icon=" + a.icon);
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
		if (l.empty() || (k != "name" && k != "title" && k != "command" && k != "icon" && k != "client-arguments")) neu.push_back(lines[i]);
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

std::string checkApp(const App& a) {
	if (a.name.empty() || a.command.empty()) return "Geben Sie einen Namen und den Befehl des Programms an.";
	for (unsigned char c : a.name) if (!isalnum(c) && !strchr("-_.", c)) return "Der Aliasname darf nur aus Buchstaben (ohne Umlaute), Ziffern, Punkt,\nBindestrich und Unterstrich bestehen.";
	if (a.command[0] != '/') return "Geben Sie den Befehl mit vollständigem Pfad an, z. B. /usr/bin/firefox.";
	for (auto* s : { &a.title, &a.command, &a.icon }) if (s->find('\n') != std::string::npos) return "Zeilenumbrüche sind nicht erlaubt.";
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

} // namespace rail
