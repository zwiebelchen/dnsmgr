// ---------------------------------------------------------------------
// svcprompt.h -- "Dienst fehlt oder läuft nicht": nachfragen und beheben.
//
// Ergänzt svcprobe.h um die Rückfragen beim Programmstart:
//   - Dienst nicht installiert  -> "Jetzt installieren?"  (apt-get)
//   - installiert, aber gestoppt/fehlgeschlagen/maskiert
//                               -> "Jetzt starten?"       (systemctl)
// Ohne Root-Rechte wird nur erklärt, was fehlt, und wie man es behebt.
//
// Header-only wie svcprobe.h; der root-Aufruf (i2ksudo) kommt vom
// Programm.
// ---------------------------------------------------------------------
#pragma once
#include <fx.h>
#include <string>
#include <vector>
#include <functional>
#include "svcprobe.h"
#include "../ui/msgbox.h"

namespace svcprompt {

struct Service {
	std::string caption;            // Fenstertitel, z. B. "DHCP-Manager"
	std::string what;               // "Der DHCP-Dienst (Kea)"
	std::string unit;               // "kea-dhcp4-server"
	std::vector<std::string> pkgs;  // Pakete, die den Dienst liefern
	std::string missingHint;        // optional: was ohne den Dienst fehlt (eine Zeile pro \n)
};

enum Outcome {
	Running,        // lief schon
	Started,        // war gestoppt, jetzt gestartet
	Installed,      // war nicht installiert, jetzt installiert und läuft
	InstalledOnly,  // installiert, Start aber abgelehnt oder fehlgeschlagen
	NotRunning,     // läuft weiterhin nicht (abgelehnt, fehlgeschlagen, keine Rechte)
	NotInstalled,   // fehlt weiterhin
	Unknown         // systemctl nicht befragbar -- Aufrufer prüft selbst
};

// Kürzt lange Befehlsausgaben auf die letzten Zeilen.
inline std::string tail(const std::string& s, int lines = 12) {
	std::string t = svcprobe::trimmed(s);
	size_t pos = t.size();
	for (int i = 0; i < lines && pos != std::string::npos && pos > 0; i++)
		pos = t.rfind('\n', pos - 1);
	return (pos == std::string::npos || pos == 0) ? t : t.substr(pos + 1);
}

// Status-Rückmeldung, solange apt/systemctl laufen (die Oberfläche steht
// in der Zeit, deshalb Sanduhr und sofortiges Neuzeichnen).
inline void busy(FXWindow* owner, const std::function<void(const char*)>& status, const char* text) {
	if (status) status(text);
	FXApp* a = owner->getApp();
	a->forceRefresh();
	a->repaint();
	a->flush();
}

inline bool askStart(FXWindow* owner, const Service& s, const svcprobe::UnitState& st,
                     const svcprobe::Runner& root, bool haveRoot,
                     const std::function<void(const char*)>& status) {
	const char* cap = s.caption.c_str();
	std::string why = st.masked() ? "ist installiert, aber deaktiviert (maskiert)"
	                : st.failed() ? "ist installiert, wurde aber mit einem Fehler beendet"
	                :               "ist installiert, aber nicht gestartet";
	if (!haveRoot) {
		ice2kui::error(owner, MBOX_OK, cap,
			"%s %s.\n\n"
			"Ohne Root-Rechte kann der Dienst nicht gestartet werden. Starten Sie ihn mit\n"
			"    sudo systemctl enable --now %s",
			s.what.c_str(), why.c_str(), s.unit.c_str());
		return false;
	}
	if (ice2kui::question(owner, MBOX_YES_NO, cap,
		"%s %s.\n\n"
		"Die angezeigten Daten stammen nur aus den Konfigurationsdateien;\n"
		"Änderungen werden erst wirksam, wenn der Dienst läuft.\n\n"
		"Soll der Dienst jetzt gestartet werden? Er wird dabei auch für den\n"
		"automatischen Start beim Hochfahren eingerichtet.",
		s.what.c_str(), why.c_str()) != MBOX_CLICKED_YES) return false;

	owner->getApp()->beginWaitCursor();
	busy(owner, status, "Dienst wird gestartet...");
	std::string log;
	bool ok = svcprobe::startUnit(root, s.unit, log);
	owner->getApp()->endWaitCursor();
	if (!ok) {
		ice2kui::error(owner, MBOX_OK, cap,
			"%s konnte nicht gestartet werden.\n\n%s",
			s.what.c_str(), log.empty() ? "systemctl meldete einen Fehler." : tail(log).c_str());
	}
	return ok;
}

// Prüft den Dienst und fragt bei Bedarf nach. "status" setzt die
// Statuszeile des Programms (darf leer sein).
inline Outcome ensure(FXWindow* owner, const Service& s, const svcprobe::Runner& root, bool haveRoot,
                      const std::function<void(const char*)>& status = nullptr) {
	const char* cap = s.caption.c_str();
	svcprobe::UnitState st = svcprobe::unitState(svcprobe::localRunner(), s.unit);
	if (!st.known) return Unknown;
	if (st.running()) return Running;

	if (st.installed())
		return askStart(owner, s, st, root, haveRoot, status) ? Started : NotRunning;

	// --- nicht installiert ---
	std::string pkgList;
	for (auto& p : s.pkgs) pkgList += (pkgList.empty() ? "" : " ") + p;
	if (!haveRoot) {
		ice2kui::error(owner, MBOX_OK, cap,
			"%s ist auf diesem Computer nicht installiert.\n\n"
			"Ohne Root-Rechte kann er nicht installiert werden. Installieren Sie ihn mit\n"
			"    sudo apt install %s",
			s.what.c_str(), pkgList.c_str());
		return NotInstalled;
	}
	std::string hint = s.missingHint.empty() ? "" : s.missingHint + "\n\n";
	if (ice2kui::question(owner, MBOX_YES_NO, cap,
		"%s ist auf diesem Computer nicht installiert.\n\n%s"
		"Soll das Paket \"%s\" jetzt installiert werden?",
		s.what.c_str(), hint.c_str(), pkgList.c_str()) != MBOX_CLICKED_YES) return NotInstalled;

	owner->getApp()->beginWaitCursor();
	busy(owner, status, ("Installiere " + pkgList + "... (dies kann einige Minuten dauern)").c_str());
	std::string log;
	bool ok = svcprobe::installPackages(root, s.pkgs, log);
	owner->getApp()->endWaitCursor();
	st = svcprobe::unitState(svcprobe::localRunner(), s.unit);
	if (!ok || !st.installed()) {
		ice2kui::error(owner, MBOX_OK, cap,
			"Das Paket \"%s\" konnte nicht installiert werden.\n\n%s",
			pkgList.c_str(), log.empty() ? "apt-get meldete einen Fehler." : tail(log).c_str());
		return NotInstalled;
	}
	if (st.running()) return Installed;
	// Debian startet Dienste meist schon bei der Installation -- falls nicht
	// (oder er gleich wieder abbricht), jetzt nachfragen.
	return askStart(owner, s, st, root, haveRoot, status) ? Installed : InstalledOnly;
}

// Nur Pakete prüfen/installieren, ohne Dienst (z. B. Werkzeuge wie
// wireguard-tools). Liefert true, wenn am Ende alle installiert sind.
inline bool ensurePackages(FXWindow* owner, const std::string& caption, const std::string& what,
                           const std::vector<std::string>& pkgs, const svcprobe::Runner& root, bool haveRoot,
                           const std::function<void(const char*)>& status = nullptr) {
	std::vector<std::string> missing;
	for (auto& p : pkgs)
		if (!svcprobe::packageInstalled(svcprobe::localRunner(), p)) missing.push_back(p);
	if (missing.empty()) return true;
	std::string list;
	for (auto& p : missing) list += (list.empty() ? "" : " ") + p;
	const char* cap = caption.c_str();
	if (!haveRoot) {
		ice2kui::error(owner, MBOX_OK, cap,
			"Für %s fehlt das Paket \"%s\".\n\n"
			"Ohne Root-Rechte kann es nicht installiert werden. Installieren Sie es mit\n"
			"    sudo apt install %s",
			what.c_str(), list.c_str(), list.c_str());
		return false;
	}
	if (ice2kui::question(owner, MBOX_YES_NO, cap,
		"Für %s wird das Paket \"%s\" benötigt. Es ist auf diesem Computer\n"
		"nicht installiert.\n\n"
		"Soll es jetzt installiert werden?",
		what.c_str(), list.c_str()) != MBOX_CLICKED_YES) return false;
	owner->getApp()->beginWaitCursor();
	busy(owner, status, ("Installiere " + list + "... (dies kann einige Minuten dauern)").c_str());
	std::string log;
	bool ok = svcprobe::installPackages(root, missing, log);
	owner->getApp()->endWaitCursor();
	for (auto& p : missing) if (!svcprobe::packageInstalled(svcprobe::localRunner(), p)) ok = false;
	if (!ok) {
		ice2kui::error(owner, MBOX_OK, cap,
			"Das Paket \"%s\" konnte nicht installiert werden.\n\n%s",
			list.c_str(), log.empty() ? "apt-get meldete einen Fehler." : tail(log).c_str());
	}
	return ok;
}

} // namespace svcprompt
