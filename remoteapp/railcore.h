// railcore.h -- RemoteApp (weston-rail) ohne Oberfläche: die Liste der
// veröffentlichten Programme (/etc/weston-rail/apps.conf), .rdp-Dateien,
// der Port des Brokers und die Skripte zum Einrichten.
#pragma once

#include <string>
#include <vector>

namespace rail {

struct App {
	std::string name;        // so fordert der Client es an: ||name
	std::string title, command, icon, group, allowedGroups;
	bool restrictGroups = false;
	bool clientArguments = false;
	int first = 0, last = 0; // Zeilen des Abschnitts in der Datei
};

struct AppGroup { std::string name, allowedGroups; };

// Behält Kommentare und unbekannte Einträge: Geändert werden nur die
// Zeilen des betroffenen Abschnitts.
class AppsFile {
	std::vector<std::string> lines;
	void parse();
public:
	std::vector<App> apps;
	std::string workspaceName, address, webGroups, rdpGroups;
	std::vector<AppGroup> groups;
	bool restrictWeb = false, restrictRdp = false, requireAppGroups = false;
	bool policyConfigured() const;
	// RDP-Anmeldung am Sitzungshost; vor setAccess setzen
	void setAccess(bool restrictWeb, const std::string& webGroups, bool requireAppGroups, const std::vector<AppGroup>& groups);
	explicit AppsFile(const std::string& text = "");
	std::string text() const;
	bool has(const std::string& name) const;
	void add(const App& a);
	void replace(size_t index, const App& a);
	void remove(size_t index);
	void setWorkspace(const std::string& key, const std::string& value);
};
std::string checkApp(const App& a);                 // "" oder was nicht stimmt
// Startmenüeintrag (.desktop) -> Programm; false bei ausgeblendeten,
// Terminal- und Verwaltungsprogrammen. Der Befehl kann noch ohne Pfad sein.
bool parseDesktop(const std::string& text, App& a);
std::string makeName(const std::string& title);     // "Mein Büro" -> "mein-buero"

// "--name=x --port=3390" -> 3390; ohne Angabe 3389
int portFromArgs(const std::string& args);
std::string argsWithPort(const std::string& args, int port);
// BROKER_ARGS aus "systemctl show -p Environment"
std::string brokerArgs(const std::string& environment);
std::string dropIn(const std::string& args);
// Adresse des Arbeitsbereichs nach einem Portwechsel; leer = nicht ändern
std::string adjustAddress(const std::string& address, const std::string& host, int oldPort, int newPort);
// Wer lauscht auf dem Port? Ausgabe von "ss -tlnpH"
std::string listener(const std::string& ss, int port);

std::string rdpFile(const App& a, const std::string& host, int port);

// --- Web Access hinter Apache ---
// Der Webzugang lauscht nur auf 127.0.0.1 und benutzt feste Pfade ab "/".
// Er braucht deshalb einen eigenen Namen (vhost), kein Unterverzeichnis.
extern const char* const WEB_SITE;         // /etc/apache2/sites-available/...
struct WebSite {
	std::string host;
	int port = 443, backend = 8081;
	std::string cert, key;
	bool redirect = true;                  // http:// auf https:// umleiten
	std::string url() const { return "https://" + host + (port == 443 ? "" : ":" + std::to_string(port)) + "/"; }
};
extern const char* const WEB_CERT;         // vom Programm ausgestellt
extern const char* const WEB_KEY;
std::string webSite(const WebSite& w);
bool readWebSite(const std::string& text, WebSite& w);    // false: keine Datei von uns
std::string checkHost(const std::string& host);           // "" oder was nicht stimmt
int backendPort(const std::string& execStart);            // aus "systemctl show -p ExecStart"
// bash; Eingabe: Text der Site. Argumente: Name, Anschluss, ca|own|file, Zertifikat, Schlüssel
extern const char* const PUBLISH;
extern const char* const UNPUBLISH;

extern const char* const INSTALL_SERVER;   // Broker, Arbeitsbereich, Sitzungsverwaltung
extern const char* const INSTALL_WEB;      // Webzugang samt guacd

} // namespace rail
