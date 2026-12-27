// iascore.h -- Internetauthentifizierungsdienst (RADIUS) ohne Oberfläche.
//
// Clients, RAS-Richtlinien und Einstellungen stehen in /etc/ice2k/ias.conf.
// Daraus entstehen drei Dateien für FreeRADIUS (Module, virtuelle Server,
// Richtlinien), alle mit dem Namen "ice2k-ias". Die übrige Konfiguration von
// FreeRADIUS bleibt unberührt; nur die Site "default" wird abgeschaltet,
// weil sie dieselben Anschlüsse belegt.
//
// Geprüft wird immer die Identität, die sich wirklich angemeldet hat: Bei
// PEAP also der Name im Tunnel, nicht der äußere, den der Client frei wählt.
#pragma once

#include <string>
#include <utility>
#include <vector>

namespace ias {

typedef std::vector<std::string> Strings;

struct Client {
	std::string name, address, secret;
	bool signature = false;     // Message-Authenticator verlangen
};

enum Kind { GROUPS, TIMES, CLIENT_NAME, CLIENT_IP, NAS_IP, NAS_ID, PORT_TYPE, CALLED, CALLING, SERVICE, KINDS };
const char* kindName(Kind k);       // "Windows-Groups"
const char* kindText(Kind k);       // Beschreibung wie in der Auswahlliste

struct Condition {
	Kind kind = GROUPS;
	Strings values;             // GROUPS: eine genügt; TIMES: Stunden "1:08" (1 = Montag); sonst ein Muster
};

struct Policy {
	std::string name;
	bool enabled = true, grant = true;
	std::vector<Condition> conditions;
	bool pap = false, mschap2 = true, peap = true;
	int session = 0, idle = 0;  // Minuten, 0 = unbegrenzt
	std::string vlan;
	std::vector<std::pair<std::string, std::string> > attributes;
};

struct Settings {
	std::string description;
	std::string authPorts = "1812,1645", acctPorts = "1813,1646";
	bool logAuth = true, logAcct = true;
	std::string logDir = "/var/log/ice2k-ias";
	int logPeriod = 1;          // 0 täglich, 1 monatlich, 2 unbegrenzt
};

struct Config {
	Settings settings;
	std::vector<Client> clients;
	std::vector<Policy> policies;
};

Config parse(const std::string& text);
std::string format(const Config& c);

// Leer = in Ordnung, sonst die Meldung.
std::string check(const Client& c);
std::string check(const Condition& c);
std::string check(const Policy& p);
std::string check(const Settings& s);
std::string checkAll(const Config& c);

std::string describe(const Condition& c);          // für die Liste der Bedingungen
std::string timesText(const Strings& hours);       // "Mo-Fr 08:00-18:00"

// Dateien für FreeRADIUS. workgroup leer = keine Domäne.
std::string modulesFile(const Config& c, const std::string& workgroup);
std::string siteFile(const Config& c);
std::string policyFile(const Config& c);

std::string randomSecret();                        // 32 Zeichen

struct LogEntry { std::string when, type, user, client, port, policy, reason; };
bool parseLog(const std::string& line, LogEntry& e);

extern const char* const APPLY;     // Shell: $1 = Ordner mit den neuen Dateien, $2 = Domäne ja/nein

} // namespace ias
