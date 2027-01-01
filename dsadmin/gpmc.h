// gpmc.h -- Gruppenrichtlinienverwaltung (Zusatz zu Windows Server 2003,
// ab 2008 fester Teil). Eigenes Programm "gpmc" aus derselben Quelle wie
// dsadmin; der Editor ist dasselbe Fenster.
// Wird nur von dsadmin.cpp eingebunden (GPMC_BUILD).
#pragma once
#include "../common/ui/dlg.h"
#include "../common/ad/gpobackup.h"
#include "../common/ad/wmifilter.h"

namespace gpmc {

using ice2kui::Dlg;
using ice2kui::trimmed;
namespace gb = gpobackup;

static const char* const TITLE = "Gruppenrichtlinienverwaltung";
static const char* const BACKUP_DIR = "/var/lib/ice2k/gpo-sicherung";
static const char* const APPLY_GUID = "edacfd8f-ffb3-11d1-b41d-00a0c968f939";   // Recht "Gruppenrichtlinie übernehmen"

static std::string gpoDn(const DomainInfo& d, const std::string& guid) { return "CN=" + guid + ",CN=Policies,CN=System," + std::string(d.baseDN.text()); }

// "{8-4-4-4-12}" -- aus der GUID entstehen Pfade, die ersetzt und gelöscht werden
static bool validGuid(const std::string& g) {
	if (g.size() != 38 || g[0] != '{' || g[37] != '}') return false;
	for (int i = 1; i < 37; i++) if (i == 9 || i == 14 || i == 19 || i == 24 ? g[i] != '-' : !isxdigit((unsigned char)g[i])) return false;
	return true;
}

static const char* statusText(int flags) {
	return flags == 3 ? "Alle Einstellungen deaktiviert" : flags == 2 ? "Computerkonfigurationseinstellungen deaktiviert"
	     : flags == 1 ? "Benutzerkonfigurationseinstellungen deaktiviert" : "Aktiviert";
}

static bool sh(const char* script, std::vector<std::string> args, std::string& out) {
	std::vector<FXString> a = { "sh", "-c", script, "sh" };
	for (auto& x : args) a.push_back(x.c_str());
	out.clear();
	const int rc = runAsRootCaptured(a, out);
	out = trimStr(out);
	return rc == 0;
}

// Teilbaum eines GPO samt Sicherheitsbeschreibung (dort als SDDL)
static std::vector<gb::Record> readTree(const std::string& dn, const char* scope = "sub") {
	std::string out;
	runAsRootCaptured({ FXString("sh"), FXString("-c"), FXString("exec ldbsearch -H \"$1\" -b \"$2\" -s \"$3\" '(objectClass=*)' '*' nTSecurityDescriptor 2>/dev/null"),
	                    FXString("sh"), FXString(adops::SAM), FXString(dn.c_str()), FXString(scope) }, out);
	return gb::parse(out);
}

static std::string domainSid(const DomainInfo& d) {
	static std::string sid;
	if (sid.empty()) for (auto& r : readTree(d.baseDN.text(), "base")) sid = gb::first(r, "objectSid");
	return sid;
}

// ---------------------------------------------------------------------
// Sicherheitsfilterung: wer "Lesen" und "Gruppenrichtlinie übernehmen" hat
// ---------------------------------------------------------------------
struct Security {
	std::string dn, owner;
	SddlDescriptor sd;
	std::vector<std::string> applies;      // SIDs
};
static Security readSecurity(const DomainInfo& d, const std::string& guid) {
	Security s;
	s.dn = gpoDn(d, guid);
	auto recs = readTree(s.dn, "base");
	if (recs.empty()) return s;
	s.sd = parseSddl(gb::first(recs[0], "nTSecurityDescriptor"), domainSid(d));
	const size_t o = s.sd.prefix.find("O:");
	if (o != std::string::npos) s.owner = sddlSidToFull(s.sd.prefix.substr(o + 2, s.sd.prefix.find("G:", o) - o - 2), domainSid(d));
	for (auto& a : s.sd.aces)
		if (a.type == "OA" && lowerCopy(a.objGuid) == APPLY_GUID && std::find(s.applies.begin(), s.applies.end(), a.sid) == s.applies.end()) s.applies.push_back(a.sid);
	return s;
}
// Die Rechte im SYSVOL müssen zu denen im Verzeichnis passen
static bool writeSecurity(FXWindow* owner, const DomainInfo& d, const Security& s, FXString& error) {
	if (!s.sd.hasDacl) { error = "Die Berechtigungen des Gruppenrichtlinienobjekts konnten nicht gelesen werden."; return false; }
	if (!adops::ldbChange(owner, adops::modify(s.dn, "nTSecurityDescriptor", formatSddl(s.sd, domainSid(d))), error)) return false;
	std::string out;
	if (runAsRootCaptured({ "samba-tool", "ntacl", "sysvolreset" }, out) != 0) {
		error = "Die Berechtigungen im Verzeichnis wurden geändert, die der Dateien im SYSVOL nicht:\n" + FXString(condenseSambaToolError(out).c_str());
		return false;
	}
	return true;
}
static void addApply(Security& s, const std::string& sid) {
	SddlAce a;
	a.type = "OA"; a.flags = "CI"; a.mask = 0x100; a.objGuid = APPLY_GUID; a.sid = sid;
	s.sd.aces.push_back(a);
	SddlAce r;
	r.type = "A"; r.flags = "CI"; r.mask = 0x20094; r.sid = sid;      // LCRPLORC: Lesen
	bool have = false;
	for (auto& x : s.sd.aces) have |= x.type == "A" && x.sid == sid && (x.mask & r.mask) == r.mask && x.flags.find("IO") == std::string::npos;
	if (!have) s.sd.aces.push_back(r);
}
// Nur "Übernehmen" entziehen: Seit MS16-072 liest der Computer die Richtlinien
// des Benutzers; ohne Leserecht für ihn wirkte das GPO bei niemandem mehr.
static void removeApply(Security& s, const std::string& sid) {
	auto& v = s.sd.aces;
	v.erase(std::remove_if(v.begin(), v.end(), [&](const SddlAce& a) { return a.type == "OA" && a.sid == sid && lowerCopy(a.objGuid) == APPLY_GUID; }), v.end());
}

// ---------------------------------------------------------------------
// Sichern, Wiederherstellen, Kopieren
// ---------------------------------------------------------------------
// $1 Ordner, $2 SYSVOL des GPO, $3 Kopfdaten, $4 LDIF-Datei
static const char* const SAVE = R"SH(
set -e
umask 077
mkdir -p "$1"
cp -a "$2" "$1/sysvol"
cat "$4" > "$1/ad.ldif"
printf '%s' "$3" > "$1/gpo.txt"
)SH";
// $1 Sicherung, $2 Zielordner im SYSVOL, $3 GUID alt, $4 GUID neu. Erst daneben
// aufbauen, dann tauschen: Ein Abbruch lässt keinen halben Stand zurück.
static const char* const LOADSYSVOL = R"SH(
set -e
[ -d "$1/sysvol" ] || { echo "In $1 fehlt der Ordner sysvol."; exit 1; }
neu="$2.ice2k-neu"; alt="$2.ice2k-alt"
rm -rf "$neu" "$alt"
cp -a "$1/sysvol" "$neu"
[ ! -d "$2" ] || mv "$2" "$alt"
mv "$neu" "$2"
rm -rf "$alt"
)SH";

struct Backup { std::string dir, name, guid, domain, time, comment; int flags = 0; };

static Backup parseHead(const std::string& dir, const std::string& text) {
	Backup b;
	b.dir = dir;
	for (auto& l : splitLines(text)) {
		const size_t e = l.find('=');
		if (e == std::string::npos) continue;
		const std::string k = l.substr(0, e), v = trimStr(l.substr(e + 1));
		if (k == "name") b.name = v; else if (k == "guid") b.guid = v; else if (k == "domaene") b.domain = v;
		else if (k == "zeit") b.time = v; else if (k == "beschreibung") b.comment = v; else if (k == "flags") b.flags = atoi(v.c_str());
	}
	return b;
}

static std::vector<Backup> listBackups(const std::string& dir) {
	std::vector<Backup> v;
	std::string out;
	sh("for d in \"$1\" \"$1\"/*/; do d=\"${d%/}\"; [ -f \"$d/gpo.txt\" ] && { echo \"#$d\"; cat \"$d/gpo.txt\"; echo; }; done; true", { dir }, out);
	std::string cur, text;
	auto flush = [&] { if (!cur.empty()) { Backup b = parseHead(cur, text); if (validGuid(b.guid)) v.push_back(b); } text.clear(); };
	for (auto& l : splitLines(out)) { if (!l.empty() && l[0] == '#') { flush(); cur = l.substr(1); } else text += l + "\n"; }
	flush();
	std::sort(v.begin(), v.end(), [](const Backup& a, const Backup& b) { return a.time != b.time ? a.time > b.time : a.name < b.name; });
	return v;
}

static bool backupGpo(const DomainInfo& d, const GpoSummary& g, const std::string& root, const std::string& comment, std::string& made, FXString& error) {
	auto recs = readTree(gpoDn(d, g.guid));
	if (recs.empty()) { error = "Das Gruppenrichtlinienobjekt konnte nicht gelesen werden."; return false; }
	std::string ldif;
	for (auto& r : recs) {
		ldif += "dn: " + r.dn + "\n";
		for (auto& a : r.attrs) ldif += a.first + a.second + "\n";
		ldif += "\n";
	}
	const FXString tmp = privateTmp("gpo.ldif");
	{ std::ofstream o(tmp.text()); o << ldif; }
	char when[40], stamp[40];
	time_t now = time(NULL);
	strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", localtime(&now));
	strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", localtime(&now));
	std::string note = comment;
	std::replace(note.begin(), note.end(), '\n', ' ');
	made = root + "/" + stamp + "_" + g.guid;
	std::string out;
	const bool ok = sh(SAVE, { made, gpoSysvolBase(d, g.guid), "name=" + g.displayName + "\nguid=" + g.guid + "\ndomaene=" + lowerCopy(d.realm.text()) + "\nzeit=" + when +
	                           "\nflags=" + std::to_string(g.flags) + "\nbeschreibung=" + note + "\n", tmp.text() }, out);
	unlink(tmp.text());
	if (!ok) error = out.c_str();
	return ok;
}

// Inhalt der Sicherung in das GPO targetGuid übernehmen. keepName: Name,
// Status und Berechtigungen des Ziels bleiben ("Einstellungen importieren").
static bool restoreGpo(FXWindow* owner, const DomainInfo& d, const Backup& b, const std::string& targetGuid, bool keepName, FXString& error) {
	std::string text;
	if (!validGuid(b.guid) || !validGuid(targetGuid)) { error = "Die Sicherung ist beschädigt: Die eindeutige ID fehlt oder ist ungültig."; return false; }
	if (runAsRootCaptured({ FXString("cat"), FXString((b.dir + "/ad.ldif").c_str()) }, text) != 0) { error = "Die Sicherung ist unvollständig: ad.ldif fehlt."; return false; }
	auto recs = gb::parse(gb::replaceAll(text, b.guid, targetGuid));
	const std::string dn = gpoDn(d, targetGuid);
	if (recs.empty() || lowerCopy(recs[0].dn) != lowerCopy(dn)) { error = "Die Sicherung stammt aus einer anderen Domäne. Das wird noch nicht unterstützt."; return false; }
	const gb::Record head = recs[0];
	auto num = [](const std::string& s) { return strtoul(s.c_str(), NULL, 10); };
	auto now = readTree(dn);
	const unsigned long version = gb::nextVersion(num(gb::first(head, "versionNumber")), now.empty() ? 0 : num(gb::first(now[0], "versionNumber")));
	std::string ldif;
	if (now.empty()) {
		for (auto& r : recs) {
			gb::Record x = r;
			if (gb::depth(x.dn) == gb::depth(dn)) for (auto& a : x.attrs) if (gb::low(a.first) == "versionnumber") a.second = ": " + std::to_string(version);
			ldif += gb::addRecord(x);
		}
	} else {
		// Kinder zuerst löschen
		for (auto it = now.rbegin(); it != now.rend(); ++it) if (gb::isPayload(*it, dn)) ldif += "dn: " + it->dn + "\nchangetype: delete\n\n";
		ldif += "dn: " + dn + "\nchangetype: modify\n";
		std::vector<std::string> attrs = { "gPCMachineExtensionNames", "gPCUserExtensionNames" };
		if (!keepName) for (auto a : { "displayName", "flags", "nTSecurityDescriptor" }) attrs.push_back(a);
		for (auto& a : attrs) {
			const std::string line = gb::rawLine(head, a);
			if (line.empty() && gb::rawLine(now[0], a).empty()) continue;
			ldif += "replace: " + a + "\n" + line + "-\n";
		}
		ldif += "replace: versionNumber\nversionNumber: " + std::to_string(version) + "\n-\n\n";
		for (auto& r : recs) {
			bool have = false;       // CN=Machine und CN=User fehlen nach einem abgebrochenen Löschen
			for (auto& x : now) have |= lowerCopy(x.dn) == lowerCopy(r.dn);
			if (gb::isPayload(r, dn) || !have) ldif += gb::addRecord(r);
		}
	}
	const std::string dir = gpoSysvolBase(d, targetGuid);
	std::string out;
	if (!sh(LOADSYSVOL, { b.dir, dir }, out)) { error = ("Die Dateien im SYSVOL konnten nicht ersetzt werden:\n" + out).c_str(); return false; }
	if (!adops::ldbChange(owner, ldif, error)) { error = "Die Dateien sind zurückgespielt, das Verzeichnis konnte nicht geändert werden:\n" + error; return false; }
	writeGptIniVersion(findEntryCaseInsensitive(dir, "GPT.INI").empty() ? dir + "/GPT.INI" : findEntryCaseInsensitive(dir, "GPT.INI"), (uint32_t)version);
	runAsRootCaptured({ "samba-tool", "ntacl", "sysvolreset" }, out);
	if (gpoLinkedToDomainRoot(d, targetGuid)) { FXString note; recomputeDomainAccountPolicy(d, note); }
	return true;
}

