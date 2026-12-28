// dynlist.h -- abfragebasierte Verteilergruppen (Exchange 2003), ohne GUI
//
// Exchange speichert sie in einer eigenen Klasse, die nur die Schema-
// erweiterung von Exchange kennt. Wir erweitern das Schema nicht: Die
// Gruppe ist eine universelle Verteilergruppe ohne Mitglieder; Filter und
// Suchbasis stehen in zwei Attributen, die das Schema seit Windows Server
// 2003 für Gruppen vorsieht (msDS-AzLDAPQuery, msDS-AzGenericData). Der
// Empfängeraktualisierungsdienst löst sie für Postfix auf.
#ifndef ICE2K_DYNLIST_H
#define ICE2K_DYNLIST_H

#include <string>
#include <vector>

namespace dynlist {

static const char* const ATTR_FILTER = "msDS-AzLDAPQuery";
static const char* const ATTR_BASE = "msDS-AzGenericData";

// "In diesem Filter enthalten" -- die Kästchen des Assistenten
enum Kind { MAILBOX_USERS = 1, MAIL_USERS = 2, GROUPS = 4, CONTACTS = 8, ALL = 15 };
struct KindInfo { int bit; const char* text; const char* filter; };
inline const std::vector<KindInfo>& kinds() {
	static const std::vector<KindInfo> k = {
		{ MAILBOX_USERS, "&Benutzer mit Exchange-Postfach", "(&(objectCategory=person)(objectClass=user)(proxyAddresses=SMTP:*))" },
		{ MAIL_USERS, "Benutzer mit &externen E-Mail-Adressen", "(&(objectCategory=person)(objectClass=user)(mail=*)(!(proxyAddresses=SMTP:*)))" },
		{ GROUPS, "E-Mail-aktivierte &Gruppen", "(&(objectClass=group)(mail=*))" },
		{ CONTACTS, "&Kontakte mit externen E-Mail-Adressen", "(&(objectClass=contact)(mail=*))" },
	};
	return k;
}

// extra: zusätzliche Bedingung, z.B. (department=Vertrieb); leer = keine
inline std::string buildFilter(int bits, const std::string& extra = "") {
	std::string f;
	int n = 0;
	for (auto& k : kinds()) if (bits & k.bit) { f += k.filter; n++; }
	if (n > 1) f = "(|" + f + ")";
	return extra.empty() ? f : "(&" + f + extra + ")";
}

// Klammern ausgeglichen und kein Text außerhalb? Rest prüft der Verzeichnisdienst.
inline bool validFilter(const std::string& f) {
	int d = 0;
	if (f.size() < 5 || f[0] != '(') return false;
	for (size_t i = 0; i < f.size(); i++) {
		if (f[i] == '\n' || f[i] == '\r') return false;
		if (f[i] == '\\') { i += 2; continue; }
		if (f[i] == '(') d++;
		else if (f[i] == ')' && --d < 0) return false;
		if (d == 0 && i + 1 < f.size()) return false;
	}
	return d == 0;
}

// Umkehrung von buildFilter; false bei einem benutzerdefinierten Filter
inline bool parseFilter(const std::string& f, int& bits, std::string& extra) {
	for (bits = 1; bits <= ALL; bits++) {
		if (f == buildFilter(bits)) { extra = ""; return true; }
		std::string head = "(&" + buildFilter(bits);
		if (f.size() > head.size() + 1 && f.compare(0, head.size(), head) == 0 && validFilter(f)) {
			extra = f.substr(head.size(), f.size() - head.size() - 1);
			if (validFilter(extra)) return true;
		}
	}
	bits = 0;
	return false;
}

} // namespace dynlist

#endif
