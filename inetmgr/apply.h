// apply.h -- Änderungen an /etc/apache2 als Ganzes übernehmen: alles oder
// nichts.
#pragma once

#include <map>
#include "../common/sysrun/sysrun.h"

namespace sysrun {

struct Change {
	std::map<std::string, std::string> files;       // Pfad -> neuer Inhalt
	Args remove, enable, disable, modules, dirs;    // Dateien, Sites, Module, anzulegende Ordner
};

// Schreibt, prüft mit "apache2ctl configtest" und lädt neu. Bei einem Fehler
// wird der alte Stand wiederhergestellt; "error" nennt dann die Ursache.
bool apply(const Change& c, std::string& error);

} // namespace sysrun
