// edition.h -- systemweiter Versionsschalter: Windows 2000 bis Server 2025
//
// Eine Datei für alle Programme, /etc/ice2k/edition (optional; die Pakete
// legen sie auskommentiert an, packaging/edition.template):
//
//     windows=srv03       Aussehen (Anmeldung ...) und, wenn nicht anders
//                         angegeben, auch der Funktionsumfang
//     exchange=2003       Exchange-Nachbau: 2000 oder 2003
//     tools=srv03r2       Funktionsumfang der Verwaltungsprogramme
//
// "#" leitet einen Kommentar ein, auch hinter einem Wert.
// Beides ist getrennt einstellbar, z.B. Aussehen von 2000 mit den
// Funktionen von 2003. Zum Ausprobieren gehen die Umgebungsvariablen
// ICE2K_WINDOWS und ICE2K_TOOLS vor. Fehlt alles, gilt Windows 2000.
//
// Programme fragen nicht "ist es 2003?", sondern "mindestens 2003":
//
//     if (ice2kedition::tools() >= ice2kedition::Srv03) ...
//
// So gilt eine Funktion automatisch auch für alle späteren Versionen.
// ice2k selbst (libi2kbrand) liest "windows=" ebenfalls; dort geht die Wahl
// des Benutzers in ~/.foxrc/Desktop vor. Header-only.
#ifndef ICE2K_EDITION_H
#define ICE2K_EDITION_H

#include <cstdlib>
#include <fstream>
#include <string>

namespace ice2kedition {

static const char* const EDITION_FILE = "/etc/ice2k/edition";

// Zeitlich geordnet -- mit < und >= vergleichbar.
enum Version { Win2k, Srv03, Srv03R2, Srv08, Srv08R2, Srv12, Srv12R2, Srv16, Srv19, Srv22, Srv25 };

struct VersionInfo { Version version; const char* key; const char* name; };

inline const VersionInfo* versionTable(int& count) {
	static const VersionInfo t[] = {
		{ Win2k,   "2k",      "Windows 2000 Server" },
		{ Srv03,   "srv03",   "Windows Server 2003" },
		{ Srv03R2, "srv03r2", "Windows Server 2003 R2" },
		{ Srv08,   "srv08",   "Windows Server 2008" },
		{ Srv08R2, "srv08r2", "Windows Server 2008 R2" },
		{ Srv12,   "srv12",   "Windows Server 2012" },
		{ Srv12R2, "srv12r2", "Windows Server 2012 R2" },
		{ Srv16,   "srv16",   "Windows Server 2016" },
		{ Srv19,   "srv19",   "Windows Server 2019" },
		{ Srv22,   "srv22",   "Windows Server 2022" },
		{ Srv25,   "srv25",   "Windows Server 2025" },
	};
	count = (int)(sizeof(t) / sizeof(t[0]));
	return t;
}

// Kleinschreibung, ohne Leerzeichen und Anführungszeichen.
inline std::string normalized(const std::string& v) {
	std::string s;
	for (char c : v)
		if (c != ' ' && c != '\t' && c != '\r' && c != '"') s += (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
	return s;
}

// Schlüssel ("srv03r2") in eine Version. Auch "2003r2", "server2003r2"
// und "win2k3r2" gehen. false bei unbekanntem Wert.
inline bool parse(const std::string& value, Version& out) {
	std::string s = normalized(value);
	const char* prefixes[] = { "windows", "server", "srv", "win" };
	int n = 0;
	const VersionInfo* t = versionTable(n);
	for (int i = 0; i < n; i++) if (s == t[i].key) { out = t[i].version; return true; }
	for (const char* p : prefixes) {
		std::string pre = p;
		if (s.compare(0, pre.size(), pre) == 0) s = s.substr(pre.size());
	}
	if (s == "2000" || s == "2k") { out = Win2k; return true; }
	if (s.compare(0, 2, "2k") == 0) s = "20" + std::string(s.size() > 2 && s[2] >= '3' && s[2] <= '9' ? "0" : "") + s.substr(2);
	if (s.compare(0, 2, "20") != 0) return false;
	s = "srv" + s.substr(2);
	for (int i = 0; i < n; i++) if (s == t[i].key) { out = t[i].version; return true; }
	return false;
}

inline const char* key(Version v)  { int n; return versionTable(n)[(int)v].key; }
inline const char* name(Version v) { int n; return versionTable(n)[(int)v].name; }

// Wert eines Schlüssels aus der Datei; leer, wenn nicht gesetzt.
inline std::string readKey(const std::string& wanted, const char* path = EDITION_FILE) {
	std::ifstream f(path);
	std::string line;
	while (std::getline(f, line)) {
		std::string s = normalized(line.substr(0, line.find('#')));
		if (s.compare(0, wanted.size() + 1, wanted + "=") == 0) return s.substr(wanted.size() + 1);
	}
	return "";
}

// Aussehen
inline Version windows(const char* path = EDITION_FILE) {
	Version v = Win2k;
	const char* env = getenv("ICE2K_WINDOWS");
	if (env && parse(env, v)) return v;
	parse(readKey("windows", path), v);
	return v;
}

// Funktionsumfang der Verwaltungsprogramme: "tools=", sonst "windows="
inline Version tools(const char* path = EDITION_FILE) {
	Version v = Win2k;
	const char* env = getenv("ICE2K_TOOLS");
	if (env && parse(env, v)) return v;
	if (parse(readKey("tools", path), v)) return v;
	return windows(path);
}

// Exchange-Version (exchange=2000|2003): Outlook Web Access, System-Manager,
// Installations-Assistent. Unabhängig von der Windows-Version, denn
// Exchange 2003 lief auch auf Windows 2000. Ohne Eintrag 2000.
inline int exchange(const char* path = EDITION_FILE) {
	const char* env = getenv("ICE2K_EXCHANGE");
	std::string s = normalized(env ? env : readKey("exchange", path));
	return s == "2003" || s == "2k3" || s == "srv03" ? 2003 : 2000;
}

} // namespace ice2kedition

#endif
