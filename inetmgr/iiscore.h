// iiscore.h -- Websites des Internetdienste-Managers ohne Oberfläche:
// Apache-Konfiguration lesen und gezielt ändern.
//
// Die Dateien bleiben die des Administrators: Kommentare, Reihenfolge und
// alles, was das Programm nicht kennt, werden nicht angefasst. Geändert wird
// nur die Anweisung, deren Wert sich ändert.
//
// SSL: Bei IIS hat eine Site einen TCP- und einen SSL-Anschluss, bei Apache
// ist das ein zweiter <VirtualHost>. Den legt das Programm als Kopie an
// (Kennzeichen "ice2k-ssl") und führt ihn bei jeder Änderung nach.
#pragma once

#include <map>
#include <string>
#include <vector>

namespace iis {

typedef std::vector<std::string> Strings;

struct Binding {
	std::string ip = "*";      // "*" = alle unzugeordnet
	int port = 80;
	bool operator==(const Binding& o) const { return ip == o.ip && port == o.port; }
};

struct Redirect {
	std::string url;           // leer = keine Umleitung
	bool exact = false;        // genau diese Adresse, ohne den Rest des Pfads
	bool permanent = false;
	bool operator==(const Redirect& o) const { return url == o.url && exact == o.exact && permanent == o.permanent; }
};

struct Vdir { std::string alias, path; };

struct Site {
	std::string file;          // Name in sites-available
	int index = 0;             // wievielter <VirtualHost> der Datei
	bool enabled = false;
	std::string description;
	std::vector<Binding> bindings;
	Strings hosts;             // ServerName, ServerAlias
	std::string root;
	int sslPort = 0;           // 0 = kein SSL
	std::string cert, key;
	bool log = false;
	std::string logFile, logFormat;
	bool keepAlive = true;
	int keepAliveTimeout = 0;  // 0 = Vorgabe des Servers
	int rateLimit = 0;         // KB/s je Verbindung, 0 = aus
	std::vector<Vdir> vdirs;
};

struct Dir {
	bool browse = false;       // Verzeichnis durchsuchen
	bool read = true;
	bool cgi = false;          // ausführbare Dateien (CGI)
	bool docsEnabled = true;
	Strings docs;              // Standarddokumente
	std::map<int, std::string> errors;                        // Code -> Datei oder URL
	std::vector<std::pair<std::string, std::string> > headers;
	std::string expires;       // "access plus 1 days"; leer = aus
	bool anonymous = true, basic = false;
	std::string realm;
	bool grantByDefault = true;                               // IP-Beschränkung
	Strings ips;                                              // Ausnahmen davon
	bool foreignAccess = false;                               // Zugriffsregeln, die das Programm nicht versteht
};

// Alle Sites einer Datei. SSL-Kopien erscheinen nicht einzeln.
std::vector<Site> readSites(const std::string& file, const std::string& text, bool enabled);

// Wirksame Einstellungen eines Ordners: Server, Site, dann die
// <Directory>-Abschnitte vom kürzesten zum längsten Pfad.
Dir readDir(const std::string& serverConf, const std::string& text, int index, const std::string& path);
Redirect readRedirect(const std::string& text, int index, const std::string& url);

std::string newSite(const Site& site);
std::string changeSite(const std::string& text, const Site& old, const Site& neu);
std::string changeDir(const std::string& text, int index, const std::string& path, const Dir& old, const Dir& neu);
std::string changeRedirect(const std::string& text, int index, const std::string& url, const Redirect& r);
std::string addVdir(const std::string& text, int index, const std::string& alias, const std::string& path);
std::string removeVdir(const std::string& text, int index, const std::string& alias);
std::string removeSite(const std::string& text, int index);
bool isEmpty(const std::string& text);        // keine Anweisungen mehr

// Anschlüsse, auf denen der Server wartet; fehlende ergänzen.
std::vector<int> listenPorts(const std::string& portsConf);
std::string withPorts(const std::string& portsConf, const Site& site);
// Vom Programm ergänzte Anschlüsse entfernen, die keine laufende Site mehr braucht.
std::string dropPorts(const std::string& portsConf, const std::vector<int>& used);
Strings neededModules(const std::string& text);

// Leer = in Ordnung, sonst die Meldung.
std::string checkSite(const Site& s);
std::string checkAlias(const std::string& alias);
std::string checkIp(const std::string& ip);   // Adresse, Netz (10.0.0.0/8)
bool clash(const Site& a, const Site& b);      // dieselbe Adresse, keiner gewinnt eindeutig
std::string fileNameFor(const Site& s, const Strings& taken);

std::string normalPath(const std::string& p);  // ohne doppelte und abschließende "/"

} // namespace iis
