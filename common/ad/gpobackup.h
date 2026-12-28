// gpobackup.h -- LDIF eines Gruppenrichtlinienobjekts für Sicherung,
// Wiederherstellung und Kopie aufbereiten. Nur Text, keine Zugriffe.
//
// Gesichert wird der ganze Teilbaum: das Objekt selbst, CN=Machine und
// CN=User und darunter die Softwareverteilung (Class Store). Eingabe ist die
// Ausgabe von "ldbsearch ... '*' nTSecurityDescriptor".
#ifndef ICE2K_GPOBACKUP_H
#define ICE2K_GPOBACKUP_H

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

namespace gpobackup {

typedef std::vector<std::pair<std::string, std::string> > Attrs;   // Name -> ": wert" bzw. ":: base64"
struct Record { std::string dn; Attrs attrs; };

inline std::string low(std::string s) { for (char& c : s) c = (char)tolower((unsigned char)c); return s; }
inline std::string trim(std::string s) {
	while (!s.empty() && isspace((unsigned char)s.back())) s.pop_back();
	size_t i = 0; while (i < s.size() && isspace((unsigned char)s[i])) i++;
	return s.substr(i);
}
inline int depth(const std::string& dn) {
	int n = 1;
	for (size_t i = 0; i < dn.size(); i++) { if (dn[i] == '\\') i++; else if (dn[i] == ',') n++; }
	return n;
}

// Eltern vor Kindern, Folgezeilen zusammengefügt
inline std::vector<Record> parse(const std::string& ldif) {
	std::vector<std::string> lines;
	for (size_t a = 0; a < ldif.size();) {
		size_t e = ldif.find('\n', a);
		if (e == std::string::npos) e = ldif.size();
		std::string l = ldif.substr(a, e - a);
		if (!l.empty() && l.back() == '\r') l.pop_back();
		if (!l.empty() && l[0] == ' ' && !lines.empty()) lines.back() += l.substr(1); else lines.push_back(l);
		a = e + 1;
	}
	std::vector<Record> out;
	Record r;
	auto flush = [&] { if (!r.dn.empty()) out.push_back(r); r = Record(); };
	for (auto& l : lines) {
		if (l.empty()) { flush(); continue; }
		if (l[0] == '#') continue;
		size_t c = l.find(':');
		if (c == std::string::npos) continue;
		const std::string name = l.substr(0, c);
		if (low(name) == "dn") { flush(); r.dn = trim(l.substr(c + 1)); }
		else r.attrs.push_back({ name, l.substr(c) });
	}
	flush();
	std::stable_sort(out.begin(), out.end(), [](const Record& a, const Record& b) { return depth(a.dn) < depth(b.dn); });
	return out;
}

inline std::string first(const Record& r, const std::string& attr) {     // nur Klartextwerte
	for (auto& a : r.attrs) if (low(a.first) == low(attr) && a.second.compare(0, 2, "::") != 0) return trim(a.second.substr(1));
	return "";
}
inline std::string rawLine(const Record& r, const std::string& attr) {
	for (auto& a : r.attrs) if (low(a.first) == low(attr)) return a.first + a.second + "\n";
	return "";
}

// Vom Verzeichnis selbst vergeben
inline bool systemAttr(const std::string& name) {
	static const char* const t[] = { "whencreated", "whenchanged", "usncreated", "usnchanged", "objectguid", "objectsid", "name", "distinguishedname",
		"instancetype", "dscorepropagationdata", "systemflags", "iscriticalsystemobject", "objectcategory", "replpropertymetadata", "structuralobjectclass" };
	for (auto x : t) if (low(name) == x) return true;
	return false;
}

inline std::string replaceAll(std::string s, const std::string& from, const std::string& to) {   // ohne Groß/Klein
	if (from.empty() || low(from) == low(to)) return s;
	std::string l = low(s);
	const std::string f = low(from);
	for (size_t p = 0; (p = l.find(f, p)) != std::string::npos; p += to.size()) { s.replace(p, from.size(), to); l.replace(p, from.size(), low(to)); }
	return s;
}

// Datensätze unterhalb von CN=Machine/CN=User (Tiefe des Objekts + 2 und mehr)
inline bool isPayload(const Record& r, const std::string& gpoDn) { return depth(r.dn) >= depth(gpoDn) + 2; }

inline std::string addRecord(const Record& r) {
	std::string o = "dn: " + r.dn + "\nchangetype: add\n";
	for (auto& a : r.attrs) if (!systemAttr(a.first)) o += a.first + a.second + "\n";
	return o + "\n";
}

// Versionen beider Hälften über alt und neu hinaus erhöhen, sonst
// überspringen Clients das wiederhergestellte Objekt.
inline unsigned long nextVersion(unsigned long a, unsigned long b) {
	const unsigned long m = std::max(a & 0xFFFF, b & 0xFFFF) + 1, u = std::max((a >> 16) & 0xFFFF, (b >> 16) & 0xFFFF) + 1;
	return ((u & 0xFFFF) << 16) | (m & 0xFFFF);
}

} // namespace gpobackup

#endif
