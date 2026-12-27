// adops.h -- Kontofunktionen des Snap-Ins, die im Kontextmenü stehen:
// aktivieren/deaktivieren, kopieren, Computerkonto zurücksetzen, Objekte
// beliebiger Art löschen/umbenennen/verschieben, Betriebsmaster und
// Filteroptionen. Texte aus dsadmin.dll (deutsches Windows 2000 SP4).
//
// Gehört zu dsadmin.cpp (nutzt dessen Helfer) und wird nur dort eingebunden.
#pragma once

#include "../common/mmc/overlay.h"

// ---------------------------------------------------------------------
// Verzeichniszugriffe. Als root direkt auf die sam.ldb des laufenden
// Domänencontrollers -- so ist kein Administratorkennwort nötig.
// ---------------------------------------------------------------------
namespace adops {

static const char* SAM = "/var/lib/samba/private/sam.ldb";

static bool ensureLdbTools(FXWindow* owner) {
	if (access("/usr/bin/ldbmodify", X_OK) == 0) return true;
	return svcprompt::ensurePackages(owner, "Active Directory", "die Änderung im Verzeichnis", { "ldb-tools" }, exchRun, g_haveRoot);
}

// LDIF ausführen (ldbmodify versteht auch changetype add/modrdn/delete).
static bool ldbChange(FXWindow* owner, const std::string& ldif, FXString& errorMsg) {
	if (!ensureLdbTools(owner)) { errorMsg = "Ohne das Paket \"ldb-tools\" ist diese Änderung nicht möglich."; return false; }
	std::string out;
	if (runAsRootCapturedWithStdin({ "ldbmodify", "-H", SAM }, ldif, out) != 0) { errorMsg = trimStr(out).c_str(); return false; }
	return true;
}

static std::string dnLine(const std::string& dn) { return ldifAttrLine("dn", dn); }

static std::string dnRest(const std::string& dn) {
	std::vector<std::string> p = splitDnEscaped(dn);
	std::string r;
	for (size_t i = 1; i < p.size(); i++) r += (i > 1 ? "," : "") + p[i];
	return r;
}

// Wert für einen LDAP-Filter maskieren (RFC 4515), auch binäre.
static std::string filterEscape(const std::string& v, bool binary = false) {
	std::string r;
	char b[8];
	for (unsigned char c : v) {
		if (!binary && c != '*' && c != '(' && c != ')' && c != '\\' && c) { r += (char)c; continue; }
		snprintf(b, sizeof(b), "\\%02x", c);
		r += b;
	}
	return r;
}

// Gruppe zu einer primaryGroupID: Domänenteil der Benutzer-SID plus RID.
static std::string groupDnForRid(const DomainInfo& domain, std::string userSid, unsigned long rid) {
	if (userSid.size() < 12) return "";
	for (int i = 0; i < 4; i++) userSid[userSid.size() - 4 + i] = (char)((rid >> (8 * i)) & 0xFF);
	auto r = ldapiSearch(domain.baseDN.text(), "sub", "(objectSid=" + filterEscape(userSid, true) + ")", { "cn" });
	return r.empty() ? "" : ldifFirst(r[0], "dn");
}

static std::string modify(const std::string& dn, const std::string& attr, const std::string& value) {
	return dnLine(dn) + "changetype: modify\nreplace: " + attr + "\n" + (value.empty() ? "" : ldifAttrLine(attr, value)) + "-\n\n";
}

// Computerkonten heißen im Verzeichnis "NAME$".
static FXString samName(const DirObject& obj) {
	FXString n = obj.accountName;
	if (obj.type == OBJ_COMPUTER && n.right(1) != "$") n += "$";
	return n;
}

static bool setEnabled(const DirObject& obj, bool on, FXString& errorMsg) {
	std::string out;
	if (runAsRootCaptured({ "samba-tool", "user", on ? "enable" : "disable", samName(obj) }, out) != 0) {
		errorMsg = condenseSambaToolError(out).c_str();
		return false;
	}
	return true;
}

// Setzt das Computerkennwort auf den Anfangswert (Name in Kleinbuchstaben,
// höchstens 14 Zeichen) -- danach kann der Computer der Domäne neu beitreten.
static bool resetComputer(const DirObject& obj, FXString& errorMsg) {
	FXString sam = samName(obj), pw = sam.left(sam.length() - 1).lower();
	if (pw.length() > 14) pw = pw.left(14);
	return setUserPassword(sam, pw, errorMsg);
}

static bool setPassword(const FXString& user, const FXString& pw, bool mustChange, FXString& errorMsg) {
	std::vector<FXString> args = { "samba-tool", "user", "setpassword", user };
	if (mustChange) args.push_back("--must-change-at-next-login");
	std::string out;
	if (runAsRootCapturedWithStdin(args, std::string(pw.text()) + "\n" + pw.text() + "\n", out) != 0) {
		errorMsg = condenseSambaToolError(out).c_str();
		return false;
	}
	return true;
}

static bool cannotChangePassword(const std::string& dn) {
	std::string sddl;
	runAsRootCaptured({ "samba-tool", "dsacl", "get", FXString("--objectdn=") + dn.c_str() }, sddl);
	return sddl.find(CANNOT_CHANGE_ACE_SELF) != std::string::npos;
}

struct NewAccount {
	std::string given, initials, surname, fullName, sam, password;
	bool mustChange = true, cannotChange = false, neverExpires = false, disabled = false;
};

// Was "Kopieren..." übernimmt (die im Schema zum Kopieren vorgemerkten
// Attribute), dazu Gruppen und primäre Gruppe.
static const std::vector<std::string>& copiedAttributes() {
	static const std::vector<std::string> a = {
		"c", "co", "countryCode", "l", "st", "postalCode", "postOfficeBox", "company", "department", "division", "manager",
		"employeeType", "logonHours", "userWorkstations", "accountExpires", "profilePath", "scriptPath", "homeDirectory", "homeDrive"
	};
	return a;
}

// Legt ein Benutzerkonto an; mit sourceDn als Kopie. Scheitert ein Schritt vor
// dem Kennwort, wird das halbfertige Konto wieder entfernt.
static bool createAccount(FXWindow* owner, const DomainInfo& domain, const NewAccount& a, const FXString& containerRelDN,
                          const std::string& sourceDn, FXString& errorMsg) {
	std::vector<FXString> args = { "samba-tool", "user", "create", a.sam.c_str(), "--random-password" };
	auto opt = [&](const char* name, const std::string& v) { if (!v.empty()) args.push_back(FXString(name) + "=" + v.c_str()); };
	opt("--given-name", a.given);
	opt("--initials", a.initials);
	opt("--surname", a.surname);
	if (!containerRelDN.empty() && containerRelDN != "CN=Users") args.push_back("--userou=" + containerRelDN);
	std::string out;
	if (runAsRootCaptured(args, out) != 0) { errorMsg = condenseSambaToolError(out).c_str(); return false; }
	auto undo = [&]() { FXString ignored; deleteUser(a.sam.c_str(), ignored); return false; };
	if (!setPassword(a.sam.c_str(), a.password.c_str(), a.mustChange, errorMsg)) return undo();

	const std::string filter = "(&(objectCategory=person)(sAMAccountName=" + filterEscape(a.sam) + "))";
	auto recs = ldapiSearch(domain.baseDN.text(), "sub", filter, { "cn" });
	if (recs.empty()) { errorMsg = "Das neue Konto wurde nicht gefunden."; return undo(); }
	std::string dn = ldifFirst(recs[0], "dn");
	if (ldifFirst(recs[0], "cn") != a.fullName) {
		out.clear();
		if (runAsRootCaptured({ "samba-tool", "user", "rename", a.sam.c_str(), FXString("--force-new-cn=") + a.fullName.c_str() }, out) != 0) {
			errorMsg = condenseSambaToolError(out).c_str();
			return undo();
		}
		dn = "CN=" + rdnEscape(a.fullName) + "," + dnRest(dn);
	}

	std::string ldif = modify(dn, "displayName", a.fullName);
	ldif += modify(dn, "userAccountControl", std::to_string(0x200 | (a.neverExpires ? 0x10000 : 0) | (a.disabled ? 0x2 : 0)));
	std::string primary, groups;
	if (!sourceDn.empty()) {
		std::vector<std::string> attrs = copiedAttributes();
		for (const char* x : { "memberOf", "primaryGroupID", "objectSid", "sAMAccountName" }) attrs.push_back(x);
		auto src = ldapiSearch(sourceDn, "base", "(objectClass=*)", attrs);
		if (src.empty()) { errorMsg = "Die Vorlage konnte nicht gelesen werden."; return undo(); }
		const std::string oldSam = ldifFirst(src[0], "sAMAccountName");
		for (auto& attr : copiedAttributes()) {
			std::string v = ldifFirst(src[0], attr.c_str());
			if (v.empty()) continue;
			// Persönliche Ordner enden üblicherweise auf den Anmeldenamen.
			if (attr == "profilePath" || attr == "homeDirectory") {
				size_t p = v.find_last_of("\\/");
				if (p != std::string::npos && comparecase(FXString(v.substr(p + 1).c_str()), FXString(oldSam.c_str())) == 0)
					v = v.substr(0, p + 1) + a.sam;
			}
			ldif += modify(dn, attr, v);
		}
		auto range = src[0].equal_range("memberof");
		for (auto it = range.first; it != range.second; ++it)
			groups += dnLine(it->second) + "changetype: modify\nadd: member\n" + ldifAttrLine("member", dn) + "-\n\n";
		const std::string rid = ldifFirst(src[0], "primaryGroupID");
		if (!rid.empty() && rid != "513") {
			const std::string g = groupDnForRid(domain, ldifFirst(src[0], "objectSid"), strtoul(rid.c_str(), NULL, 10));
			if (!g.empty()) {
				groups += dnLine(g) + "changetype: modify\nadd: member\n" + ldifAttrLine("member", dn) + "-\n\n";
				primary = modify(dn, "primaryGroupID", rid);
			}
		}
	}
	// Ab hier besteht das Konto; ein Fehler ist nur noch eine Warnung wert.
	std::string warnings;
	FXString e;
	if (!ldbChange(owner, ldif, e)) warnings += std::string(e.text()) + "\n";
	if (!groups.empty() && !ldbChange(owner, groups + primary, e)) warnings += std::string(e.text()) + "\n";
	if (a.cannotChange) {
		out.clear();
		if (runAsRootCaptured({ "samba-tool", "dsacl", "set", FXString("--objectdn=") + dn.c_str(),
		        FXString("--sddl=") + CANNOT_CHANGE_ACE_SELF + CANNOT_CHANGE_ACE_WORLD }, out) != 0) warnings += condenseSambaToolError(out);
	}
	if (!warnings.empty())
		ice2kui::warning(owner, MBOX_OK, "Active Directory", "Das Konto wurde angelegt, aber nicht alle Angaben konnten übernommen werden:\n\n%s", warnings.c_str());
	return true;
}

// Löschen, Umbenennen, Verschieben für Objekte, die samba-tool nicht kennt
// (Kontakte, freigegebene Ordner, Drucker).
static bool deleteDn(FXWindow* owner, const std::string& dn, FXString& errorMsg) {
	return ldbChange(owner, dnLine(dn) + "changetype: delete\n", errorMsg);
}
static bool renameDn(FXWindow* owner, const std::string& from, const std::string& to, FXString& errorMsg) {
	if (!ensureLdbTools(owner)) { errorMsg = "Ohne das Paket \"ldb-tools\" ist diese Änderung nicht möglich."; return false; }
	std::string out;
	if (runAsRootCaptured({ "ldbrename", "-H", SAM, from.c_str(), to.c_str() }, out) != 0) { errorMsg = trimStr(out).c_str(); return false; }
	return true;
}

static bool hasChildren(const std::string& dn) { return !ldapiSearch(dn, "one", "(objectClass=*)", { "cn" }).empty(); }

static bool deleteOuTree(const std::string& dn, FXString& errorMsg) {
	std::string out;
	if (runAsRootCaptured({ "samba-tool", "ou", "delete", dn.c_str(), "--force-subtree-delete" }, out) != 0) {
		errorMsg = condenseSambaToolError(out).c_str();
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------
// Dialoge
// ---------------------------------------------------------------------
static const FXuint BTN = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH;

static void okCancel(FXComposite* p, FXDialogBox* dlg) {
	FXHorizontalFrame* f = new FXHorizontalFrame(p, LAYOUT_RIGHT, 0,0,0,0, 0,0,8,0, 6,0);
	new FXButton(f, "OK", NULL, dlg, FXDialogBox::ID_ACCEPT, BTN | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,88,0, 4,4,3,3);
	new FXButton(f, "Abbrechen", NULL, dlg, FXDialogBox::ID_CANCEL, BTN, 0,0,88,0, 4,4,3,3);
}

// "Neues Objekt - Benutzer" und "Objekt kopieren - Benutzer": die Seiten 1 und
// 2 des Assistenten (Dialog 402) auf einer Seite.
class AccountDialog : public FXDialogBox {
	FXTextField *given, *initials, *surname, *full, *sam, *pw, *confirm;
	FXCheckButton *must, *cannot, *never, *off;
	bool fullTouched = false;
	enum { ID_NAMEPART = FXDialogBox::ID_LAST, ID_FULL };
public:
	AccountDialog(FXWindow* owner, const FXString& folder, const FXString& copyFrom, const NewAccount& preset)
		: FXDialogBox(owner, copyFrom.empty() ? "Neues Objekt - Benutzer" : "Objekt kopieren - Benutzer", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,460,0) {
		FXVerticalFrame* m = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6);
		if (!copyFrom.empty()) new FXLabel(m, "Kopieren von:   " + copyFrom, NULL, JUSTIFY_LEFT);
		newObjectHeader(m, resico_user, folder);
		FXHorizontalFrame* row = new FXHorizontalFrame(m, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXLabel(row, "V&orname:", NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,150,0);
		given = new FXTextField(row, 14, this, ID_NAMEPART, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		new FXLabel(row, "&Initialen:", NULL, LAYOUT_CENTER_Y);
		initials = new FXTextField(row, 4, this, ID_NAMEPART, FRAME_SUNKEN | FRAME_THICK);
		surname = propLabeledField(m, "&Nachname:", 150);
		surname->setTarget(this); surname->setSelector(ID_NAMEPART);
		full = propLabeledField(m, "&Vollständiger Name:", 150);
		full->setTarget(this); full->setSelector(ID_FULL);
		sam = propLabeledField(m, "&Benutzeranmeldename:", 150);
		new FXHorizontalSeparator(m, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		auto secret = [&](const char* label) {
			FXTextField* t = propLabeledField(m, label, 150);
			t->setTextStyle(t->getTextStyle() | TEXTFIELD_PASSWD);
			return t;
		};
		pw = secret("&Kennwort:");
		confirm = secret("Kennwort&bestätigung:");
		must = new FXCheckButton(m, "Benutzer &muss Kennwort bei der nächsten Anmeldung ändern");
		cannot = new FXCheckButton(m, "B&enutzer kann Kennwort nicht ändern");
		never = new FXCheckButton(m, "Kennwort &läuft nie ab");
		off = new FXCheckButton(m, "Konto ist &deaktiviert");
		must->setCheck(preset.mustChange);
		cannot->setCheck(preset.cannotChange);
		never->setCheck(preset.neverExpires);
		off->setCheck(preset.disabled);
		okCancel(m, this);
	}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (FXSELTYPE(sel) == SEL_CHANGED && FXSELID(sel) == ID_FULL) { fullTouched = true; return 1; }
		if (FXSELTYPE(sel) == SEL_CHANGED && FXSELID(sel) == ID_NAMEPART) {
			if (fullTouched) return 1;
			// Text 86: "%<givenName> %<initials>. %<sn>"
			FXString v = given->getText();
			if (!initials->getText().empty()) v += " " + initials->getText() + ".";
			if (!surname->getText().empty()) v += (v.empty() ? "" : " ") + surname->getText();
			full->setText(v.trim());
			return 1;
		}
		if (sel == FXSEL(SEL_COMMAND, ID_ACCEPT) && !valid()) return 1;
		return FXDialogBox::handle(s, sel, p);
	}
	virtual void create() { FXDialogBox::create(); given->setFocus(); }
	bool valid() {
		const char* title = "Active Directory";
		if (get(full).empty() || get(sam).empty()) {
			ice2kui::error(this, MBOX_OK, title, "Geben Sie einen vollständigen Namen und einen Benutzeranmeldenamen an.");
			return false;
		}
		// Text 20
		if (pw->getText() != confirm->getText()) { ice2kui::error(this, MBOX_OK, title, "Die Kennwörter stimmen nicht überein."); return false; }
		if (pw->getText().empty()) { ice2kui::error(this, MBOX_OK, title, "Geben Sie ein Kennwort ein."); return false; }
		// Text 65
		if (must->getCheck() && cannot->getCheck()) {
			ice2kui::error(this, MBOX_OK, title, "Die zwei Optionen 'Benutzer muss Kennwort bei der nächsten Anmeldung ändern' und\n"
				"'Benutzer kann Kennwort nicht ändern' dürfen nicht zusammen für denselben Benutzer ausgewählt werden.");
			return false;
		}
		if (must->getCheck() && never->getCheck()) {   // Text 43
			ice2kui::information(this, MBOX_OK, title, "Sie haben festgelegt, dass das Kennwort nie ablaufen soll.\n"
				"Der Benutzer muss daher sein Kennwort bei der nächsten Anmeldung nicht ändern.");
			must->setCheck(FALSE);
		}
		return true;
	}
	static std::string get(FXTextField* t) { return trimStr(t->getText().text()); }
	NewAccount result() const {
		NewAccount a;
		a.given = get(given); a.initials = get(initials); a.surname = get(surname);
		a.fullName = get(full); a.sam = get(sam); a.password = pw->getText().text();
		a.mustChange = must->getCheck(); a.cannotChange = cannot->getCheck();
		a.neverExpires = never->getCheck(); a.disabled = off->getCheck();
		return a;
	}
};

// Betriebsmaster der Domäne: RID, PDC, Infrastruktur (Dialog 244, je Reiter).
class OperationsMasterDialog : public FXDialogBox {
	struct Role { const char *tab, *key, *arg, *text; std::string owner; FXTextField* field; };
	std::vector<Role> roles;
	std::string here;
	enum { ID_CHANGE = FXDialogBox::ID_LAST };
	void read() {
		std::string out;
		runAsRootCaptured({ "samba-tool", "fsmo", "show" }, out);
		for (auto& l : splitLines(out)) for (auto& r : roles) {
			if (l.compare(0, strlen(r.key), r.key) != 0) continue;
			size_t p = l.find("CN=NTDS Settings,CN=");
			r.owner = p == std::string::npos ? "FEHLER" : l.substr(p + 20, l.find(',', p + 20) - p - 20);
		}
		for (auto& r : roles) if (r.field) r.field->setText(r.owner.c_str());
	}
public:
	OperationsMasterDialog(FXWindow* owner) : FXDialogBox(owner, "Betriebsmaster", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,480,0) {
		// Texte 802, 804, 806
		roles = {
			{ "RID", "RidAllocationMasterRole", "rid", "Der Betriebsmaster verwaltet die Verteilung von RID-Pools an andere\nDomänencontroller. Nur ein Server in der Domäne übernimmt diese Funktion.", "", NULL },
			{ "PDC", "PdcEmulationMasterRole", "pdc", "Der Betriebsmaster imitiert die Funktionen eines primären Domänencontrollers\nfür Windows NT 3.5x/4.0-Clients. Nur ein Server in der Domäne übernimmt\ndiese Funktion.", "", NULL },
			{ "Infrastruktur", "InfrastructureMasterRole", "infrastructure", "Der Infrastrukturmaster gewährleistet die Konsistenz der Objekte für Vorgänge\nzwischen Domänen. Nur ein Server in der Domäne führt diese Funktion aus.", "", NULL },
		};
		char host[256] = { 0 };
		gethostname(host, sizeof(host) - 1);
		here = host;
		here = here.substr(0, here.find('.'));
		FXVerticalFrame* m = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8, 0,4);
		FXTabBook* tabs = new FXTabBook(m, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		for (size_t i = 0; i < roles.size(); i++) {
			new FXTabItem(tabs, roles[i].tab);
			FXVerticalFrame* f = new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,8);
			new FXLabel(f, roles[i].text, NULL, JUSTIFY_LEFT);
			new FXLabel(f, "Betriebsmaster:", NULL, JUSTIFY_LEFT);
			roles[i].field = new FXTextField(f, 40, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | TEXTFIELD_READONLY);
			FXHorizontalFrame* row = new FXHorizontalFrame(f, LAYOUT_FILL_X, 0,0,0,0, 0,0,6,0, 8,0);
			new FXLabel(row, "Klicken Sie auf \"Ändern\", um die Funktion des Betriebsmasters\nauf den folgenden Computer zu übertragen.", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
			new FXButton(row, "Ä&ndern...", NULL, this, ID_CHANGE + i, BTN | LAYOUT_BOTTOM, 0,0,88,0, 4,4,3,3);
			FXTextField* t = new FXTextField(f, 40, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | TEXTFIELD_READONLY);
			t->setText(FXString(here.c_str()).upper());
		}
		new FXButton(m, "Schließen", NULL, this, ID_ACCEPT, BTN | BUTTON_DEFAULT | BUTTON_INITIAL | LAYOUT_RIGHT, 0,0,88,0, 4,4,3,3);
		read();
	}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		const FXuint id = FXSELID(sel);
		if (FXSELTYPE(sel) != SEL_COMMAND || id < ID_CHANGE || id >= ID_CHANGE + roles.size()) return FXDialogBox::handle(s, sel, p);
		Role& r = roles[id - ID_CHANGE];
		if (comparecase(FXString(r.owner.c_str()), FXString(here.c_str())) == 0) {   // Text 807
			ice2kui::information(this, MBOX_OK, "Active Directory", "Der aktuelle Domänencontroller ist der Betriebsmaster. Um die Funktion des\n"
				"Betriebsmasters zu übertragen, starten Sie dieses Programm auf dem Domänencontroller,\nder sie übernehmen soll.");
			return 1;
		}
		if (ice2kui::question(this, MBOX_YES_NO, "Active Directory", "Sind Sie sicher, dass Sie die Funktion des Betriebsmasters ändern möchten?") != MBOX_CLICKED_YES) return 1;
		std::string out;
		getApp()->beginWaitCursor();
		int rc = runAsRootCaptured({ "timeout", "60", "samba-tool", "fsmo", "transfer", FXString("--role=") + r.arg }, out);
		getApp()->endWaitCursor();
		if (rc != 0) ice2kui::error(this, MBOX_OK, "Active Directory", "Die Übertragung der Funktion des aktuellen Betriebsmasters konnte nicht durchgeführt werden. Grund:\n%s", condenseSambaToolError(out).c_str());
		else ice2kui::information(this, MBOX_OK, "Active Directory", "Die Funktion des Betriebsmasters wurde einwandfrei übertragen.");
		read();
		return 1;
	}
};

// ---------------------------------------------------------------------
// Filteroptionen (Dialog 220). Container und OUs bleiben immer sichtbar.
// ---------------------------------------------------------------------
struct Filter {
	bool all = true;
	std::set<std::string> kinds;   // Schlüssel aus kindOf()
	int max = 2000;                // je Ordner
	bool active() const { return !all; }
};

// Bezeichnungen aus den Texten 100-105.
static const std::vector<std::pair<std::string, FXString> >& filterKinds() {
	static const std::vector<std::pair<std::string, FXString> > k = {
		{ "user", "Benutzer" }, { "group", "Gruppen" }, { "contact", "Kontakte" }, { "computer", "Computer" },
		{ "printqueue", "Drucker" }, { "volume", "Freigegebene Ordner" }
	};
	return k;
}

static std::string kindOf(const DirObject& o) {
	switch (o.type) {
	case OBJ_USER: return "user";
	case OBJ_GROUP: return "group";
	case OBJ_COMPUTER: return "computer";
	case OBJ_OU: case OBJ_CONTAINER: return "container";
	default: return lowerCopy(o.objectClass.text());
	}
}

class FilterDialog : public FXDialogBox {
	FXint mode;
	FXDataTarget target;
	std::vector<FXCheckButton*> boxes;
	FXTextField* maxField;
public:
	FilterDialog(FXWindow* owner, const Filter& f)
		: FXDialogBox(owner, "Filteroptionen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE), mode(f.all ? 0 : 1), target(mode) {
		FXVerticalFrame* m = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6);
		FXGroupBox* g = new FXGroupBox(m, "Filter", GROUPBOX_NORMAL | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8, 0,4);
		new FXRadioButton(g, "&Alle Objekttypen anzeigen", &target, FXDataTarget::ID_OPTION + 0);
		new FXRadioButton(g, "N&ur folgende Objekttypen anzeigen:", &target, FXDataTarget::ID_OPTION + 1);
		FXVerticalFrame* l = new FXVerticalFrame(g, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X, 0,0,0,0, 4,4,2,2, 0,0);
		l->setBackColor(getApp()->getBackColor());
		for (auto& k : filterKinds()) {
			FXCheckButton* b = new FXCheckButton(l, k.second);
			b->setBackColor(getApp()->getBackColor());
			b->setCheck(f.kinds.count(k.first) != 0);
			boxes.push_back(b);
		}
		FXHorizontalFrame* row = new FXHorizontalFrame(m, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXLabel(row, "&Maximale Anzahl der Objekte pro Ordner:", NULL, LAYOUT_CENTER_Y);
		maxField = new FXTextField(row, 7, NULL, 0, TEXTFIELD_INTEGER | FRAME_SUNKEN | FRAME_THICK);
		maxField->setText(FXStringVal(f.max));
		okCancel(m, this);
	}
	Filter result() const {
		Filter f;
		for (size_t i = 0; i < boxes.size(); i++) if (boxes[i]->getCheck()) f.kinds.insert(filterKinds()[i].first);
		f.all = mode == 0 || f.kinds.empty();
		f.max = std::max(1, FXIntVal(maxField->getText()));
		return f;
	}
};

static FXIcon* disabledIcon(const unsigned char* data) { return mmc::disabledIcon(app, data); }

} // namespace adops
