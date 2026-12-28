// nfscore.cpp -- siehe nfscore.h
#include "nfscore.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace nfs {

const char* const EXPORTS = "/etc/exports";

bool Client::has(const std::string& o) const { return std::find(options.begin(), options.end(), o) != options.end(); }
std::string Client::value(const std::string& key) const {
	std::string r;
	for (auto& o : options) if (o.compare(0, key.size() + 1, key + "=") == 0) r = o.substr(key.size() + 1);
	return r;
}
void Client::set(const std::string& key, const std::string& v) {
	bool done = v.empty();
	for (size_t i = 0; i < options.size(); ) {
		if (options[i].compare(0, key.size() + 1, key + "=") != 0) { i++; continue; }
		if (done) options.erase(options.begin() + i);
		else { options[i++] = key + "=" + v; done = true; }
	}
	if (!done) options.push_back(key + "=" + v);
}
// Schalterpaar wie rw/ro. standard: gilt ohne Angabe; dann wird es nur
// geschrieben, wenn es schon dastand
void Client::flag(const std::string& on, const std::string& off, bool v, bool standard) {
	const std::string want = v ? on : off;
	bool done = false;
	for (size_t i = 0; i < options.size(); ) {
		if (options[i] != on && options[i] != off) { i++; continue; }
		if (done) options.erase(options.begin() + i);
		else { options[i++] = want; done = true; }
	}
	if (!done && v != standard) options.push_back(want);
}
std::string Client::security() const { const std::string s = value("sec"); return s.empty() ? "sys" : s; }

// ---------------------------------------------------------------------
// Datei
// ---------------------------------------------------------------------
static std::vector<std::string> lines(const std::string& t) {
	std::vector<std::string> v;
	std::istringstream in(t);
	for (std::string l; std::getline(in, l); ) v.push_back(l);
	return v;
}
// Wörter; "..." und \040 (Oktalziffern) wie in exports(5)
static std::vector<std::string> words(const std::string& s) {
	std::vector<std::string> out;
	std::string cur;
	bool in = false, quoted = false;
	for (size_t i = 0; i < s.size(); i++) {
		const char c = s[i];
		if (c == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '3' && isdigit((unsigned char)s[i + 2]) && isdigit((unsigned char)s[i + 3])) {
			cur += (char)strtol(s.substr(i + 1, 3).c_str(), NULL, 8);
			i += 3; in = true;
		} else if (c == '"') { quoted = !quoted; in = true; }
		else if (c == '#' && !quoted) break;
		else if (!quoted && isspace((unsigned char)c)) { if (in) out.push_back(cur); cur.clear(); in = false; }
		else { cur += c; in = true; }
	}
	if (in) out.push_back(cur);
	return out;
}
static std::vector<std::string> split(const std::string& s, char sep) {
	std::vector<std::string> v;
	std::string cur;
	std::istringstream in(s);
	while (std::getline(in, cur, sep)) if (!cur.empty()) v.push_back(cur);
	return v;
}

std::vector<Export> parse(const std::string& file, const std::string& text) {
	std::vector<Export> out;
	auto l = lines(text);
	for (size_t i = 0; i < l.size(); i++) {
		Export e;
		e.file = file; e.line = i; e.count = 1;
		std::string s = l[i];
		while (!s.empty() && s.back() == '\\' && i + 1 < l.size()) { s.pop_back(); s += " " + l[++i]; e.count++; }
		auto w = words(s);
		if (w.empty() || w[0][0] != '/') continue;
		e.path = e.was = w[0];
		std::vector<std::string> defaults;
		for (size_t k = 1; k < w.size(); k++) {
			if (w[k][0] == '-') { defaults = split(w[k].substr(1), ','); continue; }
			Client c;
			c.options = defaults;
			const size_t p = w[k].find('(');
			c.host = w[k].substr(0, p);
			if (c.host.empty()) c.host = "*";           // "/pfad (ro)" gilt für alle
			if (p != std::string::npos) for (auto& o : split(w[k].substr(p + 1, w[k].rfind(')') - p - 1), ',')) {
				// die eigene Angabe geht der Vorgabe vor
				static const char* const pairs[][2] = { { "rw", "ro" }, { "sync", "async" }, { "root_squash", "no_root_squash" }, { "all_squash", "no_all_squash" }, { "subtree_check", "no_subtree_check" }, { "secure", "insecure" } };
				for (auto& q : pairs) if (o == q[0] || o == q[1]) for (auto* x : q) c.options.erase(std::remove(c.options.begin(), c.options.end(), std::string(x)), c.options.end());
				const size_t eq = o.find('=');
				if (eq != std::string::npos) c.set(o.substr(0, eq), o.substr(eq + 1));
				else if (!c.has(o)) c.options.push_back(o);
			}
			e.clients.push_back(c);
		}
		if (e.clients.empty()) { Client c; c.options = defaults; e.clients.push_back(c); }
		out.push_back(e);
	}
	return out;
}

