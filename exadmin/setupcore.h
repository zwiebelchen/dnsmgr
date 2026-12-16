// setupcore.h
//
// GUI-freier Kern des Exchange 2000-Installations-Assistenten (exsetup).
//
// Wie das Original arbeitet die Installation in drei Stufen:
//
//   ForestPrep   einmal je Gesamtstruktur: legt die Exchange-Organisation
//                im Konfigurationscontainer des Active Directory an
//                    CN=<Organisation>,CN=Microsoft Exchange,CN=Services,
//                    CN=Configuration,<Domäne>
//                samt "Administrative Groups" -> "Erste administrative
//                Gruppe" -> "Servers". Das Schema muss ice2k nicht
//                erweitern: Empfängeradressen stehen in proxyAddresses
//                und mail, die das Grundschema schon kennt (siehe
//                common/exchange/exchange.h).
//   DomainPrep   einmal je Domäne: Gruppen "Exchange Domain Servers"
//                (global) und "Exchange Enterprise Servers" (lokal), die
//                erste ist Mitglied der zweiten -- wie im Original.
//   Server       trägt den Server unter "Servers" der administrativen
//                Gruppe ein, nimmt sein Computerkonto in "Exchange Domain
//                Servers" auf und installiert die gewählten Komponenten:
//                  Messaging and Collaboration Services -> Postfix,
//                      Dovecot, Empfängeraktualisierungsdienst (excore)
//                  Instant Messaging Service -> Prosody samt mod_msnp
//                  System Management Tools   -> exadmin/dsadmin
//                  Outlook Web Access        -> Apache, SOGo (Kalender,
//                      Kontakte, ActiveSync), Weboberfläche (owacore)
//
// Fehlt ForestPrep oder DomainPrep, holt die Serverinstallation sie nach
// (das Original tat das ebenso, wenn das Konto die Rechte dazu hatte).
#pragma once
#include "../common/exchange/exchange.h"
#include "excore.h"
#include "owacore.h"
#include <string>
#include <vector>
#include <functional>

namespace exsetup {

using exch::Runner;

static const char* const ADMIN_GROUP = "Erste administrative Gruppe";
static const char* const DOMAIN_SERVERS = "Exchange Domain Servers";
static const char* const ENTERPRISE_SERVERS = "Exchange Enterprise Servers";

// Zustand in Active Directory
struct OrgState {
	bool reachable = false;         // Active Directory per LDAP lesbar
	bool forestPrepped = false;     // Organisation vorhanden
	std::string orgName;
	std::string orgDN;
	std::string adminAccount;       // bei ForestPrep angegeben (Beschreibung)
	bool domainPrepped = false;     // beide Gruppen vorhanden
	bool serverRegistered = false;  // dieser Server in der Organisation
};

std::string configDN(const exch::AdInfo& ad);              // CN=Configuration,DC=...
std::string exchangeDN(const exch::AdInfo& ad);            // CN=Microsoft Exchange,CN=Services,...
std::string serversDN(const std::string& orgDN);           // CN=Servers,CN=Erste administrative Gruppe,...

OrgState readState(const Runner& root, const exch::AdInfo& ad, const std::string& host);

// Name, den der System-Manager einer Installation ohne Organisation im AD
// zeigt (ältere ice2k-Fassungen ohne exsetup): "organisation=" aus
// /etc/ice2k/exchange.conf, sonst der erste Teil der DNS-Domäne.
std::string legacyOrgName(const Runner& root);

// Gültiger Organisationsname (wie im Original: 1-64 Zeichen, keine
// Zeichen, die in einem DN oder X.400-Namen stören)
bool validOrgName(const std::string& name, std::string& why);

// Komponenten
enum Component { C_MAIL = 0, C_OWA, C_TOOLS, C_IM, C_COUNT };
const char* componentName(Component c);
std::vector<std::string> componentPackages(Component c);
bool componentInstalled(const Runner& root, Component c, const excore::Paths& p = excore::Paths());

// Was der Assistent tun soll
struct Plan {
	bool forestPrep = false;
	bool domainPrep = false;
	bool server = false;            // Server eintragen (bei jeder Komponenteninstallation)
	bool install[C_COUNT] = { false, false, false, false };
	std::string orgName;            // nur für ForestPrep
	std::string adminAccount;       // nur für ForestPrep ("DOMÄNE\Konto")
	excore::MailConfig mail;        // nur für C_MAIL
	std::string exadminPath = "/usr/bin/exadmin";
	owacore::Frontend frontend = owacore::FE_OWA;   // nur für C_OWA
	std::string selfDir;                             // Ordner von exsetup (Quellbaum: ../owa)
};

// Ein Schritt der Ausführung (für die Fortschrittsseite)
struct Step {
	std::string component;          // "Microsoft Exchange Messaging and Collaboration Services"
	std::string text;               // "Postfix und Dovecot werden eingerichtet"
	std::function<bool(std::string& log, std::string& error)> run;
};
std::vector<Step> buildSteps(const Runner& root, const exch::AdInfo& ad, const std::string& host, const Plan& plan,
                             const excore::Paths& p = excore::Paths());

// Einzelaktionen (auch für Tests)
bool forestPrep(const Runner& root, const exch::AdInfo& ad, const std::string& orgName, const std::string& admin,
                std::string& log, std::string& error);
bool domainPrep(const Runner& root, const exch::AdInfo& ad, std::string& log, std::string& error);
bool registerServer(const Runner& root, const exch::AdInfo& ad, const std::string& host, std::string& log,
                    std::string& error);

} // namespace exsetup
