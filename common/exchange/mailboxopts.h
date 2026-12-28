// mailboxopts.h -- Einstellungen je Postfach: Grenzwerte, Weiterleitung,
// Stellvertreter ("Senden im Auftrag"). Exchange 2003 hat dafür eigene
// Schemaattribute (mDBStorageQuota, altRecipient, publicDelegates ...), die es
// in Samba nicht gibt. Die Werte liegen deshalb im allgemeinen Attribut
// extensionName des Benutzers, je Wert "ice2k-exch:<schlüssel>=<wert>".
#pragma once
#include "exchange.h"

namespace mbxopt {

static const char* const ATTR = "extensionName";
static const char* const PREFIX = "ice2k-exch:";

// Grenzen in KB, 0 = keine
struct Limits { long warn = 0, send = 0, receive = 0; };
struct Options {
	bool ownLimits = false;                  // sonst gelten die Vorgaben des Postfachspeichers
	Limits limits;
	std::string forward;                     // SMTP-Adresse, leer = keine Weiterleitung
	bool keepCopy = false;                   // an Weiterleitung UND Postfach zustellen
	std::vector<std::string> delegates;      // Anmeldenamen
};

inline Options parse(const std::vector<std::string>& values) {
	Options o;
	const std::string pre = PREFIX;
	for (auto& v : values) {
		if (v.compare(0, pre.size(), pre)) continue;
		const size_t e = v.find('=');
		if (e == std::string::npos) continue;
		const std::string k = v.substr(pre.size(), e - pre.size()), x = v.substr(e + 1);
		if (k == "limits") o.ownLimits = sscanf(x.c_str(), "%ld,%ld,%ld", &o.limits.warn, &o.limits.send, &o.limits.receive) == 3;
		else if (k == "forward" && exch::validSmtp(x)) o.forward = x;
		else if (k == "copy") o.keepCopy = x == "1";
		else if (k == "delegate" && !x.empty()) o.delegates.push_back(x);
	}
	if (!o.ownLimits) o.limits = Limits();
	return o;
}
// Fremde Werte des Attributs bleiben erhalten
inline std::vector<std::string> render(const Options& o, const std::vector<std::string>& old) {
	std::vector<std::string> v;
	const std::string pre = PREFIX;
	for (auto& x : old) if (x.compare(0, pre.size(), pre)) v.push_back(x);
	if (o.ownLimits) v.push_back(pre + "limits=" + std::to_string(o.limits.warn) + "," + std::to_string(o.limits.send) + "," + std::to_string(o.limits.receive));
	if (!o.forward.empty()) { v.push_back(pre + "forward=" + o.forward); if (o.keepCopy) v.push_back(pre + "copy=1"); }
	for (auto& d : o.delegates) v.push_back(pre + "delegate=" + d);
	return v;
}
// "" = in Ordnung; Meldung wie im Original sinngemäß
inline std::string problem(const Limits& l) {
	if ((l.warn && l.send && l.warn > l.send) || (l.send && l.receive && l.send > l.receive) || (l.warn && l.receive && l.warn > l.receive))
		return "Die Grenzwerte müssen aufsteigen: zuerst die Warnung, dann das Verbieten des Sendens,\nzuletzt das Verbieten von Senden und Empfangen.";
	return "";
}

} // namespace mbxopt