// ---------------------------------------------------------------------
// Bericht "Einstellungen": alles, was im GPO festgelegt ist
// ---------------------------------------------------------------------
struct Setting { std::string part, section, name, value; };

static void reportAdm(const std::vector<AdmCategory>& cats, std::vector<const AdmCategory*> chain, const std::string& path, const PolHive& h,
                      std::set<std::pair<std::string, std::string> >& used, const char* part, std::vector<Setting>& out) {
	for (auto& c : cats) {
		auto ch = chain;
		ch.push_back(&c);
		const std::string p = path + "/" + c.label;
		for (auto& pol : c.policies) {
			const std::string key = resolveEffectiveKey(pol, ch);
			const PolicyState st = determinePolicyState(pol, key, h.lookup);
			if (st == POLSTATE_NOT_CONFIGURED) continue;
			for (auto& e : h.file.entries) if (admvalues::owns(pol, key, e)) used.insert({ lowerCopy(e.key), lowerCopy(e.valuename) });
			std::string v = admStateLabel(st);
			for (auto& pt : pol.parts) {
				std::string x = st == POLSTATE_ENABLED ? admvalues::partValue(pol, pt, key, h.lookup) : "";
				if (x.empty()) continue;
				for (auto& i : pt.items) if (i.value == x) { x = i.label; break; }
				if (pt.type == ADMPART_CHECKBOX) x = x == "0" ? "nein" : "ja";
				for (size_t n = 0; (n = x.find('\n', n)) != std::string::npos; n += 2) x.replace(n, 1, ", ");
				v += "; " + (pt.label.empty() ? "" : trimStr(pt.label) + (pt.label.back() == ':' ? " " : ": ")) + x;
			}
			out.push_back({ part, "Administrative Vorlagen" + p, pol.label, v });
		}
		reportAdm(c.subCategories, ch, p, h, used, part, out);
	}
}

static std::vector<Setting> report(FXWindow* w, const DomainInfo& d, const std::string& guid) {
	std::vector<Setting> out;
	const std::vector<GroupEntry> who = listSecurityPrincipals(false);
	auto names = [&](const std::string& v) { std::string o; for (auto& t : splitAccountList(v)) o += (o.empty() ? "" : ", ") + std::string(accountTokenDisplay(t, who).text()); return o; };
	for (int hive = 0; hive < 2; hive++) {
		const bool machine = hive == 0;
		const char* part = machine ? "Computer" : "Benutzer";
		for (auto& p : listSoftwarePackages(w, d, guid.c_str(), machine))
			out.push_back({ part, "Softwareinstallation", p.displayName, std::string(p.pendingRemoval ? "Wird deinstalliert" : p.published ? "Veröffentlicht" : "Zugewiesen") + ", " + p.sourcePath });
		auto scripts = loadScriptsIniAsRoot(scriptsIniPath(d, guid, machine));
		for (auto& e : SCRIPT_EVENTS) if (e.machine == machine)
			for (auto& kv : scripts) if (lowerCopy(kv.first) == lowerCopy(e.section))
				for (auto& s : kv.second) out.push_back({ part, "Skripts", e.label, std::string(s.cmdLine.text()) + (s.parameters.empty() ? "" : " " + std::string(s.parameters.text())) });
		if (machine) {
			InfFile inf = loadGptTmpl(d, guid);
			struct { const char* name; const std::vector<SecPolicyDef>* defs; } groups[] = {
				{ "Kontorichtlinien/Kennwortrichtlinien", &SEC_PASSWORD_POLICIES }, { "Kontorichtlinien/Kontosperrungsrichtlinien", &SEC_LOCKOUT_POLICIES },
				{ "Kontorichtlinien/Kerberos-Richtlinie", &SEC_KERBEROS_POLICIES }, { "Lokale Richtlinien/Überwachungsrichtlinien", &SEC_AUDIT_POLICIES },
				{ "Lokale Richtlinien/Sicherheitsoptionen", &SEC_OPTIONS }, { "Ereignisprotokoll", &SEC_EVENTLOG_POLICIES } };
			for (auto& g : groups) for (auto& def : *g.defs) {
				std::string v;
				if (readSecValue(inf, def, v)) out.push_back({ part, std::string("Sicherheitseinstellungen/") + g.name, def.label, secValueText(def, true, v).text() });
			}
			for (auto& r : USER_RIGHTS) { std::string v; if (inf.get("Privilege Rights", r.key, v)) out.push_back({ part, "Sicherheitseinstellungen/Zuweisen von Benutzerrechten", r.label, v.empty() ? "(niemand)" : names(v) }); }
			if (auto* s = inf.find("Group Membership")) for (auto& kv : *s) {
				const size_t p = lowerCopy(kv.first).find("__member");
				if (p != std::string::npos) out.push_back({ part, "Sicherheitseinstellungen/Eingeschränkte Gruppen", accountTokenDisplay(kv.first.substr(0, p), who).text(),
					(lowerCopy(kv.first).find("__memberof") != std::string::npos ? "Mitglied von: " : "Mitglieder: ") + (kv.second.empty() ? "(keine)" : names(kv.second)) });
			}
			if (auto* s = inf.find("Service General Setting")) for (auto& kv : *s) {
				std::string l = kv.first;
				const size_t c = l.find(',');
				const char t = c == std::string::npos ? 0 : l[c + 1];
				std::string n = l.substr(0, c);
				n.erase(std::remove(n.begin(), n.end(), '"'), n.end());
				out.push_back({ part, "Sicherheitseinstellungen/Systemdienste", n, t == '2' ? "Automatisch" : t == '3' ? "Manuell" : t == '4' ? "Deaktiviert" : "Berechtigungen" });
			}
			for (auto k : { SECOBJ_REGISTRY, SECOBJ_FILE }) for (auto& o : listObjectPolicies(inf, k))
				out.push_back({ part, k == SECOBJ_FILE ? "Sicherheitseinstellungen/Dateisystem" : "Sicherheitseinstellungen/Registrierung", o.path, o.mode == OBJMODE_IGNORE ? "Ignorieren" : o.mode == OBJMODE_OVERWRITE ? "Ersetzen" : "Automatische Vererbung" });
		} else {
			auto redir = loadRedirPolicies(d, guid);
			for (auto& f : REDIR_FOLDERS) { auto it = redir.find(f.key); if (it != redir.end()) { std::string t; for (auto& x : it->second.targets) t += (t.empty() ? "" : "; ") + x.second; out.push_back({ part, "Ordnerumleitung", f.label, t.empty() ? "Konfiguriert" : t }); } }
		}
		PolHive h;
		h.categories = loadMergedAdmCategories(machine ? "MACHINE" : "USER");
		const std::string pol = findEntryCaseInsensitive(gpoBranchDir(d, guid, machine), "Registry.pol");
		if (!pol.empty()) h.file = readRegPolAsRoot(pol);
		h.lookup = buildRegLookup(h.file);
		std::set<std::pair<std::string, std::string> > used;
		reportAdm(h.categories, {}, "", h, used, part, out);
		for (auto& e : h.file.entries) if (!used.count({ lowerCopy(e.key), lowerCopy(e.valuename) })) {
			std::string v = readStoredPartValue(h, e.key, e.valuename);
			if (lowerCopy(e.valuename).compare(0, 6, "**del.") == 0) v = "(Wert wird gelöscht)";
			out.push_back({ part, "Zusätzliche Registrierungseinstellungen", e.key + "\\" + e.valuename, v });
		}
	}
	return out;
}

static std::string html(const std::string& s) {
	std::string o;
	for (char c : s) if (c == '<') o += "&lt;"; else if (c == '>') o += "&gt;"; else if (c == '&') o += "&amp;"; else if (c == '"') o += "&quot;"; else o += c;
	return o;
}
static std::string reportHtml(const GpoSummary& g, const std::string& domain, const std::vector<std::string>& links, const std::vector<std::string>& filter, const std::vector<Setting>& s) {
	std::string o = "<!DOCTYPE html>\n<html lang=\"de\"><head><meta charset=\"utf-8\"><title>" + html(g.displayName) + "</title><style>\n"
		"body{font:13px Tahoma,Verdana,sans-serif;margin:16px}h1{font-size:18px}h2{background:#0a246a;color:#fff;font-size:14px;padding:4px 8px}"
		"h3{background:#d4d0c8;font-size:13px;padding:3px 8px;margin:10px 0 0}table{border-collapse:collapse;width:100%}td,th{border:1px solid #d4d0c8;padding:3px 8px;text-align:left;vertical-align:top}"
		"td:first-child{width:45%}\n</style></head><body>\n<h1>" + html(g.displayName) + "</h1>\n<table>";
	auto row = [&](const std::string& a, const std::string& b) { o += "<tr><td>" + html(a) + "</td><td>" + html(b) + "</td></tr>\n"; };
	row("Domäne", domain); row("Eindeutige ID", g.guid); row("Geändert", formatGeneralizedTimeLocal(g.whenChanged).text()); row("Status", statusText(g.flags));
	row("Verknüpft mit", links.empty() ? "(nirgends)" : ice2kui::joined(links, "; "));
	row("Sicherheitsfilterung", filter.empty() ? "(niemand)" : ice2kui::joined(filter, "; "));
	o += "</table>\n";
	for (const char* part : { "Computer", "Benutzer" }) {
		o += std::string("<h2>") + part + "konfiguration</h2>\n";
		std::string sec;
		bool open = false, any = false;
		for (auto& x : s) if (x.part == part) {
			any = true;
			if (x.section != sec || !open) { if (open) o += "</table>\n"; o += "<h3>" + html(x.section) + "</h3><table>\n"; sec = x.section; open = true; }
			row(x.name, x.value);
		}
		if (open) o += "</table>\n";
		if (!any) o += "<p>Keine Einstellungen definiert.</p>\n";
	}
	return o + "</body></html>\n";
}

#include "gpmcmodel.h"

static std::string modelHtml(const Model& m, std::function<std::string(const std::string&)> name) {
	std::string o = "<!DOCTYPE html>\n<html lang=\"de\"><head><meta charset=\"utf-8\"><title>Gruppenrichtlinienmodellierung</title><style>\n"
		"body{font:13px Tahoma,Verdana,sans-serif;margin:16px}h1{font-size:18px}h2{background:#0a246a;color:#fff;font-size:14px;padding:4px 8px}"
		"table{border-collapse:collapse;width:100%}td,th{border:1px solid #d4d0c8;padding:3px 8px;text-align:left;vertical-align:top}\n</style></head><body>\n<h1>Gruppenrichtlinienmodellierung</h1>\n<p>Benutzer: " +
		html(m.user.name.empty() ? "(keiner)" : m.user.name) + "<br>Computer: " + html(m.computer.name.empty() ? "(keiner)" : m.computer.name) + "<br>Standort: " + html(m.site.empty() ? "(keiner)" : m.site) + "</p>\n";
	for (const char* part : { "Computer", "Benutzer" }) {
		o += std::string("<h2>") + part + "konfiguration</h2>\n<table><tr><th>Gruppenrichtlinienobjekt</th><th>Speicherort</th><th>Ergebnis</th></tr>\n";
		for (auto& g : m.gpos) if (g.part == part) o += "<tr><td>" + html(name(g.guid)) + "</td><td>" + html(g.place) + "</td><td>" + html(g.applied ? "Angewendet" : "Abgelehnt: " + g.reason) + "</td></tr>\n";
		o += "</table>\n<table><tr><th>Richtlinie</th><th>Einstellung</th><th>Ausschlaggebendes Gruppenrichtlinienobjekt</th></tr>\n";
		for (auto& w : m.settings) if (w.s.part == part) o += "<tr><td>" + html(w.s.section + "/" + w.s.name) + "</td><td>" + html(w.s.value) + "</td><td>" + html(name(w.guid)) + "</td></tr>\n";
		o += "</table>\n";
	}
	return o + "</body></html>\n";
}

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
enum Kind { ROOT, FOREST, DOMAINS, DOMAIN_, OU, LINK, GPOS, GPO, SITES, SITE, WMIS, WMI, MODEL };

