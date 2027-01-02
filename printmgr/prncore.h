// prncore.h -- Datenmodell und Textverarbeitung des Druckservers, ohne
// Oberfläche. Gelesen wird über libcups (cupsread.cpp), geändert mit den
// Werkzeugen von CUPS; die Freigabe für Windows steht in der smb.conf.
#pragma once

#include <ctime>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace prn {

typedef std::vector<std::string> Strings;

struct Printer {
	std::string name, comment, location, model, uri, reasons;
	int state = 3;                 // IPP: 3 bereit, 4 druckt, 5 angehalten
	bool accepting = true, ipp = false, standard = false;
	int jobs = 0;
	std::string share;             // Freigabename in Samba, leer = nicht freigegeben
};

struct Job {
	int id = 0, state = 0, priority = 50, pages = 0;
	std::string title, user, format;
	long kbytes = 0;
	time_t created = 0;
};

struct Choice { std::string key, text; };
struct Option {
	std::string key, text, group, value;
	bool installable = false;      // Geräteausstattung, z.B. zusätzliches Fach
	std::vector<Choice> choices;
};

struct Device { std::string uri, cls, info, model, id; };
struct Driver { std::string id, maker, model; };

// Einstellungen, die nur die Eigenschaften brauchen
struct Extra {
	Strings allow, deny;           // Benutzer und @Gruppen; leer = jeder
	std::string startBanner = "none", endBanner = "none", errorPolicy = "retry-job";
};

// --- Lesen über libcups (cupsread.cpp) ---
bool printers(std::vector<Printer>& out, std::string& error);
std::vector<Job> jobs(const std::string& printer);
std::vector<Option> options(const std::string& printer);
// Vom Dienst, nicht aus der printers.conf: Die schreibt CUPS verzögert.
bool extra(const std::string& printer, Extra& x);

// --- Texte ---
std::string statusText(const Printer& p);
std::string reasonText(const std::string& reasons);
std::string reasonOf(const std::string& message);      // Kennwort aus dem Satz von CUPS, sonst leer
std::string jobStatus(const Job& j, const Printer* p = nullptr);
std::string portName(const std::string& uri);          // "IP_192.168.1.5", "USB: ..."
std::string portType(const std::string& uri);
std::string sizeText(long kbytes);
std::string decode(const std::string& uriPart);

// --- Prüfen ---
std::string checkName(const std::string& name);
std::string checkShare(const std::string& name);
std::string checkPrincipal(const std::string& name);   // Benutzer oder @Gruppe
std::string suggestName(const std::string& model);
enum Protocol { RAW, LPR, IPP, IPPS };
// Baut die Geräteadresse; error leer = in Ordnung.
std::string netUri(Protocol p, const std::string& host, const std::string& port, const std::string& queue, std::string& error);

// --- Ausgaben der CUPS-Werkzeuge ---
std::vector<Device> parseDevices(const std::string& lpinfo);   // lpinfo -l -v
std::vector<Driver> parseDrivers(const std::string& lpinfo);   // lpinfo -m

// --- smb.conf ---
std::map<std::string, std::string> shares(const std::string& conf);   // Drucker -> Freigabe
bool sharesAll(const std::string& conf);   // gibt [printers] bzw. "load printers" alles frei?
bool hasSection(const std::string& conf, const std::string& name);
// share leer = Freigabe entfernen. Beim ersten Mal werden die pauschalen
// Freigaben abgeschaltet, sonst wäre "Nicht freigegeben" gelogen.
std::string setShare(const std::string& conf, const std::string& printer, const std::string& share, const std::string& comment);

} // namespace prn