std::string format(const Export& e) {
	std::string p;
	for (char c : e.path) {
		// Leerzeichen, #, " und \ stehen als Oktalziffern
		if (c == ' ' || c == '\t' || c == '#' || c == '"' || c == '\\') { char b[8]; snprintf(b, sizeof b, "\\%03o", (unsigned char)c); p += b; }
		else p += c;
	}
	for (auto& c : e.clients) {
		p += " " + c.host + "(";
		for (size_t i = 0; i < c.options.size(); i++) p += (i ? "," : "") + c.options[i];
		p += ")";
	}
	return p;
}

std::string change(const std::string& text, const Export& e, bool remove) {
	auto l = lines(text);
	if (e.count) {
		l.erase(l.begin() + e.line, l.begin() + std::min(l.size(), e.line + e.count));
		if (!remove) l.insert(l.begin() + e.line, format(e));
	} else if (!remove) l.push_back(format(e));
	std::string r;
	for (auto& x : l) r += x + "\n";
	return r;
}

// ---------------------------------------------------------------------
// Prüfen
// ---------------------------------------------------------------------
std::string checkPath(const std::string& p) {
	if (p.empty() || p[0] != '/') return "Geben Sie den Ordner mit vollständigem Pfad an, zum Beispiel /srv/daten.";
	if (p.find_first_of("\n\r") != std::string::npos || p.find("/../") != std::string::npos || (p.size() > 2 && p.compare(p.size() - 3, 3, "/..") == 0)) return "Der Pfad ist ungültig.";
	for (const char* d : { "/proc", "/sys", "/dev", "/run" }) {
		const std::string s = d;
		if (p == s || p.compare(0, s.size() + 1, s + "/") == 0) return "Ordner unter " + s + " lassen sich nicht freigeben.";
	}
	return "";
}
static bool number(const std::string& s, long max) { return !s.empty() && s.size() < 11 && s.find_first_not_of("0123456789") == std::string::npos && atol(s.c_str()) <= max; }
std::string checkHost(const std::string& h) {
	const std::string bad = "Geben Sie einen Computernamen, eine Adresse, ein Netz (192.168.1.0/24), *.firma.example,\n@netzgruppe oder * für alle ein.";
	if (h.empty()) return bad;
	for (char c : h) if (!isalnum((unsigned char)c) && !strchr(".-_*?@/:[]", c)) return bad;
	const size_t s = h.find('/');
	if (s != std::string::npos) {
		const std::string net = h.substr(0, s), m = h.substr(s + 1);
		const bool v6 = net.find(':') != std::string::npos;
		if (net.find_first_not_of(v6 ? "0123456789abcdefABCDEF:." : "0123456789.") != std::string::npos) return bad;
		if (!v6 && std::count(net.begin(), net.end(), '.') != 3) return bad;
		if (m.find('.') == std::string::npos ? !number(m, v6 ? 128 : 32) : (v6 || std::count(m.begin(), m.end(), '.') != 3 || m.find_first_not_of("0123456789.") != std::string::npos)) return bad;
	}
	if (h == "@" || h[0] == '-') return bad;
	return "";
}
std::string checkId(const std::string& s) { return s.empty() || number(s, 4294967295L) ? "" : "Benutzer- und Gruppenkennung müssen Zahlen sein, zum Beispiel 65534."; }

// ---------------------------------------------------------------------
// Verbundene Clients: /proc/fs/nfsd/clients/*/info (ab Linux 5.3); NFSv3
// kennt keine Sitzungen, dafür merkt sich mountd die Einhängungen in rmtab
// ---------------------------------------------------------------------
static const char* const CLIENTS =
	"for d in /proc/fs/nfsd/clients/*/; do [ -r \"$d/info\" ] || continue; echo @@v4; cat \"$d/info\"; done; "
	"[ -r /var/lib/nfs/rmtab ] && sed 's/^/@@v3 /' /var/lib/nfs/rmtab; true";

std::vector<Mounted> parseClients(const std::string& probe) {
	std::vector<Mounted> v;
	auto value = [](const std::string& l) {
		std::string s = l.substr(l.find(':') + 1);
		while (!s.empty() && (isspace((unsigned char)s[0]) || s[0] == '"')) s.erase(0, 1);
		while (!s.empty() && (isspace((unsigned char)s.back()) || s.back() == '"')) s.pop_back();
		return s;
	};
	for (auto& l : lines(probe)) {
		if (l == "@@v4") { v.emplace_back(); v.back().version = "4"; }
		else if (l.compare(0, 5, "@@v3 ") == 0) {
			// rechner:/pfad:0x00000001 -- der Rechner kann eine IPv6-Adresse sein
			const size_t p = l.find(":/"), e = l.rfind(":0x");
			if (p == std::string::npos) continue;
			Mounted m;
			m.address = l.substr(5, p - 5);
			m.name = l.substr(p + 1, e == std::string::npos || e < p ? e : e - p - 1);
			m.version = "3";
			v.push_back(m);
		} else if (v.empty() || v.back().version == "3") continue;
		else if (l.compare(0, 8, "address:") == 0) {
			std::string a = value(l);
			const size_t c = a.rfind(':');
			if (c != std::string::npos && (a.find(']') != std::string::npos ? c > a.find(']') : a.find(':') == c)) a.erase(c);
			v.back().address = a;
		} else if (l.compare(0, 5, "name:") == 0) v.back().name = value(l);
		else if (l.compare(0, 14, "minor version:") == 0) v.back().version = "4." + value(l);
		else if (l.compare(0, 7, "status:") == 0) v.back().state = value(l) == "confirmed" ? "Verbunden" : value(l);
	}
	return v;
}
std::vector<Mounted> clients(const Runner& run) { std::string o; run({ "sh", "-c", CLIENTS }, "", o); return parseClients(o); }

