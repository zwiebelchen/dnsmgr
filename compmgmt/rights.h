// rights.h -- wer einen freigegebenen Ordner lesen oder ändern darf
//
// Ohne FOX. Hinter den drei Stufen "Kein Zugriff", "Lesen" und "Ändern"
// stehen POSIX-ACLs mit Vererbung (setfacl). Samba zeigt sie Windows als
// Rechte an. Geprüft mit test_rights.cpp.
#ifndef ICE2K_RIGHTS_H
#define ICE2K_RIGHTS_H

#include <cstdlib>
#include <strings.h>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace rights {

enum Access { NONE = 0, READ = 1, CHANGE = 2 };
struct Entry { bool group = true; std::string name; int access = CHANGE; };
struct Rights {
	std::vector<Entry> entries;
	int others = NONE;
	bool operator==(const Rights& o) const {
		if (others != o.others || entries.size() != o.entries.size()) return false;
		for (size_t i = 0; i < entries.size(); i++)
			if (entries[i].group != o.entries[i].group || entries[i].name != o.entries[i].name || entries[i].access != o.entries[i].access) return false;
		return true;
	}
};
// Als root ausführen; 0 = gelungen
typedef std::function<int(const std::vector<std::string>& args, std::string& out)> Runner;

inline int access(const std::string& rwx) { return rwx.find('w') != std::string::npos ? CHANGE : rwx.find('r') != std::string::npos ? READ : NONE; }

// getfacl schreibt Sonderzeichen als \040 und den Backslash doppelt
inline std::string unescape(const std::string& s) {
	std::string o;
	for (size_t i = 0; i < s.size(); i++) {
		if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == '\\') { o += '\\'; i++; }
		else if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '3') { o += (char)strtol(s.substr(i + 1, 3).c_str(), nullptr, 8); i += 3; }
		else o += s[i];
	}
	return o;
}

// Ausgabe von "getfacl -pE ORDNER" auswerten. Besitzer und Maske stehen nicht
// in der Liste; die besitzende Gruppe nur, wenn sie Rechte hat.
inline Rights parse(const std::string& text) {
	Rights r;
	std::string owner;
	int own = NONE;
	std::istringstream in(text);
	for (std::string l; std::getline(in, l);) {
		if (l.compare(0, 9, "# group: ") == 0) { owner = unescape(l.substr(9)); continue; }
		if (l.empty() || l[0] == '#' || l.compare(0, 8, "default:") == 0) continue;
		const size_t a = l.find(':'), b = l.rfind(':');
		if (a == std::string::npos || a == b) continue;
		const std::string kind = l.substr(0, a), name = unescape(l.substr(a + 1, b - a - 1));
		const int acc = access(l.substr(b + 1, 3));
		if (kind == "other") r.others = acc;
		else if ((kind == "user" && !name.empty()) || kind == "group") {
			Entry e;
			e.group = kind == "group"; e.name = name.empty() ? owner : name; e.access = acc;
			if (acc == NONE || (name.empty() && e.name == "root")) continue;
			if (name.empty()) own = acc;
			bool known = false;
			for (auto& x : r.entries) if (x.group == e.group && x.name == e.name) { known = true; if (e.access > x.access) x.access = e.access; }
			if (!known) r.entries.push_back(e);
		}
	}
	// Von apply gesetzt: besitzende Gruppe und alle anderen dürfen dasselbe
	if (own == r.others) for (size_t i = 0; i < r.entries.size(); i++) if (r.entries[i].group && r.entries[i].name == owner) { r.entries.erase(r.entries.begin() + i); break; }
	return r;
}

// Regeln für setfacl. ids: Kennung zu jedem Eintrag (UID oder GID).
// "Alle anderen" steht in g:: und o::, denn die besitzende Gruppe ist die
// Hauptgruppe der Domänenbenutzer. Mit g::--- käme keiner von ihnen bis o::.
// Dateien bekommen "X" (ausführbar nur, wenn sie es schon waren).
inline std::string spec(const Rights& r, const std::vector<std::string>& ids, bool dir) {
	const char* const P[] = { "---", dir ? "r-x" : "r-X", dir ? "rwx" : "rwX" };
	std::string a = std::string("u::") + P[CHANGE] + ",g::" + P[r.others] + ",o::" + P[r.others] + ",m::" + P[CHANGE], d = a;
	for (size_t i = 0; i < r.entries.size(); i++) a += std::string(r.entries[i].group ? ",g:" : ",u:") + ids[i] + ":" + P[r.entries[i].access];
	if (!dir) return a;
	d = a;
	for (size_t p = 0; (p = d.find(',', p)) != std::string::npos; p += 3) d.insert(p + 1, "d:");
	return a + ",d:" + d;
}

inline bool load(const Runner& run, const std::string& path, Rights& r, std::string& error) {
	std::string out;
	if (run({ "getfacl", "-pE", "--", path }, out) != 0) { error = out; return false; }
	r = parse(out);
	return true;
}

