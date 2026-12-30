// worker.h -- die Python-Worker der Verwaltungsprogramme aufrufen
//
// Ein Worker liest eine JSON-Anfrage von der Standardeingabe, prüft sie selbst
// und antwortet mit {"ok": true, "result": ...} oder {"ok": false, "error": ...}.
// Kennwörter stehen nur in dieser Eingabe, nie in einer Befehlszeile.
// Besteht eine Verbindung mit einem anderen Computer (../remote), läuft der
// Worker dort; das Paket muss dann auch dort installiert sein.
#pragma once

#include <string>
#include <vector>
#include <boost/json.hpp>
#include "mmc3.h"

namespace worker {

namespace json = boost::json;

struct Reply {
	bool ok = false;
	json::value v;
	std::string error;
};

struct Where {
	std::string tool;                     // Ordner unter /usr/lib/ice2k, z.B. "clustermgr"
	std::string script = "worker.py";
	std::string package;                  // für die Meldung, falls er fehlt
	bool root = true;
	std::string flags = "-I";
	std::string key = "result";
};

// Ohne Fenster, blockierend
Reply run(const Where& w, const json::value& request);
// Mit Balken; meldet Fehler, wenn title nicht leer ist
Reply call(FXWindow* owner, const std::string& busy, const Where& w, const std::string& action, const json::object& data = json::object(), const std::string& title = "");

// Zugriff ohne Ausnahmen: fehlt etwas oder ist es anders, kommt der leere Wert
std::string str(const json::value& v);                        // auch Zahlen; true/false als Ja/Nein
std::string str(const json::value& v, const char* key);
bool yes(const json::value& v, const char* key);
const json::value& get(const json::value& v, const char* key);
const json::array& arr(const json::value& v, const char* key);
std::string joined(const json::value& v, const char* key, const char* sep = ", ");
json::object object(const mmc3::Values& v);                   // alle Werte als Zeichenketten
std::string pretty(const json::value& v, int depth = 0);

} // namespace worker
