// sysrun.h -- Befehle ausführen und Änderungen an /etc/apache2 als Ganzes
// übernehmen: alles oder nichts. Bewusst außerhalb der FOX-Klassen, dort
// verdeckt FXTopWindow::close() die Systemfunktion.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace sysrun {

typedef std::vector<std::string> Args;

int run(Args args, std::string& out, bool root);
inline int run(const Args& args, bool root) { std::string o; return run(args, o, root); }
void detach(const Args& args);                      // starten und vergessen
bool readFile(const std::string& path, std::string& out);

struct Change {
	std::map<std::string, std::string> files;       // Pfad -> neuer Inhalt
	Args remove, enable, disable, modules, dirs;    // Dateien, Sites, Module, anzulegende Ordner
};

// Schreibt, prüft mit "apache2ctl configtest" und lädt neu. Bei einem Fehler
// wird der alte Stand wiederhergestellt; "error" nennt dann die Ursache.
bool apply(const Change& c, std::string& error);

} // namespace sysrun
