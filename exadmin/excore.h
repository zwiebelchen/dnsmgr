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
	int updated = 0;        // Benutzer, deren Adressen ergänzt wurden
	bool tablesChanged = false;
	std::vector<std::string> log;
};
bool runRus(const Runner& root, const exch::AdInfo& ad, RusResult& result, std::string& error,
            const Paths& p = Paths());

struct Mailbox {
	std::string sam, display, primary;
	long sizeKB = -1;       // -1: noch kein Postfach auf der Platte
	bool disabled = false;
};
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

// Dienstkonto im AD für Prosody (Suche nach Benutzern): legt es bei Bedarf an
bool ensureServiceAccount(const Runner& root, const exch::AdInfo& ad, std::string& upn, std::string& password,
                          std::string& error);

// Postfix-Zeitwerte ("5d", "300s", "4h") in Einheiten der Oberfläche
long timeValue(const std::string& v, char unit);   // unit: 's', 'm', 'h', 'd'

} // namespace excore