// Ordner anlegen, falls er fehlt, und Rechte setzen. all: auch für alles darunter.
// everyone: Gruppe, in der alle Benutzer sind.
inline bool apply(const Runner& run, const std::string& path, const Rights& r, bool all, const std::string& everyone, std::string& error) {
	std::string out;
	std::vector<std::string> ids;
	for (auto& e : r.entries) {
		if (run({ "getent", e.group ? "group" : "passwd", e.name }, out) != 0) {
			error = std::string(e.group ? "Die Gruppe " : "Der Benutzer ") + e.name + " ist auf diesem Server nicht bekannt.\nIst er Mitglied der Domäne, und läuft winbind?";
			return false;
		}
		// name:x:ID:...
		size_t a = out.find(':'); a = a == std::string::npos ? a : out.find(':', a + 1);
		if (a == std::string::npos) { error = "Unerwartete Antwort von getent für " + e.name + "."; return false; }
		ids.push_back(out.substr(a + 1, out.find_first_of(":\n", a + 1) - a - 1));
	}
	if (run({ "mkdir", "-p", "--", path }, out) != 0) { error = out; return false; }
	const std::string dir = spec(r, ids, true);
	if (r.others != NONE && run(all ? std::vector<std::string>{ "find", path, "-xdev", "-name", ".shadowcopy", "-prune", "-o", "-exec", "chgrp", "-h", "--", everyone, "{}", "+" }
	                                : std::vector<std::string>{ "chgrp", "--", everyone, path }, out) != 0) { error = out; return false; }
	if (run({ "setfacl", "--set", dir, "--", path }, out) != 0) { error = out; return false; }
	if (!all) return true;
	if (run({ "find", path, "-xdev", "-mindepth", "1", "-name", ".shadowcopy", "-prune", "-o", "-type", "d", "-exec", "setfacl", "--set", dir, "--", "{}", "+" }, out) != 0 ||
	    // zweimal, denn mit --set ginge das Ausführungsrecht verloren
	    run({ "find", path, "-xdev", "-name", ".shadowcopy", "-prune", "-o", "-type", "f", "-exec", "setfacl", "-b", "--", "{}", "+" }, out) != 0 ||
	    run({ "find", path, "-xdev", "-name", ".shadowcopy", "-prune", "-o", "-type", "f", "-exec", "setfacl", "-m", spec(r, ids, false), "--", "{}", "+" }, out) != 0) {
		error = out;
		return false;
	}
	return true;
}

// Oberordner der Basisordner: Jeder darf hinein und einen Ordner anlegen,
// fremde Ordner aber weder öffnen noch löschen. group: alle Benutzer der Domäne.
inline bool applyHomes(const Runner& run, const std::string& path, const std::string& group, std::string& error) {
	std::string out;
	if (run({ "mkdir", "-p", "--", path }, out) != 0 || run({ "setfacl", "-b", "--", path }, out) != 0 || run({ "chgrp", "--", group, path }, out) != 0 ||
	    run({ "chmod", "1770", "--", path }, out) != 0 || run({ "setfacl", "-d", "-m", "u::rwx,g::---,o::---", "--", path }, out) != 0) { error = out; return false; }
	return true;
}

// Basisordner und alles darin wieder dem Benutzer geben, nach dem sie heißen.
// users: bekannte Benutzer, auch als DOMÄNE\name. done: berichtigte Ordner.
inline bool fixOwners(const Runner& run, const std::string& path, const std::vector<std::string>& users, std::vector<std::string>& done, std::string& error) {
	std::string out;
	if (run({ "find", path, "-mindepth", "1", "-maxdepth", "1", "-type", "d", "-printf", "%f\n" }, out) != 0) { error = out; return false; }
	std::istringstream in(out);
	for (std::string dir; std::getline(in, dir);) for (auto& u : users) {
		const std::string name = u.substr(u.rfind('\\') == std::string::npos ? 0 : u.rfind('\\') + 1);
		if (strcasecmp(name.c_str(), dir.c_str()) != 0) continue;
		if (run({ "chown", "-R", "-h", "--", u, path + "/" + dir }, out) != 0 || run({ "chmod", "700", "--", path + "/" + dir }, out) != 0) { error = out; return false; }
		done.push_back(dir);
		break;
	}
	return true;
}

// Ordner, deren Rechte niemand hier ändern soll
inline bool systemPath(const std::string& p) {
	if (p.empty() || p[0] != '/' || p == "/" || p.find("/../") != std::string::npos || (p.size() > 2 && p.compare(p.size() - 3, 3, "/..") == 0)) return true;
	for (const char* s : { "/bin", "/boot", "/dev", "/etc", "/lib", "/lib64", "/proc", "/root", "/run", "/sbin", "/sys", "/usr", "/var/lib", "/var/log", "/var/spool/cups" })
		if (p == s || p.compare(0, std::string(s).size() + 1, std::string(s) + "/") == 0) return true;
	for (const char* s : { "/home", "/srv", "/var", "/opt", "/mnt", "/media", "/tmp" }) if (p == s) return true;
	return false;
}

} // namespace rights
#endif
