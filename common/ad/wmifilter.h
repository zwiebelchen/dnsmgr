// wmifilter.h -- WMI-Filter für Gruppenrichtlinien (ohne Oberfläche).
// Ein Filter ist ein Objekt der Klasse msWMI-Som unter
// CN=SOM,CN=WMIPolicy,CN=System; msWMI-Parm2 enthält die Abfragen:
//   "<Anzahl>;" und je Abfrage "3;<Länge Namespace>;<Länge Abfrage>;WQL;<Namespace>;<Abfrage>;"
// Am GPO verweist gPCWQLFilter darauf: "[domäne;{GUID};0]".
#pragma once
#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

namespace wmifilter {

struct Query { std::string space, text; };

// Windows zählt Zeichen in UTF-16, nicht Bytes
inline size_t units(const std::string& s) {
	size_t n = 0;
	for (unsigned char c : s) if ((c & 0xC0) != 0x80) n += c >= 0xF0 ? 2 : 1;
	return n;
}
inline std::string takeUnits(const std::string& s, size_t& pos, size_t n) {
	const size_t start = pos;
	size_t have = 0;
	while (pos < s.size()) {
		const unsigned char c = s[pos];
		if ((c & 0xC0) != 0x80) { const size_t w = c >= 0xF0 ? 2 : 1; if (have + w > n) break; have += w; }
		pos++;
	}
	return s.substr(start, pos - start);
}
inline std::string encode(const std::vector<Query>& v) {
	std::string o = std::to_string(v.size()) + ";";
	for (auto& q : v) o += "3;" + std::to_string(units(q.space)) + ";" + std::to_string(units(q.text)) + ";WQL;" + q.space + ";" + q.text + ";";
	return o;
}
// false: Aufbau nicht verstanden (dann nichts überschreiben)
inline bool decode(const std::string& s, std::vector<Query>& out) {
	out.clear();
	size_t p = 0;
	auto word = [&](std::string& w) { const size_t e = s.find(';', p); if (e == std::string::npos) return false; w = s.substr(p, e - p); p = e + 1; return true; };
	auto number = [&](size_t& n) { std::string w; if (!word(w) || w.empty() || w.size() > 6) return false; for (char c : w) if (!isdigit((unsigned char)c)) return false; n = strtoul(w.c_str(), NULL, 10); return true; };
	auto exact = [&](std::string& w, size_t n) { w = takeUnits(s, p, n); if (units(w) != n || p >= s.size() || s[p] != ';') return false; p++; return true; };
	size_t count;
	if (!number(count)) return false;
	for (size_t i = 0; i < count; i++) {
		size_t kind, ls, lq;
		std::string lang;
		Query q;
		if (!number(kind) || !number(ls) || !number(lq) || !word(lang) || !exact(q.space, ls) || !exact(q.text, lq)) { out.clear(); return false; }
		out.push_back(q);
	}
	return p == s.size();
}

inline std::string link(const std::string& domain, const std::string& id) { return "[" + domain + ";" + id + ";0]"; }
inline std::string linkedId(const std::string& v) {
	const size_t a = v.find(';'), b = a == std::string::npos ? a : v.find(';', a + 1);
	return v.empty() || v[0] != '[' || b == std::string::npos ? "" : v.substr(a + 1, b - a - 1);
}

// grobe Prüfung vor dem Speichern; ob die Klasse existiert, weiß nur der Client
inline std::string problem(const Query& q) {
	std::string t;
	for (char c : q.text) t += (char)tolower((unsigned char)c);
	size_t a = t.find_first_not_of(" \t");
	if (q.space.empty()) return "Der Namespace fehlt. Üblich ist root\\CIMv2.";
	if (a == std::string::npos) return "Die Abfrage fehlt.";
	if (t.compare(a, 7, "select ") || t.find(" from ") == std::string::npos) return "Eine Abfrage beginnt mit SELECT und nennt nach FROM eine Klasse, zum Beispiel:\nSELECT * FROM Win32_OperatingSystem WHERE ProductType = \"1\"";
	int quotes = 0;
	for (char c : t) quotes += c == '"';
	if (quotes % 2) return "In der Abfrage fehlt ein Anführungszeichen.";
	return "";
}

} // namespace wmifilter