class Window : public FXMainWindow {
	FXDECLARE(Window)
	struct Node { Kind kind = ROOT; std::string dn, guid; };   // LINK: dn = Container
	struct Container { std::string dn, name; std::vector<GpLinkEntry> links; bool blocked = false; Kind kind = OU; };

	DomainInfo domain;
	FXTreeList* tree = nullptr;
	mmc::Console* console = nullptr;
	FXSwitcher* pages = nullptr;       // 0 Liste, 1 Container, 2 GPO
	mmc::List *plain = nullptr, *linkList = nullptr, *inherit = nullptr, *places = nullptr, *filterList = nullptr, *settings = nullptr;
	FXLabel *status = nullptr, *gpoTitle = nullptr, *containerTitle = nullptr, *inheritNote = nullptr, *linkNote = nullptr;
	FXLabel* detail[7] = {};
	FXListBox* gpoStatus = nullptr;
	FXTabBook *containerTabs = nullptr, *gpoTabs = nullptr;
	FXIcon *icoRoot, *icoFolder, *icoDomain, *icoGpo, *icoGpoOff, *icoSite;
	std::map<FXTreeItem*, Node> nodes;
	std::vector<GpoSummary> gpos;
	std::vector<Container> containers;
	std::vector<Node> rowNodes;        // Zeilen der Liste "plain"
	std::vector<GroupEntry> principals;
	Security security;
	std::vector<WmiFilter> wmi;
	std::map<std::string, std::string> wmiOf;      // GPO -> Filter
	FXListBox* wmiBox = nullptr;
	mmc::List *delegates = nullptr, *linkDelegates = nullptr;
	std::vector<Trustee> trusteeRows;
	std::vector<Linker> linkerRows;
	Security linkSecurity;             // Rechte des gewählten Containers
	std::vector<Setting> shownSettings;
	std::string settingsFor;           // Bericht erst laden, wenn das Register offen ist
	std::map<std::string, std::unique_ptr<ice2kui::Act> > acts;
	std::vector<std::unique_ptr<ice2kui::Act> > other;

	const GpoSummary* gpo(const std::string& guid) const { for (auto& g : gpos) if (lowerCopy(g.guid) == lowerCopy(guid)) return &g; return nullptr; }
	std::string gpoName(const std::string& guid) const { const GpoSummary* g = gpo(guid); return g ? g->displayName : guid + " (nicht gefunden)"; }
	Container* container(const std::string& dn) { for (auto& c : containers) if (lowerCopy(c.dn) == lowerCopy(dn)) return &c; return nullptr; }
	std::string placeName(const Container& c) const { return c.kind == SITE ? c.name : canonicalNameOf(c.dn).text(); }

	// Worauf sich Befehle beziehen: Zeile der sichtbaren Liste, sonst der Baum
	Node subject() {
		if (console->listSide()) {
			if (pages->getCurrent() == 0) { const int r = plain->currentRow(); if (r >= 0 && r < (int)rowNodes.size()) return rowNodes[r]; }
			if (pages->getCurrent() == 1 && containerTabs->getCurrent() == 0) {
				Container* c = container(treeNode().dn);
				const int r = linkList->currentRow();
				if (c && r >= 0 && r < (int)c->links.size()) { Node n; n.kind = LINK; n.dn = c->dn; n.guid = c->links[c->links.size() - 1 - r].guid; return n; }
			}
		}
		return treeNode();
	}
	Node treeNode() { auto it = nodes.find(tree->getCurrentItem()); return it == nodes.end() ? Node() : it->second; }

