// owacore.h
//
// GUI-freier Kern für "HTTP (Outlook Web Access)":
//
//   Groupware im Hintergrund -> SOGo (Debian-Paket sogo, sogo-activesync):
//       Kalender und Kontakte (CalDAV/CardDAV unter /SOGo/dav),
//       ActiveSync für Handys und Outlook (/Microsoft-Server-ActiveSync),
//       Datenbank PostgreSQL, Anmeldung am Active Directory (LDAPS),
//       Mail über Dovecot/Postfix. SOGos eigene Weboberfläche ist nur
//       offen, wenn sie als Weboberfläche gewählt ist.
//   Webserver               -> Apache (wie IIS bei Exchange 2000):
//       http(s)://server/exchange -- wie im Original
//   Weboberfläche unter /exchange, umschaltbar:
//       "owa"        Outlook Web Access 2000 (ice2k, ../owa), eigener
//                    Dienst ice2k-owa.service auf 127.0.0.1:8100
//       "sogo"       SOGos eigene Weboberfläche (/exchange -> /SOGo/)
//       "roundcube"  Roundcube mit dem Skin "owa2000" (folgt)
//
// Die Wahl steht in /etc/ice2k/exchange.conf (owa_frontend=...).
#pragma once
#include "../common/exchange/exchange.h"
#include <string>
#include <vector>

namespace owacore {

using exch::Runner;

enum Frontend { FE_OWA = 0, FE_SOGO = 1, FE_ROUNDCUBE = 2, FE_COUNT = 3 };
const char* frontendName(Frontend fe);          // "owa", "sogo", "roundcube"
const char* frontendTitle(Frontend fe);         // für Oberflächen
bool frontendAvailable(Frontend fe);            // Roundcube: folgt

struct Paths {
	std::string sogoConf = "/etc/sogo/sogo.conf";
	std::string apacheDir = "/etc/apache2";
	std::string owaConf = "/etc/ice2k/owa.conf";
	std::string secret = "/etc/ice2k/exchange-sogo.conf";
	std::string systemdDir = "/etc/systemd/system";
	std::string certDir = "/etc/ice2k/exchange";
	bool services = true;                       // Dienste starten/neu laden (im Test aus)
};

struct Settings {
	std::string mailDomain;
	std::string timezone = "Europe/Berlin";
	std::string host;                           // FQDN des Servers
	std::string ldapBindUser, ldapBindPassword; // Dienstkonto (ice2k-exchange)
	std::string dbPassword;
	int owaPort = 8100;
	std::string owaDir;                         // Ordner, der ice2k_owa enthält
};

// Eingerichtet?
bool isSetUp(const Runner& root, const Paths& p = Paths());
Frontend currentFrontend(const Runner& root);

// Pakete für die Einrichtung (ohne ice2k-owa, wenn die Oberfläche schon
// aus dem Quellbaum installiert ist)
std::vector<std::string> packages(const Runner& root, Frontend fe, const std::string& owaDir);

// Ordner mit dem Python-Paket ice2k_owa (Paket oder "make install")
std::string findOwaDir(const Runner& root, const std::string& selfDir = "");

// Dateien erzeugen (reine Funktionen, auch für Tests)
std::string renderSogoConf(const exch::AdInfo& ad, const Settings& s);
std::string renderApacheInclude(Frontend fe, const Settings& s);
std::string renderApacheSites(const Settings& s, bool ssl);
std::string renderOwaConf(const exch::AdInfo& ad, const Settings& s);
std::string renderOwaUnit(const Settings& s);

// Einrichten: Datenbank, SOGo, Apache, Weboberfläche. log sammelt die Schritte.
bool setup(const Runner& root, const exch::AdInfo& ad, const std::string& mailDomain, Frontend fe,
           const std::string& selfDir, std::string& log, std::string& error, const Paths& p = Paths());

// Formularbasierte Anmeldung von Outlook Web Access 2003 (logon= in owa.conf)
bool formsLogon(const Runner& root, const Paths& p = Paths());
bool setFormsLogon(const Runner& root, bool on, std::string& error, const Paths& p = Paths());

// Weboberfläche unter /exchange wechseln (Apache neu laden)
bool setFrontend(const Runner& root, Frontend fe, std::string& error, const Paths& p = Paths());

} // namespace owacore
