// spamcore.h -- Inhaltsfilter ("Intelligente Nachrichtenfilterung", in
// Exchange 2003 als Intelligent Message Filter) und DKIM-Signaturen (Zusatz).
// Beides erledigt rspamd als Milter von Postfix; ohne Oberfläche.
#pragma once
#include "excore.h"

namespace spamcore {

using exch::Runner;

enum Action { ACT_NONE, ACT_REJECT, ACT_DELETE, ACT_ARCHIVE };

// SCL (Spam Confidence Level) 1..9 wie im Original, höher = eher Spam
struct Config {
	bool on = false;
	int gateway = 8;                 // ab dieser Bewertung: Aktion am Eingang
	Action action = ACT_NONE;
	int store = 5;                   // ab dieser Bewertung: Ordner "Junk-E-Mail"
};
double score(int scl);               // Punkte von rspamd zu einer SCL-Stufe

struct Paths {
	std::string rspamdDir = "/etc/rspamd";
	std::string keyDir = "/var/lib/rspamd/dkim";
	std::string dovecotDir = "/etc/dovecot";
	bool services = true;
};

bool installed(const Runner& root);
Config load(const Runner& root);
bool save(const Runner& root, const Config& c, std::string& error, const Paths& p = Paths(), const excore::Paths& mp = excore::Paths());

// ---- DKIM ----------------------------------------------------------------
struct Key {
	std::string domain, selector;    // selector leer: noch kein Schlüssel
	std::string record;              // Wert des TXT-Eintrags
	std::string name() const { return selector + "._domainkey." + domain; }
};
std::vector<Key> keys(const Runner& root, const std::vector<std::string>& domains, const Paths& p = Paths());
bool createKey(const Runner& root, const std::string& domain, std::string& error, const Paths& p = Paths());
bool removeKey(const Runner& root, const std::string& domain, std::string& error, const Paths& p = Paths());

// Milter in Postfix eintragen oder entfernen, je nachdem, ob rspamd gebraucht wird
bool applyMilter(const Runner& root, std::string& error, const Paths& p = Paths(), const excore::Paths& mp = excore::Paths());

} // namespace spamcore