	bool root() { if (g_haveRoot) return true; ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts geändert werden."); return false; }
	void fail(const FXString& e) { ice2kui::error(this, MBOX_OK, TITLE, "%s", e.text()); }
	void cmd(const char* key, std::function<void()> f) { acts[key].reset(new ice2kui::Act([this, f] { f(); }, SEL_COMMAND)); }
	void item(FXMenuPane* m, const char* text, const char* key) { new FXMenuCommand(m, text, NULL, acts[key].get(), 0); }
	void check(FXMenuPane* m, const char* text, const char* key, bool on) { (new FXMenuCheck(m, text, acts[key].get(), 0))->setCheck(on); }

	// ---- Lesen -------------------------------------------------------
	void load() {
		gpos = listGposLdapi(domain.baseDN);
		wmi = listWmiFilters(domain);
		wmiOf = wmiLinks(domain);
		containers.clear();
		auto add = [&](const std::string& base, const char* scope, const char* filter, Kind kind) {
			for (auto& r : ldapiSearch(base, scope, filter, { "gPLink", "gPOptions" })) {
				Container c;
				c.dn = ldifFirst(r, "dn"); c.name = dnLeafName(c.dn).text(); c.kind = kind;
				c.links = parseGpLink(ldifFirst(r, "gPLink"));
				c.blocked = ldifFirst(r, "gPOptions") == "1";
				containers.push_back(c);
			}
		};
		add(domain.baseDN.text(), "base", "(objectClass=*)", DOMAIN_);
		if (!containers.empty()) containers[0].name = lowerCopy(domain.realm.text());
		add(domain.baseDN.text(), "sub", "(objectClass=organizationalUnit)", OU);
		add("CN=Sites,CN=Configuration," + std::string(domain.baseDN.text()), "one", "(objectClass=site)", SITE);
		std::stable_sort(containers.begin(), containers.end(), [](const Container& a, const Container& b) {
			const int da = gb::depth(a.dn), db = gb::depth(b.dn);
			return a.kind != b.kind ? a.kind < b.kind : da != db ? da < db : germanLess(a.name, b.name);
		});
	}
	FXTreeItem* add(FXTreeItem* p, const std::string& text, FXIcon* ic, Kind k, const std::string& dn = "", const std::string& guid = "") {
		FXTreeItem* i = tree->appendItem(p, text.c_str(), ic, ic);
		Node n; n.kind = k; n.dn = dn; n.guid = guid;
		nodes[i] = n;
		return i;
	}
	FXIcon* linkIcon(const GpLinkEntry& l) const { return !gpo(l.guid) || (l.options & GPLINK_OPT_DISABLE) ? icoGpoOff : icoGpo; }
	void addLinks(FXTreeItem* p, const Container& c) { for (auto l = c.links.rbegin(); l != c.links.rend(); ++l) add(p, gpoName(l->guid), linkIcon(*l), LINK, c.dn, l->guid); }
	void build() {
		tree->clearItems();
		nodes.clear();
		load();
		const std::string realm = lowerCopy(domain.realm.text());
		FXTreeItem* r = add(0, TITLE, icoRoot, ROOT);
		FXTreeItem* f = add(r, "Gesamtstruktur: " + realm, icoRoot, FOREST);
		FXTreeItem* ds = add(f, "Domänen", icoFolder, DOMAINS);
		std::map<std::string, FXTreeItem*> at;
		FXTreeItem* dom = nullptr;
		for (auto& c : containers) {
			if (c.kind == SITE) continue;
			FXTreeItem* p = ds;
			if (c.kind == OU) {
				auto parts = splitDnEscaped(c.dn);
				auto up = at.find(lowerCopy(c.dn.substr(parts[0].size() + 1)));
				if (up == at.end()) continue;
				p = up->second;
			}
			FXTreeItem* i = add(p, c.name + (c.blocked ? "  (Vererbung deaktiviert)" : ""), c.kind == OU ? icoFolder : icoDomain, c.kind, c.dn);
			at[lowerCopy(c.dn)] = i;
			addLinks(i, c);
			if (c.kind == DOMAIN_) dom = i;
		}
		if (dom) {
			FXTreeItem* g = add(dom, "Gruppenrichtlinienobjekte", icoFolder, GPOS);
			for (auto& x : gpos) add(g, x.displayName, x.flags == 3 ? icoGpoOff : icoGpo, GPO, "", x.guid);
			add(dom, "WMI-Filter", icoFolder, WMIS);
		}
		FXTreeItem* st = add(f, "Standorte", icoFolder, SITES);
		for (auto& c : containers) if (c.kind == SITE) addLinks(add(st, c.name, icoSite, SITE, c.dn), c);
		add(f, "Gruppenrichtlinienmodellierung", icoFolder, MODEL);
		for (FXTreeItem* i : { r, f, ds, dom }) if (i) tree->expandTree(i);
	}
	void reload() {
		getApp()->beginWaitCursor();
		// Über den Inhalt wiederfinden, nicht über die Beschriftung: Umbenennen
		// und "Vererbung deaktivieren" ändern sie.
		std::vector<Node> chain;
		for (FXTreeItem* i = tree->getCurrentItem(); i; i = i->getParent()) chain.push_back(nodes[i]);
		const int tab = gpoTabs->getCurrent(), ctab = containerTabs->getCurrent();
		settingsFor.clear();
		build();
		mmc::Console::Path p;
		for (auto& n : chain) {
			for (auto& kv : nodes) if (kv.second.kind == n.kind && lowerCopy(kv.second.dn) == lowerCopy(n.dn) && lowerCopy(kv.second.guid) == lowerCopy(n.guid))
				for (FXTreeItem* i = kv.first; i; i = i->getParent()) p.insert(p.begin(), i->getText().text());
			if (!p.empty()) break;
		}
		console->restore(p);
		if (tree->getCurrentItem()) tree->expandTree(tree->getCurrentItem());
		if (pages->getCurrent() == 2) { gpoTabs->setCurrent(tab); if (tab == 2) showSettings(); }
		if (pages->getCurrent() == 1) containerTabs->setCurrent(ctab);
		getApp()->endWaitCursor();
	}

	// ---- Rechte Seite -------------------------------------------------
	void columns(std::vector<std::pair<const char*, int> > v) { while (plain->getNumHeaders()) plain->removeHeader(0); for (auto& c : v) plain->appendHeader(c.first, NULL, c.second); }
	void showNode() {
		const Node n = treeNode();
		status->setText(" ");
		if (n.kind == DOMAIN_ || n.kind == OU || n.kind == SITE) { showContainer(n); return; }
		if (n.kind == GPO || n.kind == LINK) { showGpo(n); return; }
		pages->setCurrent(0);
		plain->clearItems();
		rowNodes.clear();
		if (n.kind == GPOS) {
			columns({ { "Name", 230 }, { "Objektstatus", 250 }, { "Geändert", 130 }, { "Verknüpfungen", 90 } });
			for (auto& g : gpos) {
				int links = 0;
				for (auto& c : containers) for (auto& l : c.links) links += lowerCopy(l.guid) == lowerCopy(g.guid);
				FXIcon* ic = g.flags == 3 ? icoGpoOff : icoGpo;
				plain->appendItem((g.displayName + "\t" + statusText(g.flags) + "\t" + formatGeneralizedTimeLocal(g.whenChanged).text() + "\t" + std::to_string(links)).c_str(), ic, ic);
				Node r; r.kind = GPO; r.guid = g.guid;
				rowNodes.push_back(r);
			}
		} else if (n.kind == WMIS) {
			columns({ { "Name", 200 }, { "Beschreibung", 200 }, { "Abfrage", 420 }, { "Verwendet von", 200 } });
			for (auto& f : wmi) {
				std::vector<std::string> q, by;
				for (auto& x : f.queries) q.push_back(x.text);
				for (auto& g : gpos) { auto it = wmiOf.find(lowerCopy(g.guid)); if (it != wmiOf.end() && lowerCopy(it->second) == lowerCopy(f.id)) by.push_back(g.displayName); }
				plain->appendItem((f.name + "\t" + f.comment + "\t" + (f.readable ? ice2kui::joined(q, "; ") : "(nicht lesbar)") + "\t" + ice2kui::joined(by, ", ")).c_str(), icoGpo, icoGpo);
				Node r; r.kind = WMI; r.dn = f.dn;
				rowNodes.push_back(r);
			}
		} else if (n.kind == MODEL) {
			columns({ { "Gruppenrichtlinienmodellierung", 620 } });
			for (auto t : { "Berechnet, welche Richtlinien für einen Benutzer an einem Computer gelten würden.", "Aktion > Gruppenrichtlinienmodellierungs-Assistent" }) { plain->appendItem(t); rowNodes.push_back(Node()); }
			status->setText(" ");
			return;
		} else {
			columns({ { "Name", 320 } });
			for (FXTreeItem* i = tree->getCurrentItem() ? tree->getCurrentItem()->getFirst() : NULL; i; i = i->getNext()) { plain->appendItem(i->getText(), i->getClosedIcon(), i->getClosedIcon()); rowNodes.push_back(nodes[i]); }
		}
		status->setText(FXStringVal(plain->getNumItems()) + " Objekt(e)");
	}

	struct Effective { std::string guid, place; bool enforced; };
	// Reihenfolge, in der die GPOs eines Containers gelten; 1 gewinnt.
	std::vector<Effective> effective(const std::string& dn, const std::string& siteDn = "") {
		std::vector<Container*> chain;                  // vom Container aufwärts
		for (std::string x = dn; !x.empty();) {
			if (Container* c = container(x)) chain.push_back(c);
			if (lowerCopy(x) == lowerCopy(domain.baseDN.text())) break;
			auto p = splitDnEscaped(x);
			x = x.size() > p[0].size() ? x.substr(p[0].size() + 1) : "";
		}
		std::vector<Effective> out;
		auto take = [&](Container* c, bool enforced) {
			for (auto l = c->links.rbegin(); l != c->links.rend(); ++l)
				if (!(l->options & GPLINK_OPT_DISABLE) && !!(l->options & GPLINK_OPT_ENFORCE) == enforced && gpo(l->guid)) out.push_back({ l->guid, placeName(*c), enforced });
		};
		Container* site = siteDn.empty() ? NULL : container(siteDn);
		if (site) take(site, true);
		for (auto c = chain.rbegin(); c != chain.rend(); ++c) take(*c, true);   // Erzwungen: oben gewinnt
		bool stop = false;
		for (auto* c : chain) { take(c, false); if (c->blocked) { stop = true; break; } }   // sonst: am nächsten gewinnt
		if (site && !stop) take(site, false);
		return out;
	}
	void showContainer(const Node& n) {
		Container* c = container(n.dn);
		if (!c) return;
		pages->setCurrent(1);
		containerTitle->setText(placeName(*c).c_str());
		linkList->clearItems();
		int row = 1;
		for (auto l = c->links.rbegin(); l != c->links.rend(); ++l, row++) {
			const GpoSummary* g = gpo(l->guid);
			FXIcon* ic = linkIcon(*l);
			linkList->appendItem((std::to_string(row) + "\t" + gpoName(l->guid) + "\t" + (l->options & GPLINK_OPT_ENFORCE ? "Ja" : "Nein") + "\t" + (l->options & GPLINK_OPT_DISABLE ? "Nein" : "Ja") +
			                      "\t" + (g ? statusText(g->flags) : "")).c_str(), ic, ic);
		}
		inherit->clearItems();
		row = 1;
		if (n.kind != SITE) for (auto& e : effective(n.dn)) {
			const GpoSummary* g = gpo(e.guid);
			inherit->appendItem((std::to_string(row++) + (e.enforced ? " (Erzwungen)" : "") + "\t" + gpoName(e.guid) + "\t" + e.place + "\t" + statusText(g->flags)).c_str(), icoGpo, icoGpo);
		}
		showLinkers(*c);
		inheritNote->setText(n.kind == SITE ? "Für einen Standort gibt es keine Vererbung." : c->blocked ? "Die Vererbung ist hier deaktiviert. Nur erzwungene Richtlinien kommen von oben.\nRichtlinien von Standorten sind nicht enthalten."
		                                                             : "Rang 1 setzt sich bei Widersprüchen durch. Richtlinien von Standorten sind nicht enthalten.");
	}
	void showLinkers(const Container& c) {
		linkDelegates->clearItems();
		auto recs = readTree(c.dn, "base");
		linkSecurity = Security();
		linkSecurity.dn = c.dn;
		if (!recs.empty()) linkSecurity.sd = parseSddl(gb::first(recs[0], "nTSecurityDescriptor"), domainSid(domain));
		if (principals.empty()) principals = listSecurityPrincipals(false);
		linkerRows = linkers(linkSecurity.sd);
		FXIcon* us = sharedPngIcon(resico_users);
		for (auto& l : linkerRows) linkDelegates->appendItem(accountTokenDisplay("*" + l.sid, principals) + "\t" + (l.removable ? "Hier zugewiesen" : "Allgemeine oder geerbte Berechtigung"), us, us);
	}
	void showGpo(const Node& n) {
		const GpoSummary* g = gpo(n.guid);
		if (!g) { pages->setCurrent(0); plain->clearItems(); rowNodes.clear(); status->setText(" Das verknüpfte Gruppenrichtlinienobjekt gibt es nicht mehr. Löschen Sie die Verknüpfung."); return; }
		getApp()->beginWaitCursor();
		pages->setCurrent(2);
		gpoTitle->setText(g->displayName.c_str());
		linkNote->setText(n.kind == LINK ? "Sie haben eine Verknüpfung gewählt. Änderungen hier wirken überall, wo dieses Objekt verknüpft ist." : " ");
		places->clearItems();
		for (auto& c : containers) for (auto& l : c.links) if (lowerCopy(l.guid) == lowerCopy(g->guid)) {
			FXIcon* ic = c.kind == DOMAIN_ ? icoDomain : c.kind == SITE ? icoSite : icoFolder;
			places->appendItem((c.name + "\t" + (l.options & GPLINK_OPT_ENFORCE ? "Ja" : "Nein") + "\t" + (l.options & GPLINK_OPT_DISABLE ? "Nein" : "Ja") + "\t" + placeName(c)).c_str(), ic, ic);
		}
		security = readSecurity(domain, g->guid);
		if (principals.empty()) principals = listSecurityPrincipals(false);
		filterList->clearItems();
		FXIcon* us = sharedPngIcon(resico_users);
		for (auto& s : security.applies) filterList->appendItem(accountTokenDisplay("*" + s, principals), us, us);
		delegates->clearItems();
		trusteeRows = trustees(security.sd);
		for (auto& t : trusteeRows) delegates->appendItem(accountTokenDisplay("*" + t.sid, principals) + "\t" + LEVELS[t.level] + "\t" + (t.inherited ? "Ja" : "Nein"), us, us);
		wmiBox->clearItems();
		wmiBox->appendItem("<kein>");
		int cur = 0;
		const auto own = wmiOf.find(lowerCopy(g->guid));
		for (size_t i = 0; i < wmi.size(); i++) { wmiBox->appendItem(wmi[i].name.c_str()); if (own != wmiOf.end() && lowerCopy(own->second) == lowerCopy(wmi[i].id)) cur = (int)i + 1; }
		if (own != wmiOf.end() && !cur) { wmiBox->appendItem("(Filter nicht gefunden)"); cur = (int)wmi.size() + 1; }
		wmiBox->setNumVisible(std::min(10, wmiBox->getNumItems()));
		wmiBox->setCurrentItem(cur);
		const FXString v[7] = { lowerCopy(domain.realm.text()).c_str(), accountTokenDisplay("*" + security.owner, principals), formatGeneralizedTimeLocal(g->whenCreated), formatGeneralizedTimeLocal(g->whenChanged),
		                        FXStringVal((FXint)(g->version >> 16)), FXStringVal((FXint)(g->version & 0xFFFF)), g->guid.c_str() };
		for (int i = 0; i < 7; i++) detail[i]->setText(v[i]);
		gpoStatus->setCurrentItem(g->flags & 3);
		if (gpoTabs->getCurrent() == 2) showSettings(); else if (settingsFor != g->guid) settings->clearItems();
		getApp()->endWaitCursor();
	}
	void showSettings() {
		const Node n = treeNode();
		if (n.guid.empty() || settingsFor == n.guid) return;
		getApp()->beginWaitCursor();
		settings->clearItems();
		shownSettings = report(this, domain, n.guid);
		settingsFor = n.guid;
		for (auto& s : shownSettings) settings->appendItem((s.part + "\t" + s.name + "\t" + s.value + "\t" + s.section).c_str());
		if (shownSettings.empty()) settings->appendItem("\tKeine Einstellungen definiert.");
		getApp()->endWaitCursor();
	}

	// ---- Befehle -------------------------------------------------------
	bool writeLinks(const std::string& dn, const std::vector<GpLinkEntry>& v) {
		FXString e;
		if (!adops::ldbChange(this, adops::modify(dn, "gPLink", encodeGpLink(v)), e)) { fail("Die Verknüpfungen konnten nicht geändert werden:\n" + e); return false; }
		if (lowerCopy(dn) == lowerCopy(domain.baseDN.text())) { FXString note; if (!recomputeDomainAccountPolicy(domain, note)) ice2kui::warning(this, MBOX_OK, TITLE, "%s", note.text()); }
		return true;
	}
	void linkOption(int bit) {
		const Node n = subject();
		if (n.kind != LINK || !root()) return;
		std::vector<GpLinkEntry> v = parseGpLink(ldapiReadAttr(n.dn, "gPLink"));
		for (auto& l : v) if (lowerCopy(l.guid) == lowerCopy(n.guid)) l.options ^= bit;
		if (writeLinks(n.dn, v)) reload();
	}
	void moveLink(int delta) {
		const Node n = treeNode();
		const int r = linkList->currentRow();
		if (r < 0 || !root()) return;
		std::vector<GpLinkEntry> v = parseGpLink(ldapiReadAttr(n.dn, "gPLink"));
		const int a = (int)v.size() - 1 - r, b = a - delta;
		if (a < 0 || b < 0 || b >= (int)v.size()) return;
		std::swap(v[a], v[b]);
		if (writeLinks(n.dn, v)) { reload(); linkList->selectRow(r + delta); }
	}
	bool linkTo(const std::string& dn, const std::string& guid) {
		std::vector<GpLinkEntry> v = parseGpLink(ldapiReadAttr(dn, "gPLink"));
		for (auto& l : v) if (lowerCopy(l.guid) == lowerCopy(guid)) { fail("Dieses Gruppenrichtlinienobjekt ist hier bereits verknüpft."); return false; }
		GpLinkEntry e;
		e.dn = gpoDn(domain, guid); e.guid = guid;
		v.insert(v.begin(), e);        // neue Verknüpfung: niedrigster Rang
		return writeLinks(dn, v);
	}
	bool nameTaken(const std::string& n, const std::string& except = "") { for (auto& g : gpos) if (lowerCopy(g.displayName) == lowerCopy(n) && lowerCopy(g.guid) != lowerCopy(except)) return true; return false; }
	// legt ein leeres GPO an; "" = abgebrochen oder Fehler
	std::string createNew(const char* title, FXString name) {
		if (!mmc::askText(this, title, "Name:", name, true)) return "";
		name = name.trim();
		if (name.empty()) return "";
		if (nameTaken(name.text())) { fail("Es gibt bereits ein Gruppenrichtlinienobjekt mit diesem Namen."); return ""; }
		FXString e;
		getApp()->beginWaitCursor();
		const bool ok = createGpo(this, name, e);
		getApp()->endWaitCursor();
		if (!ok) { fail(e); return ""; }
		for (auto& g : listGposLdapi(domain.baseDN)) if (g.displayName == name.text()) return g.guid;
		return "";
	}
	void removeSelected() {
		const Node n = subject();
		if (!root()) return;
		if (n.kind == LINK) {
			if (ice2kui::question(this, MBOX_YES_NO, TITLE, "Möchten Sie die Verknüpfung \"%s\" löschen?\n\nDas Gruppenrichtlinienobjekt selbst bleibt erhalten.", gpoName(n.guid).c_str()) != MBOX_CLICKED_YES) return;
			std::vector<GpLinkEntry> v = parseGpLink(ldapiReadAttr(n.dn, "gPLink"));
			v.erase(std::remove_if(v.begin(), v.end(), [&](const GpLinkEntry& l) { return lowerCopy(l.guid) == lowerCopy(n.guid); }), v.end());
			if (writeLinks(n.dn, v)) reload();
			return;
		}
		if (n.kind != GPO) return;
		if (n.guid == "{31B2F340-016D-11D2-945F-00C04FB984F9}" || n.guid == "{6AC1786C-016F-11D2-945F-00C04FB984F9}") { fail("Dieses Gruppenrichtlinienobjekt gehört zur Domäne und kann nicht gelöscht werden."); return; }
		std::vector<Container> linked;
		std::string where;
		for (auto& c : containers) for (auto& l : c.links) if (lowerCopy(l.guid) == lowerCopy(n.guid)) { linked.push_back(c); where += "\n    " + placeName(c); break; }
		if (ice2kui::question(this, MBOX_YES_NO, TITLE, "Möchten Sie das Gruppenrichtlinienobjekt \"%s\" löschen?%s%s\n\nDas lässt sich nur mit einer Sicherung rückgängig machen.", gpoName(n.guid).c_str(),
		        linked.empty() ? "" : "\n\nDiese Verknüpfungen werden ebenfalls gelöscht:", where.c_str()) != MBOX_CLICKED_YES) return;
		FXString e;
		// Erst die Richtlinie: samba-tool nimmt die Verknüpfungen in derselben
		// Transaktion mit. Scheitert es, bleibt alles, wie es war.
		if (!deleteGpoCompletely(this, n.guid.c_str(), e)) fail(e);
		else for (auto& c : linked) {
			const std::vector<GpLinkEntry> now = parseGpLink(ldapiReadAttr(c.dn, "gPLink"));
			std::vector<GpLinkEntry> v;
			for (auto& l : now) if (lowerCopy(l.guid) != lowerCopy(n.guid)) v.push_back(l);
			if (v.size() != now.size() && !writeLinks(c.dn, v)) break;
		}
		reload();
	}
	void edit() {
		const Node n = subject();
		const GpoSummary* g = gpo(n.guid);
		if (!g) return;
		GpoEditorWindow(this, domain, g->guid, g->displayName.c_str()).execute(PLACEMENT_SCREEN);
		reload();
	}
	void setStatus(int flags) {
		const Node n = subject();
		const GpoSummary* g = gpo(n.guid);
		if (!g || flags == g->flags) return;
		if (!root()) { gpoStatus->setCurrentItem(g->flags & 3); return; }
		if (ice2kui::question(this, MBOX_YES_NO, TITLE, "Möchten Sie den Status von \"%s\" auf \"%s\" ändern?", g->displayName.c_str(), statusText(flags)) != MBOX_CLICKED_YES) { gpoStatus->setCurrentItem(g->flags & 3); return; }
		FXString e;
		if (!adops::ldbChange(this, adops::modify(gpoDn(domain, g->guid), "flags", std::to_string(flags)), e)) fail(e);
		else if (gpoLinkedToDomainRoot(domain, g->guid)) recomputeDomainAccountPolicy(domain, e);
		reload();
	}
	void pickGpo() {
		const Node n = treeNode();
		if (!root()) return;
		Dlg d(this, "Gruppenrichtlinienobjekt auswählen");
		mmc::List* l = nullptr;
		std::string guid;
		d.okCancel([&] { const int r = l->currentRow(); if (r < 0) return d.fail("Wählen Sie ein Gruppenrichtlinienobjekt aus."); guid = gpos[r].guid; return true; });
		new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,420,1);
		ice2kui::text(&d, "Gruppenrichtlinienobjekte:");
		l = ice2kui::listBox(&d, 240, { { "Name", 390 } });
		for (auto& g : gpos) l->appendItem(g.displayName.c_str(), icoGpo, icoGpo);
		if (d.execute(PLACEMENT_OWNER) && linkTo(n.dn, guid)) reload();
	}
	void doBackup(std::vector<GpoSummary> which) {
		if (which.empty() || !root()) return;
		Dlg d(this, which.size() == 1 ? "Gruppenrichtlinienobjekt sichern" : "Alle Gruppenrichtlinienobjekte sichern");
		FXTextField *dir = nullptr, *note = nullptr;
		std::string made;
		d.okCancel([&] {
			const std::string p = trimmed(dir->getText());
			if (p.size() < 2 || p[0] != '/') return d.fail("Geben Sie einen vollständigen Pfad an.");
			getApp()->beginWaitCursor();
			FXString e;
			std::string bad;
			for (auto& g : which) if (!backupGpo(domain, g, p, trimmed(note->getText()), made, e)) bad += g.displayName + ": " + e.text() + "\n";
			getApp()->endWaitCursor();
			return d.fail(bad.empty() ? "" : "Die Sicherung ist fehlgeschlagen:\n\n" + bad);
		});
		ice2kui::text(&d, "&Speicherort:"); dir = ice2kui::field(&d, BACKUP_DIR, 50);
		ice2kui::text(&d, "&Beschreibung:"); note = ice2kui::field(&d, "", 50);
		if (d.execute(PLACEMENT_OWNER)) ice2kui::information(this, MBOX_OK, TITLE, which.size() == 1 ? "Das Gruppenrichtlinienobjekt wurde gesichert:\n%s" : "Die Gruppenrichtlinienobjekte wurden gesichert. Zuletzt:\n%s", made.c_str());
	}
	// only: nur Sicherungen dieses GPO; title/pick: Sicherung auswählen
	bool chooseBackup(const char* title, const char* text, const std::string& only, Backup& chosen) {
		Dlg d(this, title);
		FXTextField* dir = nullptr;
		mmc::List* l = nullptr;
		std::vector<Backup> v;
		d.okCancel([&] { const int r = l->currentRow(); if (r < 0) return d.fail("Wählen Sie eine Sicherung aus."); chosen = v[r]; return true; });
		new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,560,1);
		ice2kui::text(&d, text);
		FXHorizontalFrame* row = ice2kui::row(&d);
		ice2kui::label(row, "&Speicherort:");
		dir = ice2kui::field(row, BACKUP_DIR);
		auto fill = [&] {
			v.clear(); l->clearItems();
			for (auto& b : listBackups(trimmed(dir->getText()))) if (only.empty() || lowerCopy(b.guid) == lowerCopy(only)) {
				v.push_back(b);
				l->appendItem((b.name + "\t" + b.time + "\t" + b.comment).c_str(), icoGpo, icoGpo);
			}
		};
		d.button(row, "A&nzeigen", fill);
		l = ice2kui::listBox(&d, 220, { { "Name", 210 }, { "Zeitstempel", 140 }, { "Beschreibung", 190 } });
		fill();
		return d.execute(PLACEMENT_OWNER);
	}
	void restoreFrom(const std::string& only) {
		Backup b;
		if (!root() || !chooseBackup(only.empty() ? "Sicherungen verwalten" : "Von Sicherung wiederherstellen", "Wählen Sie die Sicherung aus, die wiederhergestellt werden soll:", only, b)) return;
		const GpoSummary* g = gpo(b.guid);
		if (!g && nameTaken(b.name)) { fail(("Es gibt inzwischen ein anderes Gruppenrichtlinienobjekt mit dem Namen \"" + b.name + "\".\nBenennen Sie es vorher um.").c_str()); return; }
		if (ice2kui::question(this, MBOX_YES_NO, TITLE, g ? "Der jetzige Inhalt von \"%s\" wird durch die Sicherung vom %s ersetzt.\nVerknüpfungen ändern sich nicht.\n\nMöchten Sie den Vorgang fortsetzen?"
		        : "\"%s\" wird mit dem Stand vom %s neu angelegt.\nVerknüpfungen müssen Sie danach selbst wieder anlegen.\n\nMöchten Sie den Vorgang fortsetzen?", b.name.c_str(), b.time.c_str()) != MBOX_CLICKED_YES) return;
		run([&](FXString& e) { return restoreGpo(this, domain, b, b.guid, false, e); }, "Das Gruppenrichtlinienobjekt wurde wiederhergestellt.");
	}
	void run(std::function<bool(FXString&)> f, const char* done) {
		FXString e;
		getApp()->beginWaitCursor();
		const bool ok = f(e);
		getApp()->endWaitCursor();
		reload();
		if (ok) ice2kui::information(this, MBOX_OK, TITLE, "%s", done); else fail(e);
	}
	void copyGpo() {
		const GpoSummary* p = gpo(subject().guid);
		if (!p || !root()) return;
		const GpoSummary src = *p;
		const std::string guid = createNew("Gruppenrichtlinienobjekt kopieren", ("Kopie von " + src.displayName).c_str());
		if (guid.empty()) return;
		run([&](FXString& e) {
			const std::string tmp = "/var/lib/ice2k/gpo-kopie";
			std::string made, out;
			bool ok = backupGpo(domain, src, tmp, "", made, e);
			if (ok) { Backup b; b.dir = made; b.guid = src.guid; ok = restoreGpo(this, domain, b, guid, true, e); }
			sh("rm -rf /var/lib/ice2k/gpo-kopie", {}, out);
			return ok;
		}, "Das Gruppenrichtlinienobjekt wurde kopiert. Die Kopie ist noch nirgends verknüpft.");
	}
	void importSettings() {
		const GpoSummary* g = gpo(subject().guid);
		Backup b;
		if (!g || !root()) return;
		const std::string guid = g->guid, name = g->displayName;
		if (!chooseBackup("Einstellungen importieren", "Wählen Sie die Sicherung aus, deren Einstellungen übernommen werden sollen:", "", b)) return;
		if (ice2kui::question(this, MBOX_YES_NO, TITLE, "Alle Einstellungen in \"%s\" werden durch die aus \"%s\" (%s) ersetzt.\n\nMöchten Sie den Vorgang fortsetzen?", name.c_str(), b.name.c_str(), b.time.c_str()) != MBOX_CLICKED_YES) return;
		run([&](FXString& e) { return restoreGpo(this, domain, b, guid, true, e); }, "Die Einstellungen wurden importiert.");
	}
	void saveReport() {
		const GpoSummary* g = gpo(treeNode().guid);
		if (!g) return;
		showSettings();
		std::string safe = g->displayName;
		for (char& c : safe) if (strchr("/\\:*?\"<>|", c)) c = '_';
		FXString f = FXFileDialog::getSaveFilename(this, "Bericht speichern", (safe + ".html").c_str(), "HTML-Datei (*.html)\nAlle Dateien (*)");
		if (f.empty()) return;
		if (FXStat::exists(f) && ice2kui::question(this, MBOX_YES_NO, TITLE, "Die Datei %s ist bereits vorhanden.\nMöchten Sie sie ersetzen?", f.text()) != MBOX_CLICKED_YES) return;
		std::vector<std::string> links, filter;
		for (auto& c : containers) for (auto& l : c.links) if (lowerCopy(l.guid) == lowerCopy(g->guid)) links.push_back(placeName(c));
		for (auto& s : security.applies) filter.push_back(accountTokenDisplay("*" + s, principals).text());
		std::ofstream o(f.text());
		o << reportHtml(*g, lowerCopy(domain.realm.text()), links, filter, shownSettings);
		o.close();
		if (!o.good()) fail("Die Datei konnte nicht geschrieben werden.");
	}
	void addFilter() {
		if (!root() || !gpo(treeNode().guid)) return;
		std::vector<GroupEntry> v;
		for (auto& p : principals) if (!p.sid.empty() && std::find(security.applies.begin(), security.applies.end(), p.sid) == security.applies.end()) v.push_back(p);
		GroupPickerDialog dlg(this, domain.realm, v, "Benutzer, Computer oder Gruppen auswählen", resico_users);
		if (!dlg.execute(PLACEMENT_OWNER) || dlg.getResult().empty()) return;
		for (int i : dlg.getResult()) addApply(security, v[i].sid);
		saveFilter();
	}
	void removeFilter() {
		const int r = filterList->currentRow();
		if (r < 0 || !root()) return;
		if (ice2kui::question(this, MBOX_YES_NO, TITLE, "Soll das Gruppenrichtlinienobjekt für \"%s\" nicht mehr gelten?\n\nDas Leserecht bleibt bestehen. Computer brauchen es, um Richtlinien für Benutzer zu laden.",
		        filterList->rowText(r).text()) != MBOX_CLICKED_YES) return;
		removeApply(security, security.applies[r]);
		saveFilter();
	}
	void saveFilter() {
		FXString e;
		getApp()->beginWaitCursor();
		const bool ok = writeSecurity(this, domain, security, e);
		getApp()->endWaitCursor();
		if (!ok) fail(e);
		reload();
	}

	// ---- WMI-Filter ----------------------------------------------------
	const WmiFilter* wmiAt(const std::string& dn) const { for (auto& f : wmi) if (lowerCopy(f.dn) == lowerCopy(dn)) return &f; return nullptr; }
	void editWmi(WmiFilter f) {
		if (!root()) return;
		if (!f.readable) { fail("Die Abfragen dieses Filters haben einen unbekannten Aufbau.\nBearbeiten Sie ihn mit der Gruppenrichtlinienverwaltung von Windows."); return; }
		Dlg d(this, f.dn.empty() ? "Neuer WMI-Filter" : "WMI-Filter bearbeiten");
		FXTextField *name = nullptr, *note = nullptr, *space = nullptr, *query = nullptr;
		mmc::List* l = nullptr;
		auto fill = [&] { l->clearItems(); for (auto& q : f.queries) l->appendItem((q.space + "\t" + q.text).c_str()); };
		auto take = [&](wmifilter::Query& q) { q.space = trimmed(space->getText()); q.text = trimmed(query->getText()); return d.fail(wmifilter::problem(q)); };
		d.okCancel([&] {
			f.name = trimmed(name->getText()); f.comment = trimmed(note->getText());
			if (f.name.empty()) return d.fail("Geben Sie einen Namen ein.");
			for (auto& x : wmi) if (lowerCopy(x.name) == lowerCopy(f.name) && x.dn != f.dn) return d.fail("Es gibt bereits einen WMI-Filter mit diesem Namen.");
			if (f.queries.empty()) return d.fail("Fügen Sie mindestens eine Abfrage hinzu.");
			FXString e;
			return d.fail(saveWmiFilter(this, domain, f, e) ? "" : e.text());
		});
		new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,600,1);
		ice2kui::text(&d, "&Name:"); name = ice2kui::field(&d, f.name);
		ice2kui::text(&d, "&Beschreibung:"); note = ice2kui::field(&d, f.comment);
		FXVerticalFrame* g = ice2kui::group(&d, "Abfragen (alle müssen zutreffen)");
		l = ice2kui::listBox(g, 110, { { "Namespace", 110 }, { "Abfrage", 440 } });
		ice2kui::text(g, "Name&space:"); space = ice2kui::field(g, "root\\CIMv2");
		ice2kui::text(g, "Ab&frage:"); query = ice2kui::field(g, "");
		FXHorizontalFrame* r = ice2kui::row(g);
		d.button(r, "&Hinzufügen", [&] { wmifilter::Query q; if (take(q)) { f.queries.push_back(q); fill(); query->setText(""); } });
		d.button(r, "&Ändern", [&] { const int i = l->currentRow(); wmifilter::Query q; if (i < 0) { d.fail("Wählen Sie in der Liste eine Abfrage aus."); return; } if (take(q)) { f.queries[i] = q; fill(); } });
		d.button(r, "&Entfernen", [&] { const int i = l->currentRow(); if (i >= 0) { f.queries.erase(f.queries.begin() + i); fill(); } });
		l->setTarget(d.on([&] { const int i = l->currentRow(); if (i >= 0 && i < (int)f.queries.size()) { space->setText(f.queries[i].space.c_str()); query->setText(f.queries[i].text.c_str()); } }, SEL_SELECTED));
		fill();
		d.focus(name);
		if (d.execute(PLACEMENT_OWNER)) reload();
	}
	void deleteWmi() {
		const WmiFilter* p = wmiAt(subject().dn);
		if (!p || !root()) return;
		const WmiFilter f = *p;
		std::vector<GpoSummary> by;
		std::string names;
		for (auto& g : gpos) { auto it = wmiOf.find(lowerCopy(g.guid)); if (it != wmiOf.end() && lowerCopy(it->second) == lowerCopy(f.id)) { by.push_back(g); names += "\n    " + g.displayName; } }
		if (ice2kui::question(this, MBOX_YES_NO, TITLE, "Möchten Sie den WMI-Filter \"%s\" löschen?%s%s", f.name.c_str(), by.empty() ? "" : "\n\nDiese Gruppenrichtlinienobjekte gelten danach ohne Filter, also für mehr Computer als bisher:", names.c_str()) != MBOX_CLICKED_YES) return;
		FXString e;
		for (auto& g : by) if (!setWmi(g.guid, "", e)) { fail(e); reload(); return; }
		if (!adops::deleteDn(this, f.dn, e)) fail(e);
		reload();
	}
	bool setWmi(const std::string& guid, const std::string& id, FXString& e) {
		return adops::ldbChange(this, adops::dnLine(gpoDn(domain, guid)) + "changetype: modify\nreplace: gPCWQLFilter\n" + (id.empty() ? "" : ldifAttrLine("gPCWQLFilter", wmifilter::link(lowerCopy(domain.realm.text()), id))) + "-\n\n", e);
	}
	void chooseWmi() {
		const GpoSummary* g = gpo(treeNode().guid);
		const int i = wmiBox->getCurrentItem();
		if (!g || i > (int)wmi.size()) return;
		FXString e;
		if (root() && ice2kui::question(this, MBOX_YES_NO, TITLE, i ? "Soll \"%s\" nur noch gelten, wo der WMI-Filter \"%s\" zutrifft?\n\nLinux-Clients mit samba-gpupdate werten WMI-Filter nicht aus." : "Soll \"%s\" ohne WMI-Filter gelten?%s",
		        g->displayName.c_str(), i ? wmi[i - 1].name.c_str() : "") == MBOX_CLICKED_YES && !setWmi(g->guid, i ? wmi[i - 1].id : "", e)) fail(e);
		reload();
	}

	// ---- Delegierung ---------------------------------------------------
	bool protectedSid(const std::string& sid) {
		const std::string d = domainSid(domain);
		return sid == "S-1-5-18" || sid == d + "-512" || sid == d + "-519";
	}
	bool askLevel(const FXString& who, Level& level) {
		Dlg d(this, "Gruppe oder Benutzer hinzufügen");
		FXListBox* b = nullptr;
		d.okCancel([&] { level = (Level)b->getCurrentItem(); return true; });
		new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,400,1);
		ice2kui::text(&d, who);
		ice2kui::text(&d, "&Berechtigungen:");
		b = new FXListBox(&d, NULL, 0, ice2kui::FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
		for (int i = 0; i < 3; i++) b->appendItem(LEVELS[i]);
		b->setNumVisible(3);
		b->setCurrentItem(std::min((int)level, 2));
		return d.execute(PLACEMENT_OWNER);
	}
	std::vector<GroupEntry> pickPrincipals(const std::function<bool(const std::string&)>& skip) {
		std::vector<GroupEntry> v, out;
		for (auto& p : principals) if (!p.sid.empty() && !skip(p.sid)) v.push_back(p);
		GroupPickerDialog dlg(this, domain.realm, v, "Benutzer, Computer oder Gruppen auswählen", resico_users);
		if (dlg.execute(PLACEMENT_OWNER)) for (int i : dlg.getResult()) out.push_back(v[i]);
		return out;
	}
	void addDelegate() {
		if (!root() || !gpo(treeNode().guid)) return;
		auto who = pickPrincipals([&](const std::string& s) { for (auto& t : trusteeRows) if (t.sid == s) return true; return false; });
		Level level = LEVEL_READ;
		if (who.empty() || !askLevel(who.size() == 1 ? who[0].cn : FXStringVal((FXint)who.size()) + " Konten", level)) return;
		for (auto& w : who) setLevel(security.sd, w.sid, level);
		saveFilter();
	}
	void changeDelegate() {
		const int r = delegates->currentRow();
		if (r < 0 || !root()) return;
		const Trustee t = trusteeRows[r];
		if (protectedSid(t.sid)) { fail("Diese Berechtigung gehört zum Betrieb der Domäne und kann nicht geändert werden."); return; }
		Level level = t.level > LEVEL_FULL ? LEVEL_READ : t.level;
		if (!askLevel(accountTokenDisplay("*" + t.sid, principals), level)) return;
		setLevel(security.sd, t.sid, level);
		saveFilter();
	}
	void removeDelegate() {
		const int r = delegates->currentRow();
		if (r < 0 || !root()) return;
		const Trustee t = trusteeRows[r];
		if (protectedSid(t.sid)) { fail("Diese Berechtigung gehört zum Betrieb der Domäne und kann nicht entfernt werden."); return; }
		if (t.inherited) { fail("Diese Berechtigung ist geerbt und lässt sich hier nicht entfernen."); return; }
		const bool everyone = t.sid == "S-1-5-11" || t.sid == domainSid(domain) + "-515";
		if (ice2kui::question(this, MBOX_YES_NO, TITLE, "Möchten Sie alle Berechtigungen von \"%s\" an diesem Gruppenrichtlinienobjekt entfernen?%s", accountTokenDisplay("*" + t.sid, principals).text(),
		        everyone ? "\n\nAchtung: Computer brauchen das Leserecht, um auch Richtlinien für Benutzer zu laden. Ohne es gilt dieses Objekt möglicherweise bei niemandem mehr." : "") != MBOX_CLICKED_YES) return;
		dropTrustee(security.sd, t.sid, true);
		saveFilter();
	}
	void saveLinkers() {
		FXString e;
		if (!linkSecurity.sd.hasDacl) e = "Die Berechtigungen des Containers konnten nicht gelesen werden.";
		else adops::ldbChange(this, adops::modify(linkSecurity.dn, "nTSecurityDescriptor", formatSddl(linkSecurity.sd, domainSid(domain))), e);
		if (!e.empty()) fail(e);
		reload();
	}
	void addLinker() {
		if (!root()) return;
		auto who = pickPrincipals([&](const std::string& s) { for (auto& l : linkerRows) if (l.sid == s) return true; return false; });
		for (auto& w : who) for (auto g : LINK_GUIDS) {
			SddlAce a;
			a.type = "OA"; a.flags = "CI"; a.mask = 0x30; a.objGuid = g; a.sid = w.sid;
			insertAce(linkSecurity.sd, a);
		}
		if (!who.empty()) saveLinkers();
	}
	void removeLinker() {
		const int r = linkDelegates->currentRow();
		if (r < 0 || !root()) return;
		const Linker l = linkerRows[r];
		if (!l.removable) { fail("Diese Berechtigung ist geerbt oder Teil allgemeiner Rechte.\nÄndern Sie sie in \"Active Directory-Benutzer und -Computer\", Register \"Sicherheit\"."); return; }
		if (ice2kui::question(this, MBOX_YES_NO, TITLE, "Soll \"%s\" hier keine Gruppenrichtlinienobjekte mehr verknüpfen dürfen?", accountTokenDisplay("*" + l.sid, principals).text()) != MBOX_CLICKED_YES) return;
		auto& v = linkSecurity.sd.aces;
		v.erase(std::remove_if(v.begin(), v.end(), [&](const SddlAce& a) { const std::string g = lowerCopy(a.objGuid); return a.sid == l.sid && a.type == "OA" && !has(a, "ID") && (g == LINK_GUIDS[0] || g == LINK_GUIDS[1]); }), v.end());
		saveLinkers();
	}

	// ---- Modellierung ----------------------------------------------------
	static std::string parentDn(const std::string& dn) { auto p = splitDnEscaped(dn); return p.empty() || dn.size() <= p[0].size() ? "" : dn.substr(p[0].size() + 1); }
	void evaluate(Model& m, const char* part, const std::vector<Effective>& list, const Subject& who) {
		const bool machine = !strcmp(part, "Computer");
		std::set<std::string> seen;
		for (auto& e : list) {
			const GpoSummary* g = gpo(e.guid);
			if (!g || !seen.insert(lowerCopy(e.guid)).second) continue;
			Outcome o;
			o.part = part; o.guid = e.guid; o.place = e.place + (e.enforced ? " (Erzwungen)" : "");
			const Security sec = readSecurity(domain, e.guid);
			if (g->flags & (machine ? 2 : 1)) o.reason = machine ? "Computerkonfiguration deaktiviert" : "Benutzerkonfiguration deaktiviert";
			else if (!(machine ? g->version & 0xFFFF : g->version >> 16)) o.reason = "Leer";
			else if (!granted(sec.sd, who.sids, 0x100, APPLY_GUID) || !granted(sec.sd, who.sids, 0x10, NULL)) o.reason = "Sicherheitsfilterung";
			else if (!machine && !m.computer.sids.empty() && !granted(sec.sd, m.computer.sids, 0x10, NULL)) o.reason = "Der Computer darf das Objekt nicht lesen";
			else o.applied = true;
			m.gpos.push_back(o);
		}
	}
	Model calculate(const std::string& userDn, const std::string& userName, const std::string& computerDn, const std::string& computerName, const std::string& siteDn) {
		Model m;
		if (!userDn.empty()) m.user = readSubject(userDn, userName);
		if (!computerDn.empty()) m.computer = readSubject(computerDn, computerName);
		if (Container* s = container(siteDn)) m.site = s->name;
		std::vector<Effective> forComputer;
		if (!computerDn.empty()) {
			forComputer = effective(parentDn(computerDn), siteDn);
			evaluate(m, "Computer", forComputer, m.computer);
			for (auto& o : m.gpos) if (o.applied && (m.loopback = loopbackMode(domain, o.guid))) break;
		}
		if (!userDn.empty()) {
			std::vector<Effective> v = m.loopback == 2 ? std::vector<Effective>() : effective(parentDn(userDn), siteDn);
			if (m.loopback) v.insert(v.begin(), forComputer.begin(), forComputer.end());      // die des Computers gewinnen
			evaluate(m, "Benutzer", v, m.user);
		}
		std::map<std::string, std::vector<Setting> > cache;
		std::set<std::string> done;
		for (auto& o : m.gpos) if (o.applied) {
			auto it = cache.find(o.guid);
			if (it == cache.end()) it = cache.insert({ o.guid, report(this, domain, o.guid) }).first;
			for (auto& s : it->second) {
				if (s.part != o.part) continue;
				// Kontorichtlinien gelten nur von der Domänenebene
				if (!s.section.compare(0, 42, "Sicherheitseinstellungen/Kontorichtlinien/") && o.place.compare(0, containers[0].name.size(), containers[0].name)) continue;
				if (!s.section.compare(0, 42, "Sicherheitseinstellungen/Kontorichtlinien/") && o.place.find('/') != std::string::npos) continue;
				if (cumulative(s) || done.insert(s.part + "|" + s.section + "|" + s.name).second) m.settings.push_back({ s, o.guid });
			}
		}
		return m;
	}
	void showModel(const Model& m) {
		Dlg d(this, "Gruppenrichtlinienmodellierung");
		FXHorizontalFrame* b = d.buttons();
		d.button(b, "&Bericht speichern...", [&] {
			const FXString f = FXFileDialog::getSaveFilename(&d, "Bericht speichern", "Modellierung.html", "HTML-Datei (*.html)\nAlle Dateien (*)");
			if (f.empty() || (FXStat::exists(f) && ice2kui::question(&d, MBOX_YES_NO, TITLE, "Die Datei %s ist bereits vorhanden.\nMöchten Sie sie ersetzen?", f.text()) != MBOX_CLICKED_YES)) return;
			std::ofstream o(f.text());
			o << modelHtml(m, [&](const std::string& g) { return gpoName(g); });
			o.close();
			if (!o.good()) fail("Die Datei konnte nicht geschrieben werden.");
		});
		d.button(b, "Schließen", [&] { d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
		ice2kui::text(&d, ("Benutzer: " + (m.user.name.empty() ? "(keiner)" : m.user.name) + "     Computer: " + (m.computer.name.empty() ? "(keiner)" : m.computer.name) + "     Standort: " + (m.site.empty() ? "(keiner)" : m.site) +
			(m.loopback ? std::string("\nLoopbackverarbeitung: ") + (m.loopback == 2 ? "Ersetzen" : "Zusammenführen") : "")).c_str());
		ice2kui::text(&d, "WMI-Filter kann nur der Computer selbst auswerten. Hier gelten sie als erfüllt.");
		FXTabBook* t = new FXTabBook(&d, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X);
		auto page = [&](const char* title) { new FXTabItem(t, title, NULL); return new FXVerticalFrame(t, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X, 0,0,0,0, 10,10,10,10, 0,6); };
		FXVerticalFrame* p = page("Gruppenrichtlinienobjekte");
		new FXFrame(p, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,820,1);
		mmc::List* l = ice2kui::listBox(p, 340, { { "Teil", 75 }, { "Gruppenrichtlinienobjekt", 210 }, { "Ergebnis", 230 }, { "Speicherort", 180 }, { "WMI-Filter", 110 } });
		for (auto& o : m.gpos) {
			std::string f;
			auto it = wmiOf.find(lowerCopy(o.guid));
			if (it != wmiOf.end()) for (auto& w : wmi) if (lowerCopy(w.id) == lowerCopy(it->second)) f = w.name;
			FXIcon* ic = o.applied ? icoGpo : icoGpoOff;
			l->appendItem((o.part + "\t" + gpoName(o.guid) + "\t" + (o.applied ? "Angewendet" : "Abgelehnt: " + o.reason) + "\t" + o.place + "\t" + f).c_str(), ic, ic);
		}
		p = page("Einstellungen");
		l = ice2kui::listBox(p, 340, { { "Teil", 75 }, { "Richtlinie", 230 }, { "Einstellung", 170 }, { "Ausschlaggebendes Objekt", 170 }, { "Zweig", 260 } });
		for (auto& w : m.settings) l->appendItem((w.s.part + "\t" + w.s.name + "\t" + w.s.value + "\t" + gpoName(w.guid) + "\t" + w.s.section).c_str());
		if (m.settings.empty()) l->appendItem("\tKeine Einstellungen.");
		d.execute(PLACEMENT_OWNER);
	}
	void model() {
		std::vector<GroupEntry> people, machines;
		for (int k = 0; k < 2; k++) for (auto& r : ldapiSearch(domain.baseDN.text(), "sub", k ? "(objectClass=computer)" : "(&(objectCategory=person)(objectClass=user)(!(objectClass=computer)))", { "cn", "sAMAccountName" })) {
			GroupEntry e;
			e.dn = ldifFirst(r, "dn"); e.cn = ldifFirst(r, "cn").c_str(); e.sam = ldifFirst(r, "sAMAccountName").c_str(); e.folder = dnToFolder(e.dn); e.icon = k ? resico_server : resico_user;
			(k ? machines : people).push_back(e);
		}
		Dlg d(this, "Gruppenrichtlinienmodellierungs-Assistent");
		FXTextField *user = nullptr, *computer = nullptr;
		FXListBox* site = nullptr;
		std::vector<std::string> sites = { "" };
		GroupEntry u, c;
		auto find = [&](FXTextField* f, const std::vector<GroupEntry>& v, GroupEntry& out) {
			const std::string t = lowerCopy(trimmed(f->getText()));
			out = GroupEntry();
			if (t.empty()) return true;
			for (auto& e : v) if (t == lowerCopy(e.sam.text()) || t + "$" == lowerCopy(e.sam.text()) || t == lowerCopy(e.cn.text())) { out = e; return true; }
			return false;
		};
		int siteNo = 0;
		d.okCancel([&] {
			if (!find(user, people, u)) return d.fail("Diesen Benutzer gibt es nicht.");
			if (!find(computer, machines, c)) return d.fail("Diesen Computer gibt es nicht.");
			if (u.dn.empty() && c.dn.empty()) return d.fail("Geben Sie einen Benutzer, einen Computer oder beides an.");
			siteNo = site->getCurrentItem();
			return true;
		});
		ice2kui::text(&d, "Für wen sollen die Richtlinien berechnet werden? Es zählt, wo das Konto jetzt liegt und\nin welchen Gruppen es ist. Am Verzeichnis wird nichts geändert.");
		auto line = [&](const char* text, FXTextField*& f, const std::vector<GroupEntry>& v, const char* title) {
			ice2kui::text(&d, text);
			FXHorizontalFrame* r = ice2kui::row(&d);
			f = ice2kui::field(r, "");
			FXTextField* to = f;
			d.button(r, "Durchsuchen...", [this, &d, &v, to, title] { GroupPickerDialog p(&d, domain.realm, v, title, resico_user); if (p.execute(PLACEMENT_OWNER) && !p.getResult().empty()) to->setText(v[p.getResult()[0]].sam); });
		};
		line("&Benutzer:", user, people, "Benutzer auswählen");
		line("&Computer:", computer, machines, "Computer auswählen");
		ice2kui::text(&d, "&Standort:");
		site = new FXListBox(&d, NULL, 0, ice2kui::FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
		site->appendItem("(keiner)");
		for (auto& x : containers) if (x.kind == SITE) { site->appendItem(x.name.c_str()); sites.push_back(x.dn); }
		site->setNumVisible(std::min(8, site->getNumItems()));
		if (sites.size() == 2) site->setCurrentItem(1);
		d.focus(user);
		if (!d.execute(PLACEMENT_OWNER)) return;
		getApp()->beginWaitCursor();
		const Model m = calculate(u.dn, u.cn.text(), c.dn, c.cn.text(), sites[siteNo]);
		getApp()->endWaitCursor();
		if ((!u.dn.empty() && m.user.sids.empty()) || (!c.dn.empty() && m.computer.sids.empty())) { fail("Die Gruppen des Kontos konnten nicht gelesen werden."); return; }
		showModel(m);
	}

	void menu(FXMenuPane* m, const Node& n, bool fromTree) {
		if (n.kind == DOMAIN_ || n.kind == OU || n.kind == SITE) {
			if (!fromTree) return;
			if (n.kind != SITE) item(m, "Gruppenrichtlinienobjekt &hier erstellen und verknüpfen...", "newlinked");
			item(m, "&Vorhandenes Gruppenrichtlinienobjekt verknüpfen...", "link");
			if (n.kind != SITE) { Container* c = container(n.dn); check(m, "Vererbung &deaktivieren", "block", c && c->blocked); }
		} else if (n.kind == GPOS) {
			if (!fromTree) return;
			item(m, "&Neu...", "new");
			item(m, "&Alle sichern...", "backupall");
			item(m, "&Sicherungen verwalten...", "manage");
		} else if (n.kind == WMIS) {
			if (fromTree) item(m, "&Neu...", "newwmi");
		} else if (n.kind == WMI) {
			item(m, "&Bearbeiten...", "editwmi");
			item(m, "&Löschen", "deletewmi");
		} else if (n.kind == MODEL) {
			if (fromTree) item(m, "Gruppenrichtlinien&modellierungs-Assistent...", "model");
		} else if (n.kind == LINK) {
			int o = 0;
			if (Container* c = container(n.dn)) for (auto& l : c->links) if (lowerCopy(l.guid) == lowerCopy(n.guid)) o = l.options;
			item(m, "&Bearbeiten...", "edit");
			check(m, "Erz&wungen", "enforce", o & GPLINK_OPT_ENFORCE);
			check(m, "&Verknüpfung aktiviert", "enable", !(o & GPLINK_OPT_DISABLE));
			item(m, "&Löschen", "delete");
		} else if (n.kind == GPO) {
			const GpoSummary* g = gpo(n.guid);
			item(m, "&Bearbeiten...", "edit");
			FXMenuPane* s = console->submenu(m, "&Objektstatus");
			static const char* const keys[] = { "status0", "status1", "status2", "status3" };
			for (int i = 0; i < 4; i++) (new FXMenuRadio(s, statusText(i), acts[keys[i]].get(), 0))->setCheck(g && (g->flags & 3) == i);
			item(m, "&Sichern...", "backup");
			item(m, "Von Sicherung &wiederherstellen...", "restore");
			item(m, "Einstellungen &importieren...", "import");
			item(m, "&Kopieren...", "copy");
			item(m, "&Löschen", "delete");
			item(m, "&Umbenennen", "rename");
		}
	}
protected:
	Window() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_PLAIN, ID_LINKS, ID_OTHERLIST, ID_GPOTABS, ID_REFRESH, ID_ABOUT };
	Window(FXApp* a) : FXMainWindow(a, TITLE, NULL, NULL, DECOR_ALL, 0,0,980,600) {
		domain = detectDomain();
		icoRoot = sharedPngIcon(resico_gpedit_domain_policy); icoFolder = sharedPngIcon(resico_gpedit_folder); icoDomain = sharedPngIcon(resico_gpedit_domain);
		icoGpo = sharedPngIcon(resico_gpedit_gpo); icoGpoOff = sharedPngIcon(resico_gpedit_gpo_denied); icoSite = sharedPngIcon(resico_gpedit_site);
		cmd("edit", [this] { edit(); });
		cmd("delete", [this] { removeSelected(); });
		cmd("enforce", [this] { linkOption(GPLINK_OPT_ENFORCE); });
		cmd("enable", [this] { linkOption(GPLINK_OPT_DISABLE); });
		cmd("up", [this] { moveLink(-1); });
		cmd("down", [this] { moveLink(1); });
		cmd("link", [this] { pickGpo(); });
		cmd("new", [this] { if (root() && !createNew("Neues Gruppenrichtlinienobjekt", "Neues Gruppenrichtlinienobjekt").empty()) reload(); });
		cmd("newlinked", [this] {
			const Node n = treeNode();
			if (!root()) return;
			const std::string g = createNew("Neues Gruppenrichtlinienobjekt", "Neues Gruppenrichtlinienobjekt");
			if (!g.empty()) { linkTo(n.dn, g); reload(); }
		});
		cmd("block", [this] {
			Container* c = container(treeNode().dn);
			FXString e;
			if (!c || !root()) return;
			if (!adops::ldbChange(this, adops::modify(c->dn, "gPOptions", c->blocked ? "0" : "1"), e)) fail(e);
			reload();
		});
		cmd("backup", [this] { if (const GpoSummary* g = gpo(subject().guid)) doBackup({ *g }); });
		cmd("backupall", [this] { doBackup(gpos); });
		cmd("manage", [this] { restoreFrom(""); });
		cmd("restore", [this] { restoreFrom(subject().guid); });
		cmd("import", [this] { importSettings(); });
		cmd("copy", [this] { copyGpo(); });
		cmd("rename", [this] {
			const GpoSummary* g = gpo(subject().guid);
			if (!g || !root()) return;
			FXString name = g->displayName.c_str(), e;
			if (!mmc::askText(this, "Umbenennen", "Neuer Name:", name)) return;
			name = name.trim();
			if (name.empty() || name == g->displayName.c_str()) return;
			if (nameTaken(name.text(), g->guid)) { fail("Es gibt bereits ein Gruppenrichtlinienobjekt mit diesem Namen."); return; }
			if (!adops::ldbChange(this, adops::modify(gpoDn(domain, g->guid), "displayName", name.text()), e)) fail(e);
			reload();
		});
		static const char* const keys[] = { "status0", "status1", "status2", "status3" };
		for (int i = 0; i < 4; i++) cmd(keys[i], [this, i] { setStatus(i); });
		cmd("statusbox", [this] { setStatus(gpoStatus->getCurrentItem()); });
		cmd("report", [this] { saveReport(); });
		cmd("addfilter", [this] { addFilter(); });
		cmd("removefilter", [this] { removeFilter(); });
		cmd("newwmi", [this] { editWmi(WmiFilter()); });
		cmd("editwmi", [this] { if (const WmiFilter* f = wmiAt(subject().dn)) editWmi(*f); });
		cmd("deletewmi", [this] { deleteWmi(); });
		cmd("wmibox", [this] { chooseWmi(); });
		cmd("model", [this] { model(); });
		cmd("adddelegate", [this] { addDelegate(); });
		cmd("changedelegate", [this] { changeDelegate(); });
		cmd("removedelegate", [this] { removeDelegate(); });
		cmd("addlinker", [this] { addLinker(); });
		cmd("removelinker", [this] { removeLinker(); });

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		FXMenuBar* bar = new FXMenuBar(main, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
		FXMenuPane* file = new FXMenuPane(this);
		new FXMenuTitle(bar, "&Datei", NULL, file);
		new FXMenuCommand(file, "&Beenden", NULL, getApp(), FXApp::ID_QUIT);
		console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
		console->treeMenu = [this](FXMenuPane* m) { menu(m, treeNode(), true); };
		console->listMenu = [this](FXMenuPane* m) {
			if (pages->getCurrent() == 0) { const int r = plain->currentRow(); if (r >= 0 && r < (int)rowNodes.size() && (rowNodes[r].kind == GPO || rowNodes[r].kind == WMI)) menu(m, rowNodes[r], false); }
			else if (pages->getCurrent() == 1 && linkList->currentRow() >= 0) menu(m, subject(), false);
		};
		console->activeList = [this]() -> mmc::List* {
			if (pages->getCurrent() == 0) return plain;
			if (pages->getCurrent() == 1) return containerTabs->getCurrent() == 0 ? linkList : containerTabs->getCurrent() == 1 ? inherit : linkDelegates;
			return gpoTabs->getCurrent() == 2 ? settings : gpoTabs->getCurrent() == 0 ? places : gpoTabs->getCurrent() == 3 ? delegates : NULL;
		};
		new FXMenuTitle(bar, "&Aktion", NULL, console->actionMenu());
		new FXMenuTitle(bar, "A&nsicht", NULL, console->viewPane());
		FXMenuPane* help = new FXMenuPane(this);
		new FXMenuTitle(bar, "&?", NULL, help);
		new FXMenuCommand(help, "&Info...", NULL, this, ID_ABOUT);
		FXToolBar* tb = new FXToolBar(main, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
		console->toolbar(tb);
		new FXToolTip(getApp());
		FXSplitter* sp = new FXSplitter(main, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
		FXPacker* tf = new FXPacker(sp, LAYOUT_FILL_Y, 0,0,330,0, 0,0,0,0);
		tree = new FXTreeList(tf, this, ID_TREE, SCROLLERS_DONT_TRACK | LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
		pages = new FXSwitcher(sp, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		FXPacker* p0 = new FXPacker(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		plain = new mmc::List(p0, this, ID_PLAIN, LAYOUT_FILL_X | LAYOUT_FILL_Y);

		auto page = [&](FXTabBook* t, const char* title) { new FXTabItem(t, title, NULL); return new FXVerticalFrame(t, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6); };
		auto button = [&](FXComposite* p, const char* text, const char* key) { return new FXButton(p, text, NULL, acts[key].get(), 0, ice2kui::BUTTON, 0,0,0,0, 10,10,3,3); };
		auto listIn = [&](FXComposite* p, std::vector<std::pair<const char*, int> > cols, FXint height, FXSelector sel) {
			FXPacker* f = new FXPacker(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | (height ? LAYOUT_FIX_HEIGHT : LAYOUT_FILL_Y), 0,0,0,height, 0,0,0,0);
			mmc::List* l = new mmc::List(f, this, sel, LAYOUT_FILL_X | LAYOUT_FILL_Y);
			for (auto& c : cols) l->appendHeader(c.first, NULL, c.second);
			return l;
		};
		auto head = [&](FXComposite* p) { FXLabel* l = new FXLabel(p, " ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X); FXFontDesc fd; getApp()->getNormalFont()->getFontDesc(fd); fd.weight = FXFont::Bold; fd.size = fd.size * 5 / 4; FXFont* f = new FXFont(getApp(), fd); f->create(); l->setFont(f); return l; };

		FXVerticalFrame* p1 = new FXVerticalFrame(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 6,6,6,6, 0,6);
		containerTitle = head(p1);
		containerTabs = new FXTabBook(p1, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		FXVerticalFrame* t = page(containerTabs, "Verknüpfte Gruppenrichtlinienobjekte");
		FXHorizontalFrame* row = new FXHorizontalFrame(t, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 6,0);
		FXVerticalFrame* bt = new FXVerticalFrame(row, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,6);
		button(bt, "Nach &oben", "up"); button(bt, "Nach &unten", "down");
		linkList = listIn(row, { { "Reihenfolge", 75 }, { "Gruppenrichtlinienobjekt", 190 }, { "Erzwungen", 75 }, { "Verknüpfung aktiviert", 125 }, { "Objektstatus", 220 } }, 0, ID_LINKS);
		t = page(containerTabs, "Gruppenrichtlinienvererbung");
		inheritNote = new FXLabel(t, " ", NULL, JUSTIFY_LEFT);
		inherit = listIn(t, { { "Rang", 100 }, { "Gruppenrichtlinienobjekt", 190 }, { "Speicherort", 200 }, { "Objektstatus", 220 } }, 0, ID_OTHERLIST);
		t = page(containerTabs, "Delegierung");
		new FXLabel(t, "Diese Gruppen und Benutzer dürfen hier Gruppenrichtlinienobjekte verknüpfen:", NULL, JUSTIFY_LEFT);
		linkDelegates = listIn(t, { { "Name", 300 }, { "Herkunft", 260 } }, 0, ID_OTHERLIST);
		row = ice2kui::row(t);
		button(row, "&Hinzufügen...", "addlinker"); button(row, "&Entfernen", "removelinker");

		FXVerticalFrame* p2 = new FXVerticalFrame(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 6,6,6,6, 0,4);
		gpoTitle = head(p2);
		linkNote = new FXLabel(p2, " ", NULL, JUSTIFY_LEFT);
		gpoTabs = new FXTabBook(p2, this, ID_GPOTABS, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		t = page(gpoTabs, "Bereich");
		new FXLabel(t, "Verknüpfungen: Dieses Gruppenrichtlinienobjekt ist verknüpft mit", NULL, JUSTIFY_LEFT);
		places = listIn(t, { { "Speicherort", 150 }, { "Erzwungen", 80 }, { "Verknüpfung aktiviert", 130 }, { "Pfad", 230 } }, 150, ID_OTHERLIST);
		new FXLabel(t, "Sicherheitsfilterung: Die Einstellungen gelten nur für diese Gruppen, Benutzer und Computer", NULL, JUSTIFY_LEFT);
		filterList = listIn(t, { { "Name", 400 } }, 0, ID_OTHERLIST);
		row = ice2kui::row(t);
		button(row, "&Hinzufügen...", "addfilter"); button(row, "&Entfernen", "removefilter");
		new FXLabel(t, "WMI-Filterung: Dieses Objekt gilt nur, wo der Filter zutrifft", NULL, JUSTIFY_LEFT);
		wmiBox = new FXListBox(t, acts["wmibox"].get(), 0, ice2kui::FIELD | LISTBOX_NORMAL | LAYOUT_FIX_WIDTH, 0,0,320,0);
		t = page(gpoTabs, "Details");
		FXMatrix* m = new FXMatrix(t, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 16,8);
		static const char* const names[] = { "Domäne:", "Besitzer:", "Erstellt:", "Geändert:", "Benutzerversion:", "Computerversion:", "Eindeutige ID:" };
		for (int i = 0; i < 7; i++) { ice2kui::label(m, names[i]); detail[i] = ice2kui::label(m, " "); }
		ice2kui::label(m, "Objekt&status:");
		gpoStatus = new FXListBox(m, acts["statusbox"].get(), 0, ice2kui::FIELD | LISTBOX_NORMAL);
		for (int i = 0; i < 4; i++) gpoStatus->appendItem(statusText(i));
		gpoStatus->setNumVisible(4);
		t = page(gpoTabs, "Einstellungen");
		row = ice2kui::row(t);
		button(row, "&Bearbeiten...", "edit"); button(row, "Be&richt speichern...", "report");
		settings = listIn(t, { { "Teil", 65 }, { "Richtlinie", 250 }, { "Einstellung", 200 }, { "Zweig", 260 } }, 0, ID_OTHERLIST);
		t = page(gpoTabs, "Delegierung");
		new FXLabel(t, "Diese Gruppen und Benutzer haben Berechtigungen an diesem Gruppenrichtlinienobjekt:", NULL, JUSTIFY_LEFT);
		delegates = listIn(t, { { "Name", 260 }, { "Zugelassene Berechtigungen", 330 }, { "Geerbt", 60 } }, 0, ID_OTHERLIST);
		row = ice2kui::row(t);
		button(row, "&Hinzufügen...", "adddelegate"); button(row, "Ä&ndern...", "changedelegate"); button(row, "&Entfernen", "removedelegate");

		status = new FXLabel(main, " ", NULL, LABEL_NORMAL | FRAME_SUNKEN | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);
		console->attach(tree, tf, plain);
		console->part("Standardsym&bolleiste", tb);
		console->part("&Statusleiste", status);
		if (domain.isDC) build(); else add(0, "Kein Domänencontroller -- dieser Server hat keine Active Directory-Domäne.", icoRoot, ROOT);
	}
	long onTree(FXObject*, FXSelector, void*) { if (domain.isDC) showNode(); return 1; }
	long onTreeRight(FXObject*, FXSelector, void* p) { return console->treeRightClick(p); }
	long onListRight(FXObject*, FXSelector, void* p) { return console->listRightClick(p); }
	long onListDouble(FXObject*, FXSelector sel, void*) {
		if (FXSELID(sel) == ID_LINKS) { if (linkList->currentRow() >= 0) edit(); return 1; }
		const int r = plain->currentRow();
		if (r < 0 || r >= (int)rowNodes.size()) return 1;
		console->openChild(plain->rowText(r).section('\t', 0));
		return 1;
	}
	long onGpoTab(FXObject*, FXSelector, void*) { if (gpoTabs->getCurrent() == 2) showSettings(); return 1; }
	long onRefresh(FXObject*, FXSelector, void*) { principals.clear(); reload(); return 1; }
	long onAbout(FXObject*, FXSelector, void*) {
		ice2kui::information(this, MBOX_OK, "Über Gruppenrichtlinienverwaltung", "Gruppenrichtlinienverwaltung für ice2k\n\nVerknüpfungen, Vererbung, Sicherheitsfilterung, Berichte und\nSicherungen der Gruppenrichtlinienobjekte einer Samba-AD-Domäne.");
		return 1;
	}
	virtual ~Window() {}
};
FXDEFMAP(Window) WindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, Window::ID_TREE, Window::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, Window::ID_TREE, Window::onTreeRight),
	FXMAPFUNCS(SEL_RIGHTBUTTONPRESS, Window::ID_PLAIN, Window::ID_OTHERLIST, Window::onListRight),
	FXMAPFUNCS(SEL_DOUBLECLICKED, Window::ID_PLAIN, Window::ID_LINKS, Window::onListDouble),
	FXMAPFUNC(SEL_COMMAND, Window::ID_GPOTABS, Window::onGpoTab),
	FXMAPFUNC(SEL_COMMAND, Window::ID_REFRESH, Window::onRefresh),
	FXMAPFUNC(SEL_COMMAND, Window::ID_ABOUT, Window::onAbout),
};
FXIMPLEMENT(Window, FXMainWindow, WindowMap, ARRAYNUMBER(WindowMap))

} // namespace gpmc
