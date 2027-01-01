// pwrules.h -- "Kennwortregeln anzeigen": welche Regeln gelten wirklich, für
// die Domäne oder für ein Konto, und ab wann es sein Kennwort selbst ändern
// darf. Windows meldet bei jedem Verstoß denselben Satz und nennt den Grund
// nicht. Wird von dsadmin.cpp nach seinen Hilfsfunktionen eingebunden.
#pragma once
#include <cstdint>
#include <ctime>
#include "../common/ui/dlg.h"

namespace pwrules {

const int64_t DAY = 86400;

inline std::string when(int64_t t) {
	const time_t x = (time_t)t;
	struct tm tm;
	char buf[64];
	localtime_r(&x, &tm);
	strftime(buf, sizeof(buf), "%d.%m.%Y, %H:%M Uhr", &tm);
	return buf;
}
inline std::string days(int n, const char* zero) { return n == 0 ? zero : n == 1 ? "1 Tag" : std::to_string(n) + " Tage"; }

inline void show(FXWindow* owner, const std::string& sam, const std::string& dn) {
	using namespace ice2kui;
	owner->getApp()->beginWaitCursor();
	PasswordPolicy p = getPasswordPolicy();
	std::string source = "Regeln der Domäne (Default Domain Policy und Vorgaben von Samba)";
	std::string raw, err;
	if (!sam.empty()) {
		// Samba entscheidet selbst, welche Kennworteinstellung (PSO) gewinnt.
		if (runAsRootCaptured({ "samba-tool", "domain", "passwordsettings", "pso", "show-user", sam.c_str() }, raw) != 0) err = raw;
		const std::string mark = "Password information for PSO '";
		const size_t a = raw.find(mark);
		if (err.empty() && a != std::string::npos) {
			const size_t b = a + mark.size();
			source = "Kennworteinstellung (PSO) \"" + raw.substr(b, raw.find('\'', b) - b) + "\", nicht die Regeln der Domäne";
			p = parsePasswordPolicy(raw, p);
		}
	}
	std::string state, next;
	bool warn = false;
	if (!dn.empty() && err.empty()) {
		const unsigned long uac = strtoul(ldapiReadAttr(dn, "userAccountControl").c_str(), NULL, 10);
		const int64_t ft = strtoll(ldapiReadAttr(dn, "pwdLastSet").c_str(), NULL, 10);
		const int64_t set = ft / 10000000 - 11644473600LL;
		const int64_t now = time(NULL);
		if (adops::cannotChangePassword(dn)) { state = ft > 0 ? when(set) : "-"; next = "Nie: In den Eigenschaften ist \"Benutzer kann das Kennwort nicht ändern\" angehakt."; warn = true; }
		else if (ft <= 0) { state = "Muss bei der nächsten Anmeldung geändert werden"; next = "Jetzt"; }
		else {
			state = when(set);
			const int64_t from = set + p.minPwdAgeDays * DAY;
			warn = from > now;
			next = warn ? "Erst ab " + when(from) + ", wegen des minimalen Kennwortalters" : "Jetzt";
			if (p.maxPwdAgeDays > 0 && !(uac & 0x10000)) state += ", läuft ab am " + when(set + p.maxPwdAgeDays * DAY);
		}
	}
	owner->getApp()->endWaitCursor();
	if (!err.empty()) { error(owner, MBOX_OK, "Kennwortregeln", "Die Regeln für %s ließen sich nicht lesen.\n\n%s", sam.c_str(), err.c_str()); return; }

	Dlg d(owner, sam.empty() ? FXString("Kennwortregeln der Domäne") : FXString("Kennwortregeln für ") + sam.c_str());
	text(&d, fx("Es gelten: " + source));
	mmc::List* l = listBox(&d, 180, { { "Regel", 230 }, { "Gilt jetzt", 230 } });
	auto add = [&](const char* name, const std::string& v) { l->appendItem(fx(std::string(name) + "\t" + v)); };
	add("Minimale Kennwortlänge", std::to_string(p.minPwdLength) + " Zeichen");
	add("Komplexitätsanforderungen", p.complexity ? "Aktiviert" : "Deaktiviert");
	add("Kennwortchronik", p.historyLength ? "Die letzten " + std::to_string(p.historyLength) + " sind gesperrt" : "Aus");
	add("Minimales Kennwortalter", days(p.minPwdAgeDays, "0 Tage, sofort wieder änderbar"));
	add("Maximales Kennwortalter", days(p.maxPwdAgeDays, "0 Tage, läuft nie ab"));
	add("Kontensperrungsschwelle", p.lockoutThreshold ? std::to_string(p.lockoutThreshold) + " Fehlversuche" : "0, sperrt nie");
	if (p.lockoutThreshold) {
		add("Kontosperrdauer", p.lockoutDurationMins ? std::to_string(p.lockoutDurationMins) + " Minuten" : "Bis ein Administrator entsperrt");
		add("Zähler zurücksetzen nach", std::to_string(p.lockoutWindowMins) + " Minuten");
	}
	if (!state.empty()) {
		FXVerticalFrame* g = group(&d, "Dieses Konto");
		text(g, fx("Kennwort zuletzt gesetzt:  " + state));
		text(g, fx("Selbst ändern möglich:  " + next));
		if (warn) text(g, "Vorher hilft nur \"Kennwort zurücksetzen...\" durch einen Administrator.");
	}
	FXVerticalFrame* h = group(&d, "Wenn Windows ein neues Kennwort ablehnt");
	// Samba prüft anders als Windows nicht, ob der Name im Kennwort steckt.
	text(h, p.complexity ?
		"Es muss lang genug sein, Zeichen aus drei der vier Gruppen Großbuchstaben, Kleinbuchstaben, Ziffern\n"
		"und Sonderzeichen enthalten und darf keines der gesperrten früheren Kennwörter sein."
		: "Es muss lang genug sein und darf keines der gesperrten früheren Kennwörter sein.");
	if (p.minPwdAgeDays > 0) text(h,
		"Wurde das Kennwort gerade erst gesetzt, lehnt die Domäne jedes neue ab, auch ein gutes.\n"
		"Windows zeigt dafür dieselbe Meldung.");
	d.button(d.buttons(), "Schließen", [&] { d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	d.execute(PLACEMENT_OWNER);
}

} // namespace pwrules
