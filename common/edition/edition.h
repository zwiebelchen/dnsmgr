// edition.h -- systemweiter Schalter: Windows 2000 oder Server 2003
//
// ice2k selbst (libi2kbrand) liest "windows = 2k|xp|srv03" aus
// ~/.foxrc/Desktop, also je Benutzer. Anmeldung, Startbildschirm und
// alles, was als root läuft, haben kein solches Home. Für sie gilt
// /etc/ice2k/edition mit derselben Schreibweise:
//
//     windows=srv03
//
// Fehlt die Datei oder der Wert, gilt Windows 2000. Header-only.
#ifndef ICE2K_EDITION_H
#define ICE2K_EDITION_H

#include <fstream>
#include <string>

namespace ice2kedition {

static const char* const EDITION_FILE = "/etc/ice2k/edition";

// "srv03" (auch 2003, server2003) -> true, alles andere -> Windows 2000
inline bool isServer2003(const std::string& v) {
	return v == "srv03" || v == "2003" || v == "server2003";
}

// Wert von "windows=" (Leerzeichen und Anführungszeichen egal); leer,
// wenn nicht gesetzt.
inline std::string readWindows(const char* path = EDITION_FILE) {
	std::ifstream f(path);
	std::string line;
	while (std::getline(f, line)) {
		std::string s;
		for (char c : line) if (c != ' ' && c != '\t' && c != '\r' && c != '"') s += c;
		if (s.compare(0, 8, "windows=") == 0) return s.substr(8);
	}
	return "";
}

} // namespace

#endif
