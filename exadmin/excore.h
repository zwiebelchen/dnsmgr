// excore.h
//
// GUI-freier Kern für SMTP, POP3 und IMAP4 im Exchange System-Manager:
//
//   SMTP          -> Postfix (Konfiguration über postconf)
//   POP3, IMAP4   -> Dovecot (eigene Datei conf.d/99-ice2k-exchange.conf,
//                    Fassung 2.3 und 2.4)
//   Postfächer    -> Maildir unter /var/vmail/<konto>, Besitzer "vmail"
//   Anmeldung     -> Active Directory (Samba): Dovecot meldet sich per
//                    LDAP-Bind mit dem Windows-Konto an; Postfix fragt
//                    Dovecot (SASL)
//   Empfänger     -> der Empfängeraktualisierungsdienst (runRus) liest die
//                    Postfächer aus AD (proxyAddresses), ergänzt Adressen
//                    nach den Empfängerrichtlinien und schreibt daraus die
//                    Tabellen für Postfix und Dovecot. Er läuft alle fünf
//                    Minuten (systemd-Timer) und auf Knopfdruck.
#pragma once
#include "../common/exchange/exchange.h"
#include "../common/exchange/mailboxopts.h"
#include <string>
#include <vector>
#include <map>

namespace excore {

using exch::Runner;

struct Paths {
	std::string postfixDir = "/etc/postfix";
	std::string dovecotDir = "/etc/dovecot";
	std::string vmail = "/var/vmail";
	std::string certDir = "/etc/ice2k/exchange";
	std::string caDir = "/etc/ice2k/ca";
	bool services = true;        // Dienste neu laden/starten (im Test aus)
};

struct MailConfig {
	std::string mailDomain;      // Domäne der Standardrichtlinie
	bool pop3 = true;
	bool imap = true;
	bool cleartextOnlyTls = true; // Klartextanmeldung nur über TLS
	bool sieve = false;           // Regeln/Abwesenheitsnotiz: ermittelt, nicht gespeichert
	int idleMinutes = 30;         // Leerlauftimeout POP3/IMAP4 (0 = nie)
	mbxopt::Limits limits;        // Vorgaben des Postfachspeichers
	bool ownAddressOnly = false;  // angemeldete Benutzer senden nur unter eigenen Adressen
};

// Einstellungen in /etc/ice2k/exchange.conf (Schlüssel=Wert; andere
// Schlüssel wie "organisation" bleiben erhalten)
bool loadConfig(const Runner& root, MailConfig& cfg);
bool saveConfig(const Runner& root, const MailConfig& cfg, std::string& error);

// Sind die Exchange-Dienste eingerichtet?
bool isSetUp(const Runner& root, const Paths& p = Paths());

// 23 oder 24 (Dovecot 2.3/2.4), 0 = nicht installiert
int dovecotVersion(const Runner& root);

std::string renderDovecot(const MailConfig& cfg, const exch::AdInfo& ad, int version, const std::string& vmailUid,
                          const Paths& p = Paths());
std::string renderDovecotLdap23(const exch::AdInfo& ad);

// Einrichten: vmail-Konto, Zertifikat, Dovecot, Postfix, Standardrichtlinie,
// Empfängeraktualisierungsdienst samt Timer. "log" sammelt die Schritte.
bool setup(const Runner& root, const MailConfig& cfg, const exch::AdInfo& ad, const std::string& exadminPath,
           std::string& log, std::string& error, const Paths& p = Paths());

// Dovecot-Datei neu schreiben (nach Änderungen an POP3/IMAP4), prüfen, neu laden
bool applyDovecot(const Runner& root, const MailConfig& cfg, const exch::AdInfo& ad, std::string& error,
                  const Paths& p = Paths());

// Postfix
std::map<std::string, std::string> postconfGet(const Runner& root, const std::vector<std::string>& keys);
bool postconfSet(const Runner& root, const std::map<std::string, std::string>& values, std::string& error,
                 const Paths& p = Paths());

// Empfängerrichtlinien
std::vector<exch::Policy> loadPolicies(const Runner& root);
bool savePolicies(const Runner& root, const std::vector<exch::Policy>& policies, std::string& error);

// Empfängeraktualisierungsdienst
struct RusResult {
	int users = 0;          // Benutzer im AD
	int mailboxes = 0;      // davon mit Postfach
	int groups = 0;         // Verteilergruppen mit Adresse
	int updated = 0;        // Benutzer, deren Adressen ergänzt wurden
	bool tablesChanged = false;
	int warned = 0, blocked = 0;   // Größenwarnung verschickt, Senden gesperrt
	std::vector<std::string> log;
};
bool runRus(const Runner& root, const exch::AdInfo& ad, RusResult& result, std::string& error,
            const Paths& p = Paths());

struct Mailbox {
	std::string sam, display, primary;
	long sizeKB = -1;       // -1: noch kein Postfach auf der Platte
	bool disabled = false;
};
// Belegung je Postfachordner in Byte (Summe der Nachrichten)
std::map<std::string, long long> mailboxSizes(const Runner& root, const Paths& p = Paths());
std::vector<Mailbox> listMailboxes(const Runner& root, const exch::AdInfo& ad, const Paths& p = Paths());

// Warteschlangen (postqueue -j)
struct QueueItem {
	std::string queue, id, sender, recipients, reason;
	long size = 0;
	long arrival = 0;
};
std::vector<QueueItem> listQueue(const Runner& root);
bool queueFlushAll(const Runner& root, std::string& error);
bool queueRetry(const Runner& root, const std::string& id, std::string& error);
bool queueDelete(const Runner& root, const std::string& id, std::string& error);

// ---- ab Exchange 2003 ------------------------------------------------
// Anzeige "Warteschlangen" am Server: eine Zeile je Ziel und Zustand
struct QueueGroup {
	std::string name;            // Zieldomäne bzw. interne Warteschlange
	std::string state;           // Aktiv, Wiederholung, Fixiert
	int count = 0;
	long size = 0, oldest = 0;
	std::string reason;          // letzter Fehler
	std::vector<size_t> items;   // Stellen in der Nachrichtenliste
};
std::vector<QueueGroup> groupQueue(const std::vector<QueueItem>& items, const std::vector<std::string>& localDomains);
bool queueFreeze(const Runner& root, const std::string& id, bool freeze, std::string& error);
// Löschen mit Unzustellbarkeitsbericht (postsuper -e, ab Postfix 3.5)
bool queueExpire(const Runner& root, const std::string& id, std::string& error);
// "Ausgehende E-Mail deaktivieren": Zustellung nach außen anhalten
bool outboundDisabled(const Runner& root);
bool setOutboundDisabled(const Runner& root, bool off, std::string& error);

// Filter (Globale Einstellungen -> Nachrichtenübermittlung), in
// /etc/ice2k/exchange-filter.conf; wirken erst, wenn der virtuelle
// SMTP-Server sie anwendet (wie im Original)
struct Blocklist { std::string name, suffix, code; };
struct FilterConfig {
	std::vector<std::string> senders;            // jemand@x.de, @x.de, *@x.de
	bool blankSender = false;                    // Nachrichten mit leerem Absender
	bool silent = false;                         // annehmen, ohne den Absender zu benachrichtigen
	bool dropConnection = true;                  // Verbindung trennen
	std::vector<std::string> recipients;
	// Empfänger, die nicht im Verzeichnis stehen, lehnt Postfix immer ab
	std::vector<Blocklist> blocklists;
	std::vector<std::string> exceptions;         // Empfänger, die nie über Sperrlisten geprüft werden
	std::vector<std::string> accept, deny;       // Adressen oder Netze (10.0.0.0/8)
	bool useSender = false, useRecipient = false, useConnection = false;
};
FilterConfig parseFilter(const std::string& text);
std::string renderFilter(const FilterConfig& c);
FilterConfig loadFilter(const Runner& root);
bool validSenderEntry(const std::string& s);     // Adresse, @domäne oder *@domäne
bool validNetwork(const std::string& s);
// Tabellen und Regeln für Postfix, ohne Dienste
struct FilterFiles { std::string sender, recipient, exceptions, network, restrictions; };
FilterFiles renderFilterFiles(const FilterConfig& c, const Paths& p = Paths());
bool saveFilter(const Runner& root, const FilterConfig& c, std::string& error, const Paths& p = Paths());

// Dienstkonto im AD für Prosody (Suche nach Benutzern): legt es bei Bedarf an
bool ensureServiceAccount(const Runner& root, const exch::AdInfo& ad, std::string& upn, std::string& password,
                          std::string& error);

// Postfix-Zeitwerte ("5d", "300s", "4h") in Einheiten der Oberfläche
long timeValue(const std::string& v, char unit);   // unit: 's', 'm', 'h', 'd'

} // namespace excore
