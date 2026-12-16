// imcore.h
//
// GUI-freier Kern fuer "Instant Messaging" im Exchange System-Manager:
// Ein "virtueller Instant Messaging-Server" von Exchange 2000 ist hier ein
// VirtualHost von Prosody (XMPP). Jeder von ice2k angelegte Server liegt
// in einer eigenen Datei
//
//     /etc/prosody/conf.d/ice2k-im-<domäne>.cfg.lua
//
// die Debians prosody.cfg.lua ueber "Include conf.d/*.cfg.lua" einbindet.
// Kopfzeilen der Form "-- ice2k-im-<schluessel>: <wert>" halten fest, was
// Prosody selbst nicht kennt (Anzeigename, gewaehlte Website). Andere
// VirtualHosts (prosody.cfg.lua, fremde Dateien in conf.d) werden nur
// angezeigt, nie geaendert.
//
// Alle Befehle laufen ueber einen Runner (beim Programm i2ksudo, im
// Unit-Test direkt), damit der Kern ohne Oberflaeche testbar bleibt.
#pragma once
#include <string>
#include <vector>
#include <functional>

namespace imcore {

typedef std::function<int(const std::vector<std::string>&, std::string&)> Runner;

struct Paths {
	std::string confDir = "/etc/prosody/conf.d";
	std::string mainConf = "/etc/prosody/prosody.cfg.lua";
	std::string certDir = "/etc/prosody/certs";
	std::string dataDir = "/var/lib/prosody";
	std::string caDir = "/etc/ice2k/ca";      // Zertifizierungsstelle von certsrv
	bool reloadService = true;                // im Test: kein systemctl
};

struct VirtualServer {
	std::string domain;          // DNS-Domänenname = XMPP-Domäne
	std::string displayName;     // Anzeigename (MMC)
	bool home = true;            // Instant Messaging-Stammserver (Benutzerkonten)
	bool web = true;             // über die Standardwebsite (BOSH/WebSocket) erreichbar
	bool enabled = true;         // gestartet
	bool managed = true;         // von ice2k angelegt (sonst nur Anzeige)
	std::string file;            // Konfigurationsdatei
	// Benutzerkonten aus Active Directory statt eigener Konten: angemeldet
	// wird mit dem Windows-Konto; zugelassen ist, wer in proxyAddresses
	// "XMPP:<konto>@<domäne>" hat (Reiter "Exchange-Features" in dsadmin).
	bool ad = false;
	std::string adBase;          // DC=firma,DC=de
	std::string adBindUser;      // Dienstkonto (UPN) für die Suche
	std::string adBindPassword;
};

struct Account {
	std::string user;            // lokaler Teil
	std::string jid;             // user@domäne
};

// Port für Clients (c2s) und für die Website (BOSH/WebSocket).
const int CLIENT_PORT = 5222;
const int WEB_PORT = 5280;

bool validDomain(const std::string& d);
bool validUser(const std::string& u);

// Dateiname zu einer Domäne
std::string fileFor(const Paths& p, const std::string& domain);

// Inhalt der Konfigurationsdatei (rein, ohne Dateizugriff -- testbar)
std::string renderConfig(const VirtualServer& vs);
bool parseConfig(const std::string& text, VirtualServer& vs);

// Alle VirtualHosts: eigene (bearbeitbar) und fremde (nur Anzeige).
std::vector<VirtualServer> listServers(const Runner& root, const Paths& p);

// Legt an bzw. ändert einen Server: Datei schreiben, Konfiguration prüfen
// (bei neuem Fehler alte Datei zurück), Zertifikat bei Bedarf, Prosody neu laden.
bool saveServer(const Runner& root, const Paths& p, const VirtualServer& vs, std::string& error);
bool deleteServer(const Runner& root, const Paths& p, const VirtualServer& vs, bool deleteAccounts, std::string& error);

// Stellt ein Serverzertifikat aus: aus der ice2k-Zertifizierungsstelle
// (certsrv), sonst selbstsigniert. names[0] wird CN, alle Namen ins SAN.
// group: Gruppe, die den Schlüssel lesen darf (leer: nur root).
bool issueCertificate(const Runner& root, const std::string& caDir, const std::vector<std::string>& names,
                      const std::string& crtPath, const std::string& keyPath, const std::string& group,
                      std::string& source, std::string& error);

// Zertifikat für die Domäne: aus der ice2k-Zertifizierungsstelle (certsrv),
// sonst selbstsigniert. Nur wenn noch keins da ist (force: neu ausstellen).
bool ensureCertificate(const Runner& root, const Paths& p, const std::string& domain, bool force,
                       std::string& source, std::string& error);

// Benutzerkonten (Prosody-Speicher "internal_hashed")
std::vector<Account> listAccounts(const Runner& root, const Paths& p, const std::string& domain);
bool addAccount(const Runner& root, const std::string& user, const std::string& domain, const std::string& password, std::string& error);
bool setPassword(const Runner& root, const std::string& user, const std::string& domain, const std::string& password, std::string& error);
bool deleteAccount(const Runner& root, const std::string& user, const std::string& domain, std::string& error);

// Prosodys Kodierung von Dateinamen: alles außer Buchstaben/Ziffern als %xx
std::string encodeStoreName(const std::string& s);
std::string decodeStoreName(const std::string& s);

} // namespace imcore