// ---------------------------------------------------------------------
// Lesen und Schreiben
// ---------------------------------------------------------------------
static bool files(const Runner& run, std::vector<File>& out, std::string& error) {
	std::string o;
	if (run({ "sh", "-c", "for f in /etc/exports /etc/exports.d/*.exports; do [ -f \"$f\" ] && { echo \"@@$f\"; cat \"$f\"; echo; }; done; echo @@" }, "", o) != 0 || o.find("@@\n") == std::string::npos) { error = o; return false; }
	for (auto& l : lines(o)) {
		if (l == "@@") break;
		if (l.compare(0, 3, "@@/") == 0) out.push_back({ l.substr(2), "" });
		else if (!out.empty()) out.back().text += l + "\n";
	}
	// die zusätzliche Leerzeile von "echo"
	for (auto& f : out) if (!f.text.empty()) f.text.pop_back();
	return true;
}
bool load(const Runner& run, std::vector<Export>& out, std::string& error) {
	std::vector<File> f;
	out.clear();
	if (!files(run, f, error)) return false;
	for (auto& x : f) for (auto& e : parse(x.name, x.text)) out.push_back(e);
	return true;
}

static const char* const WRITE = R"SH(f=$1 p=$2; umask 022
T=$(mktemp -d) || exit 1; trap 'rm -rf "$T"' EXIT; cat > "$T/neu"
if [ -n "$p" ] && [ ! -d "$p" ]; then mkdir -p "$p" || exit 1; fi
was=; if [ -e "$f" ]; then was=1; cp -p "$f" "$T/alt" || exit 1; cp -p "$f" "$f.ice2k"; fi
{ [ -d "${f%/*}" ] || mkdir -p "${f%/*}"; } && cat "$T/neu" > "$f" || { echo "$f lässt sich nicht schreiben."; exit 1; }
command -v exportfs > /dev/null || exit 0
# exportfs meldet Fehler in einer Zeile nicht immer über den Rückgabewert
exportfs -ra > "$T/out" 2>&1; rc=$?
if [ $rc != 0 ] || grep -qiE 'syntax error|bad option|unknown keyword|does not support NFS export|invalid' "$T/out"; then
	cat "$T/out"
	if [ -n "$was" ]; then cat "$T/alt" > "$f"; else rm -f "$f"; fi
	exportfs -ra > /dev/null 2>&1
	exit 1
fi
echo "@@$(cat "$T/out")"
)SH";

bool store(const Runner& run, const Export& e, bool remove, std::string& error, std::string& warning) {
	std::vector<File> f;
	if (!files(run, f, error)) return false;
	const std::string name = e.file.empty() ? EXPORTS : e.file;
	std::string text;
	for (auto& x : f) if (x.name == name) text = x.text;
	Export now = e;
	if (e.count) {
		// Hat jemand die Datei inzwischen geändert?
		bool same = false;
		for (auto& x : parse(name, text)) same = same || (x.line == e.line && x.count == e.count && (x.path == e.was));
		if (!same) for (auto& x : parse(name, text)) if (x.path == e.was) { now.line = x.line; now.count = x.count; same = true; }
		if (!same) { error = name + " wurde inzwischen geändert. Aktualisieren Sie die Ansicht."; return false; }
	}
	std::string out;
	if (run({ "sh", "-c", WRITE, "sh", name, remove ? "" : e.path }, change(text, now, remove), out) != 0) {
		error = out.empty() ? "Die Freigabe konnte nicht gespeichert werden." : out;
		return false;
	}
	const size_t p = out.find("@@");
	warning.clear();
	// Der Hinweis auf subtree_check ist belanglos, der Rest kommt oft doppelt
	std::vector<std::string> seen;
	if (p != std::string::npos) for (auto& l : lines(out.substr(p + 2))) {
		if (l.empty() || l.find("subtree_check'") != std::string::npos || l.find("NOTE: this default") != std::string::npos) continue;
		if (std::find(seen.begin(), seen.end(), l) == seen.end()) { seen.push_back(l); warning += l + "\n"; }
	}
	while (!warning.empty() && isspace((unsigned char)warning.back())) warning.pop_back();
	return true;
}

} // namespace nfs
