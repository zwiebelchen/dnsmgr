// Laufwerkzuordnungen (Gruppenrichtlinien-Einstellungen) nach [MS-GPPREF]:
// <GPO>\User\Preferences\Drives\Drives.xml. Der Kern ohne Oberfläche.
// Einträge, die niemand ändert, bleiben Byte für Byte, wie sie sind -- auch
// mit Filtern und Angaben, die dieser Editor nicht kennt.
#ifndef DRIVEMAPS_H
#define DRIVEMAPS_H
#include <algorithm>
#include <string>
#include <vector>

namespace drivemaps {

static const char* const CSE = "{5794DAFD-BE60-433F-88A2-1A31939AC01F}";
static const char* const TOOL = "{2EA1A81B-48E5-45E9-8BB7-A6E3AC170006}";
static const char* const ZERO = "{00000000-0000-0000-0000-000000000000}";

struct Map {
	char action = 'U';              // C erstellen, R ersetzen, U aktualisieren, D löschen
	char letter = 'V';
	std::string path, label;
	bool persistent = false;
	std::string group, groupSid;    // leer: alle Benutzer der Richtlinie
	std::string uid;
	std::string raw;                // unverändert aus der Datei; leer = neu schreiben
	bool foreign = false;           // enthält mehr, als dieser Editor zeigt
};

inline std::string escape(const std::string& s) {
	std::string o;
	for (char c : s) switch (c) {
		case '&': o += "&amp;"; break;
		case '<': o += "&lt;"; break;
		case '>': o += "&gt;"; break;
		case '"': o += "&quot;"; break;
		default: if ((unsigned char)c >= 32) o += c;
	}
	return o;
}
inline std::string unescape(std::string s) {
	static const char* const e[][2] = { { "&lt;", "<" }, { "&gt;", ">" }, { "&quot;", "\"" }, { "&apos;", "'" }, { "&amp;", "&" } };
	for (auto& x : e) for (size_t p = 0; (p = s.find(x[0], p)) != std::string::npos; p++) s.replace(p, std::string(x[0]).size(), x[1]);
	return s;
}
// Wert eines Attributs im ersten Element "<name ..." ab from
inline std::string attr(const std::string& x, const std::string& element, const std::string& name) {
	size_t a = x.find("<" + element + " ");
	if (a == std::string::npos) return "";
	size_t end = a;
	for (char q = 0; end < x.size() && (q || x[end] != '>'); end++) { if (q) { if (x[end] == q) q = 0; } else if (x[end] == '"' || x[end] == '\'') q = x[end]; }
	const std::string tag = x.substr(a, end - a);
	size_t p = tag.find(" " + name + "=");
	if (p == std::string::npos) return "";
	p += name.size() + 2;
	const char q = p < tag.size() ? tag[p] : 0;
	size_t e = tag.find(q, p + 1);
	return (q != '"' && q != '\'') || e == std::string::npos ? "" : unescape(tag.substr(p + 1, e - p - 1));
}
inline size_t count(const std::string& s, const std::string& w) { size_t n = 0; for (size_t p = 0; (p = s.find(w, p)) != std::string::npos; p += w.size()) n++; return n; }

// false: Datei vorhanden, aber nicht verstanden -- dann nicht überschreiben
inline bool parse(const std::string& xml, std::vector<Map>& out) {
	out.clear();
	if (xml.find_first_not_of(" \t\r\n") == std::string::npos) return true;
	if (xml.find("<Drives") == std::string::npos || xml.find("<!--") != std::string::npos || xml.find("<!DOCTYPE") != std::string::npos) return false;
	for (size_t p = 0; (p = xml.find("<Drive ", p)) != std::string::npos; ) {
		size_t e = xml.find("</Drive>", p);
		if (e == std::string::npos) return false;
		Map m;
		m.raw = xml.substr(p, e + 8 - p);
		p = e + 8;
		const std::string act = attr(m.raw, "Properties", "action"), let = attr(m.raw, "Properties", "letter");
		m.action = act.empty() ? 'U' : act[0];
		m.letter = let.empty() ? '?' : let[0];
		m.path = attr(m.raw, "Properties", "path");
		m.label = attr(m.raw, "Properties", "label");
		m.persistent = attr(m.raw, "Properties", "persistent") == "1";
		m.uid = attr(m.raw, "Drive", "uid");
		m.group = attr(m.raw, "FilterGroup", "name");
		m.groupSid = attr(m.raw, "FilterGroup", "sid");
		const size_t filters = count(m.raw, "<Filter") - count(m.raw, "<Filters");
		m.foreign = filters > (m.group.empty() ? 0u : 1u) || attr(m.raw, "FilterGroup", "not") == "1" || !attr(m.raw, "Properties", "userName").empty() ||
		            attr(m.raw, "Properties", "useLetter") == "0" || attr(m.raw, "Drive", "disabled") == "1" || m.letter == '?';
		out.push_back(m);
	}
	return true;
}

inline std::string serialize(const std::vector<Map>& maps, const std::string& now) {
	std::string o = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\r\n<Drives clsid=\"{8FDDCC1A-0C3C-43cd-A6B4-71A6DF20DA8C}\">";
	for (auto& m : maps) {
		if (!m.raw.empty()) { o += m.raw; continue; }
		const std::string l(1, m.letter);
		const char* image = m.action == 'C' ? "0" : m.action == 'R' ? "1" : m.action == 'D' ? "3" : "2";
		o += "<Drive clsid=\"{935D1B74-9CB8-4e3c-9914-7DD559B7A417}\" name=\"" + l + ":\" status=\"" + l + ":\" image=\"" + image +
		     "\" changed=\"" + now + "\" uid=\"" + escape(m.uid) + "\" bypassErrors=\"1\"><Properties action=\"" + std::string(1, m.action) +
		     "\" thisDrive=\"NOCHANGE\" allDrives=\"NOCHANGE\" userName=\"\" path=\"" + escape(m.path) + "\" label=\"" + escape(m.label) +
		     "\" persistent=\"" + (m.persistent ? "1" : "0") + "\" useLetter=\"1\" letter=\"" + l + "\"/>";
		if (!m.groupSid.empty())
			o += "<Filters><FilterGroup bool=\"AND\" not=\"0\" name=\"" + escape(m.group) + "\" sid=\"" + escape(m.groupSid) +
			     "\" userContext=\"1\" primaryGroup=\"0\" localGroup=\"0\"/></Filters>";
		o += "</Drive>";
	}
	return o + "</Drives>\r\n";
}

// "" = in Ordnung, sonst die Meldung
inline std::string check(const Map& m) {
	if (m.letter < 'D' || m.letter > 'Z') return "Wählen Sie einen Laufwerksbuchstaben.";
	if (m.action == 'D') return "";
	const size_t server = m.path.find('\\', 2);
	if (m.path.compare(0, 2, "\\\\") != 0 || server == std::string::npos || server == 2 || server + 1 >= m.path.size())
		return "Der Ort muss ein Netzwerkpfad sein, zum Beispiel \\\\srv2\\Vertrieb.";
	// Die Erweiterung läuft unter SYSTEM: %USERNAME% wäre das Konto des Computers.
	std::string low = m.path;
	for (char& c : low) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
	if (low.find("%username%") != std::string::npos || low.find("%benutzername%") != std::string::npos)
		return "Schreiben Sie hier %LogonUser% für den Anmeldenamen.\n%USERNAME% wäre bei Laufwerkzuordnungen das Konto des Computers.";
	return "";
}
inline const char* actionName(char a) { return a == 'C' ? "Erstellen" : a == 'R' ? "Ersetzen" : a == 'D' ? "Löschen" : "Aktualisieren"; }

} // namespace drivemaps
#endif
