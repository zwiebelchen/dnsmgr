// savedquery.h -- gespeicherte Abfragen aus "Active Directory-Benutzer und
// -Computer" (ab Windows Server 2003), ohne GUI: Ablage und Filterbau.
//
// Wie im Original gehören sie dem Benutzer, nicht der Domäne. Datei:
// ~/.config/ice2k/gespeicherte-abfragen, eine Zeile je Eintrag, Felder mit
// Tabulator getrennt:
//
//     F <Pfad>
//     Q <Ordner> <Name> <Beschreibung> <Stamm> <0|1 Untercontainer> <Filter> <Formular>
//
// "Formular" sind die Angaben aus "Abfrage definieren", damit sich eine
// Abfrage wieder bearbeiten lässt; leer bei einem selbst geschriebenen Filter.
#ifndef ICE2K_SAVEDQUERY_H
#define ICE2K_SAVEDQUERY_H

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>
#include <vector>

namespace savedquery {

struct Query {
	std::string folder, name, description, base;   // base leer: ganze Domäne
	bool recursive = true;
	std::string filter, form;
};

struct Store {
	std::vector<std::string> folders;              // "Vertrieb/Alt"
	std::vector<Query> queries;
	bool hasFolder(const std::string& f) const { return std::find(folders.begin(), folders.end(), f) != folders.end(); }
	Query* find(const std::string& folder, const std::string& name) {
		for (auto& q : queries) if (q.folder == folder && q.name == name) return &q;
		return nullptr;
	}
	bool taken(const std::string& folder, const std::string& name) {
		return find(folder, name) || hasFolder(folder.empty() ? name : folder + "/" + name);
	}
};

inline bool under(const std::string& path, const std::string& folder) {
	return path == folder || path.compare(0, folder.size() + 1, folder + "/") == 0;
}
inline void removeFolder(Store& s, const std::string& f) {
	s.folders.erase(std::remove_if(s.folders.begin(), s.folders.end(), [&](const std::string& x) { return under(x, f); }), s.folders.end());
	s.queries.erase(std::remove_if(s.queries.begin(), s.queries.end(), [&](const Query& q) { return under(q.folder, f); }), s.queries.end());
}
inline void renameFolder(Store& s, const std::string& from, const std::string& to) {
	for (auto& x : s.folders) if (under(x, from)) x = to + x.substr(from.size());
	for (auto& q : s.queries) if (under(q.folder, from)) q.folder = to + q.folder.substr(from.size());
}

inline std::string esc(const std::string& s) {
	std::string o;
	for (char c : s) { if (c == '\t') o += "\\t"; else if (c == '\n') o += "\\n"; else if (c == '\\') o += "\\\\"; else if (c != '\r') o += c; }
	return o;
}
inline std::vector<std::string> fields(const std::string& line) {
	std::vector<std::string> v(1);
	for (size_t i = 0; i < line.size(); i++) {
		if (line[i] == '\t') v.emplace_back();
		else if (line[i] == '\\' && i + 1 < line.size()) { char c = line[++i]; v.back() += c == 't' ? '\t' : c == 'n' ? '\n' : c; }
		else v.back() += line[i];
	}
	return v;
}

inline std::string renderQuery(const Query& q) {
	return "Q\t" + esc(q.folder) + "\t" + esc(q.name) + "\t" + esc(q.description) + "\t" + esc(q.base) + "\t" +
	       (q.recursive ? "1" : "0") + "\t" + esc(q.filter) + "\t" + esc(q.form) + "\n";
}
inline std::string render(const Store& s) {
	std::string o = "# Gespeicherte Abfragen (ice2k, Active Directory-Benutzer und -Computer)\n";
	for (auto& f : s.folders) o += "F\t" + esc(f) + "\n";
	for (auto& q : s.queries) o += renderQuery(q);
	return o;
}
inline Store parse(const std::string& text) {
	Store s;
	size_t a = 0;
	while (a < text.size()) {
		size_t e = text.find('\n', a);
		if (e == std::string::npos) e = text.size();
		auto v = fields(text.substr(a, e - a));
		a = e + 1;
		if (v[0] == "F" && v.size() >= 2 && !v[1].empty() && !s.hasFolder(v[1])) s.folders.push_back(v[1]);
		if (v[0] == "Q" && v.size() >= 7 && !v[2].empty() && !v[6].empty()) {
			Query q;
			q.folder = v[1]; q.name = v[2]; q.description = v[3]; q.base = v[4]; q.recursive = v[5] != "0"; q.filter = v[6];
			if (v.size() > 7) q.form = v[7];
			if (!s.find(q.folder, q.name)) s.queries.push_back(q);
		}
	}
	for (auto& q : s.queries) {    // ein verlorener Ordner soll keine Abfragen verstecken
		for (size_t p = 0; !q.folder.empty() && p != std::string::npos;) {
			p = q.folder.find('/', p + 1);
			std::string f = q.folder.substr(0, p);
			if (!s.hasFolder(f)) s.folders.push_back(f);
		}
	}
	std::sort(s.folders.begin(), s.folders.end());
	return s;
}

// ---- "Abfrage definieren" ----------------------------------------------
enum Kind { USERS, COMPUTERS, GROUPS, CUSTOM };
enum Op { NONE, STARTS, ENDS, IS, IS_NOT, PRESENT, ABSENT, OP_COUNT };
inline const char* opText(int op) {
	static const char* const t[] = { "", "Beginnt mit", "Endet mit", "Ist (genau)", "Ist nicht", "Vorhanden", "Nicht vorhanden" };
	return t[op];
}
struct Form {
	int kind = USERS;
	int nameOp = NONE, descOp = NONE;
	std::string name, desc, custom;
	bool disabled = false, neverExpires = false;
	int days = 0;                  // Tage seit der letzten Anmeldung, 0 = egal
};

inline std::string value(const std::string& v) {
	std::string o;
	for (unsigned char c : v) { if (c == '(' || c == ')' || c == '*' || c == '\\') { char b[4]; snprintf(b, sizeof(b), "\\%02x", c); o += b; } else o += (char)c; }
	return o;
}
inline std::string condition(const char* attr, int op, const std::string& v) {
	const std::string a = std::string("(") + attr + "=", x = value(v);
	switch (op) {
	case STARTS: return x.empty() ? "" : a + x + "*)";
	case ENDS: return x.empty() ? "" : a + "*" + x + ")";
	case IS: return x.empty() ? "" : a + x + ")";
	case IS_NOT: return x.empty() ? "" : "(!" + a + x + "))";
	case PRESENT: return a + "*)";
	case ABSENT: return "(!" + a + "*))";
	default: return "";
	}
}
inline std::string buildFilter(const Form& f) {
	if (f.kind == CUSTOM) return f.custom;
	std::string o = f.kind == USERS ? "(&(objectCategory=person)(objectClass=user)" : f.kind == COMPUTERS ? "(&(objectClass=computer)" : "(&(objectClass=group)";
	o += condition("name", f.nameOp, f.name) + condition("description", f.descOp, f.desc);
	if (f.kind != GROUPS && f.disabled) o += "(userAccountControl:1.2.840.113556.1.4.803:=2)";
	if (f.kind == USERS && f.neverExpires) o += "(userAccountControl:1.2.840.113556.1.4.803:=65536)";
	if (f.kind == USERS && f.days > 0) o += "(lastLogonTimestamp<=%TAGE" + std::to_string(f.days) + "%)";
	return o + ")";
}
// %TAGE90% wird erst beim Ausführen eingesetzt, sonst gälte "vor 90 Tagen"
// für immer ab dem Tag, an dem die Abfrage angelegt wurde.
inline std::string expand(std::string f, time_t now = time(nullptr)) {
	for (size_t p; (p = f.find("%TAGE")) != std::string::npos;) {
		size_t e = f.find('%', p + 1);
		if (e == std::string::npos) break;
		long long d = atoll(f.c_str() + p + 5);
		f.replace(p, e - p + 1, std::to_string(((long long)now - d * 86400 + 11644473600LL) * 10000000LL));
	}
	return f;
}
inline bool validFilter(const std::string& f) {   // Klammern ausgeglichen, nichts dahinter
	int d = 0;
	if (f.size() < 4 || f[0] != '(') return false;
	for (size_t i = 0; i < f.size(); i++) {
		if (f[i] == '\n' || f[i] == '\r') return false;
		if (f[i] == '\\') { i += 2; continue; }
		if (f[i] == '(') d++; else if (f[i] == ')' && --d < 0) return false;
		if (d == 0 && i + 1 < f.size()) return false;
	}
	return d == 0;
}
inline std::string renderForm(const Form& f) {
	if (f.kind == CUSTOM) return "";
	return std::to_string(f.kind) + "\t" + std::to_string(f.nameOp) + "\t" + esc(f.name) + "\t" + std::to_string(f.descOp) + "\t" + esc(f.desc) + "\t" +
	       (f.disabled ? "1" : "0") + "\t" + (f.neverExpires ? "1" : "0") + "\t" + std::to_string(f.days);
}
inline Form parseForm(const Query& q) {
	Form f;
	if (q.form.empty()) { if (!q.filter.empty()) { f.kind = CUSTOM; f.custom = q.filter; } return f; }
	auto v = fields(q.form);
	if (v.size() < 8) { f.kind = CUSTOM; f.custom = q.filter; return f; }
	auto num = [&](int i, int max) { int n = atoi(v[i].c_str()); return n < 0 || n > max ? 0 : n; };
	f.kind = num(0, GROUPS); f.nameOp = num(1, OP_COUNT - 1); f.name = v[2]; f.descOp = num(3, OP_COUNT - 1); f.desc = v[4];
	f.disabled = v[5] == "1"; f.neverExpires = v[6] == "1"; f.days = num(7, 36500);
	if (buildFilter(f) != q.filter) { f = Form(); f.kind = CUSTOM; f.custom = q.filter; }   // Datei von Hand geändert
	return f;
}

} // namespace savedquery

#endif
