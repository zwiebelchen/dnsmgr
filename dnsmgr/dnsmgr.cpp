// dnsmgr.cpp
//
// DNS-Manager fuer ice2k -- Nachbau des Windows 2000 "DNS"-MMC-Snapins.
// Diese Datei ist nur die Oberfläche; alles, was BIND und Samba betrifft,
// steht ohne FOX in dnscore.cpp.
//
// Baut auf demselben Muster wie mmc/devmgmt aus dem ice2k-Repo auf:
// FXTreeList links, Detailansicht rechts, MMC-Toolbar-Icons.

#include <fx.h>
#include "../common/ui/german.h"
#include "../common/ad/dcrole.h"
#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include "res/foxres.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <unistd.h>
#include <sys/wait.h>
#include <ctype.h>
#include "../common/svcprobe/svcprobe.h"
#include "../common/svcprobe/svcprompt.h"
#include "../common/ui/msgbox.h"
#include "../common/mmc/mmc.h"
#include "../common/edition/edition.h"
#include "dnscore.h"
#include "../common/remote/connect.h"

FXApp* app;

// Ob wir beim Start erfolgreich Root-Rechte erlangt haben (siehe main()).
static bool g_haveRoot = false;

// Funktionsumfang nach Windows-Version (common/edition/edition.h)
static const ice2kedition::Version TOOLS = ice2kedition::tools();

static FXString F(const std::string& s) { return FXString(s.c_str()); }
static std::string S(const FXString& s) { return s.text(); }

// ---------------------------------------------------------------------
// Root-Rechte ueber i2ksudo -- exakt dasselbe Muster wie in
// control/sysdm/sysdm.cpp und control/timedate/timedate.cpp im ice2k-Repo:
// i2ksudo ruft "sudo -A" mit einer GUI-Passwortabfrage (i2ksudo-askpass)
// im Win2k-Stil auf. Der erste Aufruf fragt nach dem Passwort, dank
// sudo-Timestamp-Caching fragen nachfolgende Aufrufe i.d.R. nicht erneut.
// ---------------------------------------------------------------------
static int runAsRoot(const std::vector<FXString>& args) {
	std::vector<char*> argv;
	argv.push_back((char*)"i2ksudo");
	for (auto& a : args) argv.push_back((char*)a.text());
	argv.push_back(NULL);

	pid_t pid = fork();
	if (pid == 0) {
		remote::execvp("i2ksudo", argv.data());
		_exit(127); // i2ksudo nicht gefunden/ausfuehrbar
	} else if (pid > 0) {
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status)) return WEXITSTATUS(status);
		return -1;
	}
	return -1;
}

// Wie runAsRoot, liefert aber zusaetzlich die Ausgabe zurueck -- fuer
// Pruefungen, bei denen die Fehlermeldung des Befehls zaehlt.
static int runAsRootCaptured(const std::vector<FXString>& args, std::string& output) {
	std::vector<char*> argv;
	argv.push_back((char*)"i2ksudo");
	for (auto& a : args) argv.push_back((char*)a.text());
	argv.push_back(NULL);

	int pipefd[2];
	if (pipe(pipefd) != 0) return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(pipefd[1], STDOUT_FILENO);
		dup2(pipefd[1], STDERR_FILENO);
		close(pipefd[0]);
		close(pipefd[1]);
		remote::execvp("i2ksudo", argv.data());
		_exit(127);
	} else if (pid > 0) {
		close(pipefd[1]);
		char buf[4096];
		ssize_t n;
		while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) output.append(buf, n);
		close(pipefd[0]);
		int status = 0;
		waitpid(pid, &status, 0);
		if (WIFEXITED(status)) return WEXITSTATUS(status);
		return -1;
	}
	close(pipefd[0]);
	close(pipefd[1]);
	return -1;
}

// Root-Aufruf im Format, das svcprobe erwartet.
static svcprobe::Runner rootRunner() {
	return [](const std::vector<std::string>& args, std::string& out) {
		std::vector<FXString> a;
		for (auto& s : args) a.push_back(FXString(s.c_str()));
		return runAsRootCaptured(a, out);
	};
}

// Der DNS-Kern: ohne Root-Rechte wird gar nicht erst gefragt.
static dns::Server& server() {
	static dns::Server s([](const std::vector<std::string>& args, std::string& out) {
		return g_haveRoot ? rootRunner()(args, out) : -1;
	});
	return s;
}

static const char* NAMED_CONF_LOCAL = "/etc/bind/named.conf.local";

static std::string hostName() {
	char hn[256] = {0};
	snprintf(hn, sizeof(hn), "%s", remote::hostname().c_str());
	return hn[0] ? hn : "win2k-server";
}

// Als Namenserver einer Zone zählt nur der volle Name; "srv1." allein findet
// kein anderer Server.
static std::string fullHostName() {
	std::string out;
	if (remote::run({ "hostname", "-f" }, out) != 0) return hostName();
	while (!out.empty() && isspace((unsigned char)out.back())) out.pop_back();
	return out.find('.') == std::string::npos ? hostName() : out;
}

static FXString zoneTypeText(const dns::Zone& z) {
	if (z.adIntegrated) return "Active Directory-integriert";
	switch (z.type) {
	case dns::ZoneType::Primary:   return "Primär (Standard)";
	case dns::ZoneType::Secondary: return "Sekundär (Standard)";
	case dns::ZoneType::Stub:      return "Stub";
	default:                       return "Andere";
	}
}

// Nur wenn die Datei gar nicht existiert. Früher galt eine Datei ohne das
// Wort "zone" als Platzhalter und wurde durch eine Beispielzone ersetzt --
// damit hätte dnsmgr auf einem Domänencontroller die DLZ-Einbindung von
// Samba überschreiben und die AD-Zone aus dem DNS nehmen können.
static bool namedConfLocalIsMissing() {
	return !server().isDc() && remote::access(NAMED_CONF_LOCAL, F_OK) != 0;
}

// Legt eine Demo-Zone (analog zum Original-Screenshot) an, wenn
// named.conf.local fehlt.
static bool seedDemoZoneOnDisk() {
	std::string err;
	runAsRoot({ FXString("mkdir"), FXString("-p"), FXString("/etc/bind") });
	if (!server().writeFile(NAMED_CONF_LOCAL,
		"// Von DNS-Manager (ice2k) automatisch angelegt, da unter\n"
		"// /etc/bind/named.conf.local keine Zonenkonfiguration gefunden wurde.\n")) return false;
	if (!server().createPrimary("zwiebelchen.org", hostName(), err)) return false;
	for (auto& z : server().fileZones())
		if (z.name == "zwiebelchen.org") return server().addRecord(z, "", hostName() + "\tIN\tA\t10.10.10.91", err);
	return false;
}

// ---------------------------------------------------------------------
// Eigenschaften-Dialog fuer einen Host (A)-Eintrag, wie im Original-Screenshot
// ---------------------------------------------------------------------

// Dialogfenster mit dem gewohnten Verhalten: Beim Öffnen steht die
// Einfügemarke im ersten Feld, die Eingabetaste drückt die
// Standardschaltfläche, und in IP-Adressen geht es nach drei Ziffern oder
// einem Punkt im nächsten Feld weiter.
class Box : public FXDialogBox {
	template <class T, class F> static T* find(FXWindow* w, F ok) {
		for (FXWindow* c = w->getFirst(); c; c = c->getNext()) {
			if (!c->shown()) continue;
			T* t = dynamic_cast<T*>(c);
			if (t && ok(t)) return t;
			if ((t = find<T>(c, ok))) return t;
		}
		return NULL;
	}
	static void enter(FXTextField* t) { t->setFocus(); t->selectAll(); }
protected:
	Box() {}
public:
	Box(FXWindow* owner, const FXString& title, FXuint opts, FXint x = 0, FXint y = 0, FXint w = 0, FXint h = 0, FXint pl = 10, FXint pr = 10, FXint pt = 10, FXint pb = 10, FXint hs = 4, FXint vs = 4) : FXDialogBox(owner, title, opts, x, y, w, h, pl, pr, pt, pb, hs, vs) {}
	virtual void create() {
		FXDialogBox::create();
		if (FXTextField* t = find<FXTextField>(this, [](FXTextField* f) { return f->isEditable() && f->isEnabled(); })) enter(t);
	}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (sel != FXSEL(SEL_KEYPRESS, 0)) return FXDialogBox::handle(s, sel, p);
		const FXint key = ((const FXEvent*)p)->code;
		FXTextField* now = dynamic_cast<FXTextField*>(getApp()->getFocusWindow());
		FXWindow* w = getApp()->getFocusWindow();
		if ((now ? !now->getTarget() : dynamic_cast<FXCheckButton*>(w) || dynamic_cast<FXRadioButton*>(w)) && (key == KEY_Return || key == KEY_KP_Enter))
			if (FXButton* b = find<FXButton>(this, [](FXButton* x) { return (x->getButtonStyle() & BUTTON_DEFAULT) && x->isEnabled() && x->getTarget(); }))
				return b->getTarget()->handle(b, FXSEL(SEL_COMMAND, b->getSelector()), NULL);
		// Feld einer IP-Adresse: drei Zeichen breit, dahinter ein Punkt und das nächste
		FXTextField* next = now && now->getNumColumns() == 3 && now->getNext() ? dynamic_cast<FXTextField*>(now->getNext()->getNext()) : NULL;
		if (next && (key == KEY_period || key == KEY_KP_Decimal || key == KEY_KP_Separator)) {
			if (!now->isPosSelected(0)) enter(next);   // sonst eben erst hier angekommen
			return 1;
		}
		const long r = FXDialogBox::handle(s, sel, p);
		if (next && ((key >= KEY_0 && key <= KEY_9) || (key >= KEY_KP_0 && key <= KEY_KP_9)) && now->getText().length() == 3) enter(next);
		return r;
	}
};

class HostPropertiesDialog : public Box {
	FXDECLARE(HostPropertiesDialog)
private:
	FXTextField *domainField, *hostField;
	FXTextField *ip1, *ip2, *ip3, *ip4;
	FXCheckButton *ptrCheck;
	FXString hostName, oldIp;
protected:
	HostPropertiesDialog() {}
public:
	HostPropertiesDialog(FXWindow* owner, const FXString& zone,
	                      const FXString& host, const FXString& ip)
		: Box(owner, "Eigenschaften von " + host, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE,
		              0, 0, 400, 0, 0, 0, 0, 0),
		  hostName(host), oldIp(ip) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8);

		FXTabBook* tabs = new FXTabBook(main, NULL, 0, LAYOUT_FILL_X);
		new FXTabItem(tabs, "Host (A)", NULL);
		FXVerticalFrame* tabframe = new FXVerticalFrame(tabs, FRAME_THICK | FRAME_RAISED, 0,0,0,0, 10,10,10,10);

		new FXLabel(tabframe, "Übergeordnete Domäne:");
		domainField = new FXTextField(tabframe, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		domainField->setText(zone);
		domainField->disable();

		new FXLabel(tabframe, "Host (bei Nichtangabe wird übergeordneter Domänenname verwendet):");
		hostField = new FXTextField(tabframe, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		hostField->setText(host);
		hostField->disable();   // Umbenennen geht nur über Löschen und Neuanlegen

		new FXLabel(tabframe, "IP-Adresse:");
		FXHorizontalFrame* ipf = new FXHorizontalFrame(tabframe, 0,0,0,0,0, 0,0,0,0, 1,1);

		FXString o1="0",o2="0",o3="0",o4="0";
		FXString ipcopy = ip;
		int dot1 = ipcopy.find('.');
		int dot2 = ipcopy.find('.', dot1+1);
		int dot3 = ipcopy.find('.', dot2+1);
		if (dot1>0 && dot2>0 && dot3>0) {
			o1 = ipcopy.mid(0, dot1);
			o2 = ipcopy.mid(dot1+1, dot2-dot1-1);
			o3 = ipcopy.mid(dot2+1, dot3-dot2-1);
			o4 = ipcopy.mid(dot3+1, ipcopy.length()-dot3-1);
		}
		ip1 = new FXTextField(ipf, 3, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X); ip1->setText(o1);
		new FXLabel(ipf, ".");
		ip2 = new FXTextField(ipf, 3, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X); ip2->setText(o2);
		new FXLabel(ipf, ".");
		ip3 = new FXTextField(ipf, 3, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X); ip3->setText(o3);
		new FXLabel(ipf, ".");
		ip4 = new FXTextField(ipf, 3, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X); ip4->setText(o4);

		ptrCheck = new FXCheckButton(tabframe, "Entsprechenden PTR-Eintrag aktualisieren");

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}

	FXString getNewIp() const {
		return ip1->getText() + "." + ip2->getText() + "." + ip3->getText() + "." + ip4->getText();
	}
	FXString getHostName() const { return hostField->getText(); }
	FXString getOldIp() const { return oldIp; }
	bool updatePtr() const { return ptrCheck->getCheck() != 0; }

	virtual ~HostPropertiesDialog() {}
};
FXIMPLEMENT(HostPropertiesDialog, Box, NULL, 0)

// ---------------------------------------------------------------------
// Liste von IP-Adressen mit Hinzufügen/Entfernen/Nach oben/Nach unten --
// für Masterserver und Weiterleitungen, wie im Original.
// ---------------------------------------------------------------------
class AddressList : public FXVerticalFrame {
	FXDECLARE(AddressList)
private:
	FXTextField* field = NULL;
	FXList* items = NULL;
	FXButton *btnAdd = NULL, *btnDel = NULL, *btnUp = NULL, *btnDown = NULL;
protected:
	AddressList() {}
public:
	enum { ID_ADD = FXVerticalFrame::ID_LAST, ID_DEL, ID_UP, ID_DOWN, ID_LAST };

	AddressList(FXComposite* p, const FXString& label)
		: FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,3) {
		new FXLabel(this, label, NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
		const FXuint bs = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X;
		FXHorizontalFrame* row = new FXHorizontalFrame(this, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,0);
		FXVerticalFrame* left = new FXVerticalFrame(row, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,4);
		field = new FXTextField(left, 24, this, ID_ADD, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		FXPacker* lf = new FXPacker(left, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,76, 0,0,0,0);
		items = new FXList(lf, NULL, 0, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		FXVerticalFrame* right = new FXVerticalFrame(row, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,4);
		btnAdd  = new FXButton(right, "&Hinzufügen", NULL, this, ID_ADD, bs, 0,0,0,0, 8,8,2,2);
		btnDel  = new FXButton(right, "Entfer&nen", NULL, this, ID_DEL, bs, 0,0,0,0, 8,8,2,2);
		btnUp   = new FXButton(right, "Nach &oben", NULL, this, ID_UP, bs, 0,0,0,0, 8,8,2,2);
		btnDown = new FXButton(right, "Nach &unten", NULL, this, ID_DOWN, bs, 0,0,0,0, 8,8,2,2);
	}
	// Übernimmt eine noch im Eingabefeld stehende Adresse; false = ungültig.
	bool addField() {
		FXString t = field->getText();
		t.trim();
		if (t.empty()) return true;
		if (!dns::validAddress(t.text())) {
			ice2kui::error(this, MBOX_OK, "DNS", "\"%s\" ist keine gültige IP-Adresse.", t.text());
			return false;
		}
		if (items->findItem(t) < 0) items->appendItem(t);
		items->setCurrentItem(items->getNumItems() - 1);
		field->setText("");
		return true;
	}
	long onAdd(FXObject*, FXSelector, void*) { addField(); return 1; }
	long onDel(FXObject*, FXSelector, void*) {
		int i = items->getCurrentItem();
		if (i < 0) return 1;
		field->setText(items->getItemText(i));   // zum Ändern wieder ins Feld
		items->removeItem(i);
		return 1;
	}
	long onMove(FXObject*, FXSelector sel, void*) {
		int i = items->getCurrentItem(), j = FXSELID(sel) == ID_UP ? i - 1 : i + 1;
		if (i < 0 || j < 0 || j >= items->getNumItems()) return 1;
		items->moveItem(j, i);
		items->setCurrentItem(j);
		items->selectItem(j);
		return 1;
	}
	std::vector<std::string> get() const {
		std::vector<std::string> v;
		for (int i = 0; i < items->getNumItems(); i++) v.push_back(items->getItemText(i).text());
		// Noch nicht hinzugefügte Eingabe zählt mit -- auch eine ungültige,
		// damit sie beim Speichern gemeldet statt still verworfen wird.
		const std::string rest = field->getText().trim().text();
		if (!rest.empty() && std::find(v.begin(), v.end(), rest) == v.end()) v.push_back(rest);
		return v;
	}
	void set(const std::vector<std::string>& v) {
		items->clearItems();
		for (auto& a : v) items->appendItem(F(a));
		field->setText("");
	}
	virtual void enable()  { FXVerticalFrame::enable();  each(true); }
	virtual void disable() { FXVerticalFrame::disable(); each(false); }
private:
	void each(bool on) {
		FXWindow* w[] = { field, items, btnAdd, btnDel, btnUp, btnDown };
		for (auto x : w) if (x) { if (on) x->enable(); else x->disable(); }
		if (items) items->setBackColor(on ? getApp()->getBackColor() : getApp()->getBaseColor());
		if (field) field->setBackColor(on ? getApp()->getBackColor() : getApp()->getBaseColor());
	}
};
FXDEFMAP(AddressList) AddressListMap[] = {
	FXMAPFUNC(SEL_COMMAND, AddressList::ID_ADD, AddressList::onAdd),
	FXMAPFUNC(SEL_COMMAND, AddressList::ID_DEL, AddressList::onDel),
	FXMAPFUNCS(SEL_COMMAND, AddressList::ID_UP, AddressList::ID_DOWN, AddressList::onMove),
};
FXIMPLEMENT(AddressList, FXVerticalFrame, AddressListMap, ARRAYNUMBER(AddressListMap))

static void okCancel(FXComposite* main, FXDialogBox* dlg, const char* ok = "OK") {
	FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X | LAYOUT_SIDE_BOTTOM, 0,0,0,0, 0,0,10,0);
	new FXFrame(btnf, LAYOUT_FILL_X);
	new FXButton(btnf, ok, NULL, dlg, FXDialogBox::ID_ACCEPT,
	             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	new FXButton(btnf, "&Abbrechen", NULL, dlg, FXDialogBox::ID_CANCEL,
	             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
}

// ---------------------------------------------------------------------
// Assistent für "Neue Zone": Zonentyp, Speicherort, Forward/Reverse, Name.
//   Windows 2000:  Active Directory-integriert / Primär / Sekundär
//   ab 2003:       Primär / Sekundär / Stub, "In Active Directory
//                  speichern" als Häkchen, dazu der Replikationsbereich
// ---------------------------------------------------------------------
class NewZoneWizardDialog : public Box {
	FXDECLARE(NewZoneWizardDialog)
private:
	bool v2003 = false, dc = false;
	FXRadioButton* rbType[3] = { NULL, NULL, NULL };
	FXCheckButton* storeAd = NULL;
	FXListBox* scopeBox = NULL;
	FXRadioButton *rbForward, *rbReverse;
	FXSwitcher* switcher;
	FXTextField* domainField;
	FXTextField *net1, *net2, *net3;
	FXLabel* reverseNamePreview;
	AddressList* masters;
protected:
	NewZoneWizardDialog() {}
public:
	enum { ID_FWD = FXDialogBox::ID_LAST, ID_REV, ID_NETOCT, ID_TYPE, ID_STORE };

	long onScope(FXObject* sender, FXSelector, void*) {
		bool rev = (sender == rbReverse);
		rbForward->setCheck(!rev);
		rbReverse->setCheck(rev);
		switcher->setCurrent(rev ? 1 : 0);
		return 1;
	}
	long onNetOct(FXObject*, FXSelector, void*) {
		reverseNamePreview->setText("Zonenname: " + getReverseZoneName());
		return 1;
	}
	long onType(FXObject* sender, FXSelector, void*) {
		for (auto r : rbType) r->setCheck(sender == r);
		sync();
		return 1;
	}
	long onStore(FXObject*, FXSelector, void*) { sync(); return 1; }

	void sync() {
		if (needsMasters()) masters->enable(); else masters->disable();
		if (storeAd) { if (dc && rbType[0]->getCheck()) storeAd->enable(); else storeAd->disable(); }
		if (scopeBox) { if (isAd()) scopeBox->enable(); else scopeBox->disable(); }
	}

	NewZoneWizardDialog(FXWindow* owner, bool reverse, bool isDc, const std::string& realm)
		: Box(owner, "Assistent für neue Zone", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,460,0, 0,0,0,0),
		  v2003(TOOLS >= ice2kedition::Srv03), dc(isDc) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);

		FXGroupBox* typeBox = new FXGroupBox(main, "Zonentyp", FRAME_GROOVE | LAYOUT_FILL_X);
		const char* t2000[] = { "&Active Directory-integriert", "&Primär (Standard)", "&Sekundär (Standard)" };
		const char* t2003[] = { "&Primäre Zone", "&Sekundäre Zone", "S&tubzone (nur Namenserver-, SOA- und Host-Einträge)" };
		for (int i = 0; i < 3; i++) rbType[i] = new FXRadioButton(typeBox, v2003 ? t2003[i] : t2000[i], this, ID_TYPE);
		if (v2003) {
			storeAd = new FXCheckButton(typeBox, "Zone in Active Directory s&peichern (nur auf einem Domänencontroller)", this, ID_STORE);
			storeAd->setCheck(dc);
			new FXLabel(typeBox, "Zonendaten replizieren:", NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,4,0);
			scopeBox = new FXListBox(typeBox, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			const FXString d = F(realm.empty() ? std::string("...") : realm);
			scopeBox->appendItem("Auf allen DNS-Servern in der Active Directory-Domäne " + d);
			scopeBox->appendItem("Auf allen DNS-Servern in der Active Directory-Gesamtstruktur " + d);
			scopeBox->setNumVisible(2);
			rbType[0]->setCheck(TRUE);
		} else {
			if (!dc) rbType[0]->disable();
			rbType[dc ? 0 : 1]->setCheck(TRUE);
		}

		FXGroupBox* dir = new FXGroupBox(main, "Zone", FRAME_GROOVE | LAYOUT_FILL_X);
		rbForward = new FXRadioButton(dir, "&Forward-Lookupzone", this, ID_FWD);
		rbReverse = new FXRadioButton(dir, "&Reverse-Lookupzone", this, ID_REV);
		rbForward->setCheck(!reverse);
		rbReverse->setCheck(reverse);

		switcher = new FXSwitcher(dir, LAYOUT_FILL_X);
		FXVerticalFrame* fwdPage = new FXVerticalFrame(switcher, LAYOUT_FILL_X, 0,0,0,0, 0,0,4,4);
		new FXLabel(fwdPage, "Zonenname (z.B. beispiel.org):");
		domainField = new FXTextField(fwdPage, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);

		FXVerticalFrame* revPage = new FXVerticalFrame(switcher, LAYOUT_FILL_X, 0,0,0,0, 0,0,4,4);
		new FXLabel(revPage, "Netzwerk-ID (die ersten drei Oktette, z.B. 10.10.10):");
		FXHorizontalFrame* netf = new FXHorizontalFrame(revPage, 0,0,0,0,0, 0,0,0,0, 1,1);
		FXTextField** nets[] = { &net1, &net2, &net3 };
		for (int i = 0; i < 3; i++) {
			*nets[i] = new FXTextField(netf, 3, this, ID_NETOCT, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X);
			(*nets[i])->setText("10");
			new FXLabel(netf, i < 2 ? "." : ".x");
		}
		reverseNamePreview = new FXLabel(revPage, "Zonenname: " + getReverseZoneName());
		switcher->setCurrent(reverse ? 1 : 0);

		masters = new AddressList(main, "IP-Adressen der Masterserver (nur sekundäre Zone und Stubzone):");
		okCancel(main, this, "&Fertig stellen");
		sync();
	}

	bool isReverse() const { return rbReverse->getCheck(); }
	bool isAd() const { return v2003 ? dc && rbType[0]->getCheck() && storeAd->getCheck() : rbType[0]->getCheck() != 0; }
	bool isStub() const { return v2003 && rbType[2]->getCheck(); }
	bool isSecondary() const { return (v2003 ? rbType[1] : rbType[2])->getCheck() != 0; }
	bool needsMasters() const { return isStub() || isSecondary(); }
	dns::Scope scope() const { return scopeBox && scopeBox->getCurrentItem() == 1 ? dns::Scope::Forest : dns::Scope::Domain; }
	std::vector<std::string> getMasters() { return masters->get(); }
	FXString getZoneName() const { return isReverse() ? getReverseZoneName() : domainField->getText().trim(); }
	FXString getReverseZoneName() const {
		return net3->getText() + "." + net2->getText() + "." + net1->getText() + ".in-addr.arpa";
	}
	virtual ~NewZoneWizardDialog() {}
};
FXDEFMAP(NewZoneWizardDialog) NewZoneWizardDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewZoneWizardDialog::ID_FWD, NewZoneWizardDialog::onScope),
	FXMAPFUNC(SEL_COMMAND, NewZoneWizardDialog::ID_REV, NewZoneWizardDialog::onScope),
	FXMAPFUNC(SEL_CHANGED, NewZoneWizardDialog::ID_NETOCT, NewZoneWizardDialog::onNetOct),
	FXMAPFUNC(SEL_COMMAND, NewZoneWizardDialog::ID_TYPE, NewZoneWizardDialog::onType),
	FXMAPFUNC(SEL_COMMAND, NewZoneWizardDialog::ID_STORE, NewZoneWizardDialog::onStore),
};
FXIMPLEMENT(NewZoneWizardDialog, Box, NewZoneWizardDialogMap, ARRAYNUMBER(NewZoneWizardDialogMap))

// ---------------------------------------------------------------------
// "Eigenschaften von SERVER", Registerkarte "Weiterleitungen".
//   Windows 2000:  eine Liste für alles
//   ab 2003:       je DNS-Domäne eine eigene Liste (bedingte
//                  Weiterleitung), "Alle anderen DNS-Domänen" zuerst
// ---------------------------------------------------------------------
class ServerPropertiesDialog : public Box {
	FXDECLARE(ServerPropertiesDialog)
private:
	bool v2003 = false;
	FXCheckButton* enableFwd = NULL;
	FXList* domains = NULL;
	AddressList* addrs = NULL;
	FXCheckButton* noRecursion = NULL;
	std::vector<dns::Zone> entries;   // [0] = alle anderen Domänen
	int cur = 0;

	void store() {
		entries[cur].masters = addrs->get();
		entries[cur].forwardOnly = noRecursion->getCheck() != 0;
	}
	void load(int i) {
		cur = i;
		addrs->set(entries[i].masters);
		noRecursion->setCheck(entries[i].forwardOnly);
	}
protected:
	ServerPropertiesDialog() {}
public:
	enum { ID_DOMAIN = FXDialogBox::ID_LAST, ID_NEWDOMAIN, ID_DELDOMAIN, ID_ENABLE };

	ServerPropertiesDialog(FXWindow* owner, const FXString& server, const dns::Forwarders& f, const std::vector<dns::Zone>& cond)
		: Box(owner, "Eigenschaften von " + server, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,430,0, 0,0,0,0),
		  v2003(TOOLS >= ice2kedition::Srv03) {
		dns::Zone all;
		all.masters = f.servers;
		all.forwardOnly = f.only;
		entries.push_back(all);
		entries.insert(entries.end(), cond.begin(), cond.end());

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8);
		FXTabBook* tabs = new FXTabBook(main, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXTabItem(tabs, "Weiterleitungen", NULL);
		FXVerticalFrame* t = new FXVerticalFrame(tabs, FRAME_THICK | FRAME_RAISED, 0,0,0,0, 12,12,12,12, 0,8);
		new FXLabel(t, "Weiterleitungen sind Server, die DNS-Abfragen auflösen können, die von\n"
		               "diesem Server nicht beantwortet werden.", NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
		if (v2003) {
			new FXLabel(t, "DNS-&Domäne:", NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
			FXHorizontalFrame* row = new FXHorizontalFrame(t, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,0);
			FXPacker* lf = new FXPacker(row, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,76, 0,0,0,0);
			domains = new FXList(lf, this, ID_DOMAIN, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
			FXVerticalFrame* b = new FXVerticalFrame(row, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,4);
			const FXuint bs = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X;
			new FXButton(b, "&Neu...", NULL, this, ID_NEWDOMAIN, bs, 0,0,0,0, 8,8,2,2);
			new FXButton(b, "&Entfernen", NULL, this, ID_DELDOMAIN, bs, 0,0,0,0, 8,8,2,2);
			domains->appendItem("Alle anderen DNS-Domänen");
			for (size_t i = 1; i < entries.size(); i++) domains->appendItem(F(entries[i].name));
			domains->selectItem(0);
		} else {
			enableFwd = new FXCheckButton(t, "&Weiterleitung aktivieren", this, ID_ENABLE);
			enableFwd->setCheck(!f.servers.empty());
		}
		addrs = new AddressList(t, v2003 ? "IP-Adressenliste der Weiterleitungen für die ausgewählte Domäne:" : "IP-Adresse:");
		noRecursion = new FXCheckButton(t, v2003 ? "&Keine Rekursion für diese Domäne verwenden" : "&Keine Rekursion verwenden");
		load(0);
		if (enableFwd && !enableFwd->getCheck()) { addrs->disable(); noRecursion->disable(); }
		okCancel(main, this);
	}

	long onDomain(FXObject*, FXSelector, void*) {
		int i = domains->getCurrentItem();
		if (i < 0 || i == cur) return 1;
		store();
		load(i);
		return 1;
	}
	long onNewDomain(FXObject*, FXSelector, void*) {
		FXDialogBox d(this, "Neue Weiterleitung", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,320,0, 0,0,0,0);
		FXVerticalFrame* m = new FXVerticalFrame(&d, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(m, "DNS-Domäne:");
		FXTextField* tf = new FXTextField(m, 30, &d, FXDialogBox::ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		okCancel(m, &d);
		d.create();        // setFocus() vor create() bricht FOX mit fxerror ab
		tf->setFocus();
		if (!d.execute(PLACEMENT_OWNER)) return 1;
		std::string n = tf->getText().trim().text();
		if (!n.empty() && n.back() == '.') n.pop_back();
		if (!dns::validZoneName(n)) {
			ice2kui::error(this, MBOX_OK, "DNS", "\"%s\" ist kein gültiger Domänenname.", n.c_str());
			return 1;
		}
		for (size_t i = 1; i < entries.size(); i++)
			if (comparecase(F(entries[i].name), F(n)) == 0) {
				ice2kui::error(this, MBOX_OK, "DNS", "Für \"%s\" besteht bereits eine Weiterleitung.", n.c_str());
				return 1;
			}
		store();
		dns::Zone z;
		z.name = n;
		z.type = dns::ZoneType::Forward;
		entries.push_back(z);
		int i = domains->appendItem(F(n));
		domains->setCurrentItem(i);
		domains->selectItem(i);
		load(i);
		return 1;
	}
	long onDelDomain(FXObject*, FXSelector, void*) {
		if (cur == 0) {
			ice2kui::information(this, MBOX_OK, "DNS", "\"Alle anderen DNS-Domänen\" lässt sich nicht entfernen.");
			return 1;
		}
		entries.erase(entries.begin() + cur);
		domains->removeItem(cur);
		domains->setCurrentItem(0);
		domains->selectItem(0);
		load(0);
		return 1;
	}
	long onEnable(FXObject*, FXSelector, void*) {
		if (enableFwd->getCheck()) { addrs->enable(); noRecursion->enable(); }
		else { addrs->disable(); noRecursion->disable(); }
		return 1;
	}
	dns::Forwarders getForwarders() {
		store();
		dns::Forwarders f;
		if (!enableFwd || enableFwd->getCheck()) { f.servers = entries[0].masters; f.only = entries[0].forwardOnly; }
		return f;
	}
	std::vector<dns::Zone> getConditional() { store(); return std::vector<dns::Zone>(entries.begin() + 1, entries.end()); }
	virtual ~ServerPropertiesDialog() {}
};
FXDEFMAP(ServerPropertiesDialog) ServerPropertiesDialogMap[] = {
	FXMAPFUNC(SEL_CHANGED, ServerPropertiesDialog::ID_DOMAIN, ServerPropertiesDialog::onDomain),
	FXMAPFUNC(SEL_COMMAND, ServerPropertiesDialog::ID_NEWDOMAIN, ServerPropertiesDialog::onNewDomain),
	FXMAPFUNC(SEL_COMMAND, ServerPropertiesDialog::ID_DELDOMAIN, ServerPropertiesDialog::onDelDomain),
	FXMAPFUNC(SEL_COMMAND, ServerPropertiesDialog::ID_ENABLE, ServerPropertiesDialog::onEnable),
};
FXIMPLEMENT(ServerPropertiesDialog, Box, ServerPropertiesDialogMap, ARRAYNUMBER(ServerPropertiesDialogMap))

// ---------------------------------------------------------------------
// Dialog "Neuer Host" -- Kontextmenue auf einer Zone.
// Wie im Original: "Host hinzufügen" legt den Host sofort an und laesst
// den Dialog fuer weitere Hosts offen; "Fertig stellen" schliesst ihn.
// ---------------------------------------------------------------------

class DnsManager; // vorwaertsdeklariert, echte Definition folgt weiter unten

class NewHostDialog : public Box {
	FXDECLARE(NewHostDialog)
private:
	FXTextField *hostField;
	FXTextField *ip1, *ip2, *ip3, *ip4;
	FXCheckButton *ptrCheck;
	DnsManager* mgr;
	int zoneIdx;
protected:
	NewHostDialog() {}
public:
	enum { ID_ADDHOST = FXDialogBox::ID_LAST };

	long onAddHost(FXObject*, FXSelector, void*); // Implementierung folgt nach DnsManager

	NewHostDialog(FXWindow* owner, DnsManager* m, int zIdx, const FXString& zone)
		: Box(owner, "Neuer Host", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0, 0, 380, 0, 0,0,0,0),
		  mgr(m), zoneIdx(zIdx) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);

		new FXLabel(main, "Neuer Host in Zone: " + zone);

		new FXLabel(main, "Name (bei Nichtangabe wird der übergeordnete Domänenname verwendet):");
		hostField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);

		new FXLabel(main, "IP-Adresse:");
		FXHorizontalFrame* ipf = new FXHorizontalFrame(main, 0,0,0,0,0, 0,0,0,0, 1,1);
		ip1 = new FXTextField(ipf, 3, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X); ip1->setText("0");
		new FXLabel(ipf, ".");
		ip2 = new FXTextField(ipf, 3, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X); ip2->setText("0");
		new FXLabel(ipf, ".");
		ip3 = new FXTextField(ipf, 3, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X); ip3->setText("0");
		new FXLabel(ipf, ".");
		ip4 = new FXTextField(ipf, 3, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X); ip4->setText("0");

		ptrCheck = new FXCheckButton(main, "Entsprechenden PTR-Eintrag erstellen (falls Reverse-Zone vorhanden)");
		ptrCheck->setCheck(TRUE);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Host hinzufügen", NULL, this, ID_ADDHOST,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Fertig stellen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}

	void resetFields() {
		hostField->setText("");
		ip1->setText("0"); ip2->setText("0"); ip3->setText("0"); ip4->setText("0");
		hostField->setFocus();
	}

	virtual ~NewHostDialog() {}
};
FXDEFMAP(NewHostDialog) NewHostDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewHostDialog::ID_ADDHOST, NewHostDialog::onAddHost),
};
FXIMPLEMENT(NewHostDialog, Box, NewHostDialogMap, ARRAYNUMBER(NewHostDialogMap))

// ---------------------------------------------------------------------
// Dialog "Neuer Alias (CNAME)" -- gleiches Add/Fertig-Muster wie beim Host
// ---------------------------------------------------------------------

class NewAliasDialog : public Box {
	FXDECLARE(NewAliasDialog)
private:
	FXTextField *aliasField, *targetField;
	DnsManager* mgr;
	int zoneIdx;
protected:
	NewAliasDialog() {}
public:
	enum { ID_ADDALIAS = FXDialogBox::ID_LAST };
	long onAddAlias(FXObject*, FXSelector, void*);

	NewAliasDialog(FXWindow* owner, DnsManager* m, int zIdx, const FXString& zone)
		: Box(owner, "Neuer Alias", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0, 0, 400, 0, 0,0,0,0),
		  mgr(m), zoneIdx(zIdx) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Neuer Alias in Zone: " + zone);

		new FXLabel(main, "Aliasname (bei Nichtangabe wird der übergeordnete Domänenname verwendet):");
		aliasField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);

		new FXLabel(main, "Voll qualifizierter Domänenname (FQDN) für Zielhost:");
		targetField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Alias hinzufügen", NULL, this, ID_ADDALIAS,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Fertig stellen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}

	void resetFields() { aliasField->setText(""); targetField->setText(""); aliasField->setFocus(); }
	virtual ~NewAliasDialog() {}
};
FXDEFMAP(NewAliasDialog) NewAliasDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewAliasDialog::ID_ADDALIAS, NewAliasDialog::onAddAlias),
};
FXIMPLEMENT(NewAliasDialog, Box, NewAliasDialogMap, ARRAYNUMBER(NewAliasDialogMap))

// ---------------------------------------------------------------------
// Dialog "Neuer Mailserver (MX)" -- gleiches Add/Fertig-Muster
// ---------------------------------------------------------------------

class NewMxDialog : public Box {
	FXDECLARE(NewMxDialog)
private:
	FXTextField *nameField, *targetField, *prioField;
	DnsManager* mgr;
	int zoneIdx;
protected:
	NewMxDialog() {}
public:
	enum { ID_ADDMX = FXDialogBox::ID_LAST };
	long onAddMx(FXObject*, FXSelector, void*);

	NewMxDialog(FXWindow* owner, DnsManager* m, int zIdx, const FXString& zone)
		: Box(owner, "Neuer Mailserver", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0, 0, 420, 0, 0,0,0,0),
		  mgr(m), zoneIdx(zIdx) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Neuer Mailserver in Zone: " + zone);

		new FXLabel(main, "Host- oder untergeordneter Domänenname\n(bei Nichtangabe wird die übergeordnete Domäne verwendet):", NULL, JUSTIFY_LEFT);
		nameField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);

		new FXLabel(main, "Voll qualifizierter Domänenname (FQDN) des Mailservers:");
		targetField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);

		new FXLabel(main, "Mailserverpriorität:");
		prioField = new FXTextField(main, 5, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X);
		prioField->setText("10");

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Mailserver hinzufügen", NULL, this, ID_ADDMX,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Fertig stellen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}

	void resetFields() { nameField->setText(""); targetField->setText(""); prioField->setText("10"); nameField->setFocus(); }
	virtual ~NewMxDialog() {}
};
FXDEFMAP(NewMxDialog) NewMxDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewMxDialog::ID_ADDMX, NewMxDialog::onAddMx),
};
FXIMPLEMENT(NewMxDialog, Box, NewMxDialogMap, ARRAYNUMBER(NewMxDialogMap))

// ---------------------------------------------------------------------
// Dialog "Neuer Zeiger (PTR)" -- Kontextmenue auf einer Reverse-Lookupzone.
// Wie im Original: "Host-IP-Nummer" ist die IP im Netz der Zone (bei uns
// vereinfacht: nur das letzte Oktett, der Rest ergibt sich aus der Zone),
// "Hostname" ist der voll qualifizierte Name, auf den gezeigt wird.
// ---------------------------------------------------------------------

class NewPtrDialog : public Box {
	FXDECLARE(NewPtrDialog)
private:
	FXLabel *ipPrefixLabel;
	FXTextField *lastOctetField, *hostField;
	DnsManager* mgr;
	int zoneIdx;
protected:
	NewPtrDialog() {}
public:
	enum { ID_ADDPTR = FXDialogBox::ID_LAST };
	long onAddPtr(FXObject*, FXSelector, void*);

	NewPtrDialog(FXWindow* owner, DnsManager* m, int zIdx, const FXString& zone, const FXString& networkPrefix)
		: Box(owner, "Neuer Zeiger", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0, 0, 400, 0, 0,0,0,0),
		  mgr(m), zoneIdx(zIdx) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Neuer Zeiger in Zone: " + zone);

		new FXLabel(main, "Host-IP-Nummer:");
		FXHorizontalFrame* ipf = new FXHorizontalFrame(main, 0,0,0,0,0, 0,0,0,0, 1,1);
		ipPrefixLabel = new FXLabel(ipf, networkPrefix + ".");
		lastOctetField = new FXTextField(ipf, 4, NULL, 0, FRAME_SUNKEN | FRAME_THICK | JUSTIFY_CENTER_X);

		new FXLabel(main, "Hostname (voll qualifizierter Domänenname, FQDN):");
		hostField = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Zeiger hinzufügen", NULL, this, ID_ADDPTR,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Fertig stellen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}

	void resetFields() { lastOctetField->setText(""); hostField->setText(""); lastOctetField->setFocus(); }
	virtual ~NewPtrDialog() {}
};
FXDEFMAP(NewPtrDialog) NewPtrDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, NewPtrDialog::ID_ADDPTR, NewPtrDialog::onAddPtr),
};
FXIMPLEMENT(NewPtrDialog, Box, NewPtrDialogMap, ARRAYNUMBER(NewPtrDialogMap))

// ---------------------------------------------------------------------
// Dialog "Eigenschaften" einer Zone -- angelehnt an den "Allgemein"-Tab
// der Original-Zoneneigenschaften. Bei sekundären Zonen und Stubzonen
// lassen sich die Masterserver ändern, der Rest ist Anzeige.
// ---------------------------------------------------------------------

class ZonePropertiesDialog : public Box {
	FXDECLARE(ZonePropertiesDialog)
private:
	AddressList* masters = NULL;
protected:
	ZonePropertiesDialog() {}
public:
	bool agingWanted = false;
	enum { ID_AGING = FXDialogBox::ID_LAST };
	long onAging(FXObject* s, FXSelector, void* p) {
		agingWanted = true;
		return Box::handle(s, FXSEL(SEL_COMMAND, ID_CANCEL), p);
	}
	ZonePropertiesDialog(FXWindow* owner, const dns::Zone& z, const dns::Soa* soa, const FXString& networkId)
		: Box(owner, "Eigenschaften von " + F(z.name), DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,440,0, 0,0,0,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		FXMatrix* grid = new FXMatrix(main, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 4,2);
		auto addRow = [&](const char* label, const FXString& value) {
			new FXLabel(grid, label);
			FXTextField* tf = new FXTextField(grid, 34, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
			tf->setText(value);
			tf->disable();
		};
		addRow("Zonenname:", F(z.name));
		addRow("Zonentyp:", zoneTypeText(z) + (z.isReverse ? " -- Reverse-Lookupzone" : " -- Forward-Lookupzone"));
		if (z.isReverse) addRow("Netzwerk-ID:", networkId);
		if (!z.adIntegrated) addRow("Zonendatei:", z.file.empty() ? FXString("(keine)") : F(z.file));
		if (z.adIntegrated && TOOLS >= ice2kedition::Srv03) {
			const char* s = z.scope == dns::Scope::Forest ? "Alle DNS-Server in der Gesamtstruktur"
			              : z.scope == dns::Scope::Domain ? "Alle DNS-Server in der Active Directory-Domäne"
			              : z.scope == dns::Scope::Legacy ? "Alle Domänencontroller in der Domäne"
			              : z.scope == dns::Scope::Custom ? "Eigene Anwendungsverzeichnispartition" : "(unbekannt)";
			addRow("Replikation:", s);
			if (!z.partition.empty()) addRow("Verzeichnispartition:", F(z.partition));
		}
		if (soa) {
			addRow("Seriennummer:", F(std::to_string(soa->serial)));
			addRow("Primärer Server:", F(soa->mname));
			addRow("Aktualisierungsintervall:", F(std::to_string(soa->refresh)) + " s");
			addRow("Wiederholungsintervall:", F(std::to_string(soa->retry)) + " s");
			addRow("Ablaufintervall:", F(std::to_string(soa->expire)) + " s");
			addRow("Minimum (Negative-Cache-TTL):", F(std::to_string(soa->minimum)) + " s");
		}
		if (z.type == dns::ZoneType::Secondary || z.type == dns::ZoneType::Stub) {
			masters = new AddressList(main, "IP-Adressen der Masterserver:");
			masters->set(z.masters);
		}
		if (dns::Server::canAge(z)) {
			FXHorizontalFrame* r = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
			new FXLabel(r, "Klicken Sie auf \"Alterung\", um die Eigenschaften für die\nAlterung/den Aufräumvorgang festzulegen.", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
			new FXButton(r, "A&lterung...", NULL, this, ID_AGING, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_CENTER_Y, 0,0,0,0, 12,12,3,3);
		}
		okCancel(main, this);
	}
	std::vector<std::string> getMasters() {
		if (!masters) return {};
		return masters->get();
	}
	virtual ~ZonePropertiesDialog() {}
};
FXDEFMAP(ZonePropertiesDialog) ZonePropertiesDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, ZonePropertiesDialog::ID_AGING, ZonePropertiesDialog::onAging),
};
FXIMPLEMENT(ZonePropertiesDialog, Box, ZonePropertiesDialogMap, ARRAYNUMBER(ZonePropertiesDialogMap))

// ---------------------------------------------------------------------
// Generischer Dialog mit 1-4 Textfeldern -- fuer die Eigenschaften
// bestehender Records (Alias/MX/PTR/NS/Text/Dienst/IPv6-Host) UND fuer
// das Anlegen "anderer" neuer Datensaetze (NS/TXT/SRV/AAAA). Anders als
// bei Host/Zone gibt es hier kein "Hinzufuegen"-Schleifenmuster -- das
// entspricht dem Original: nur der New-Host-Assistent legt mehrere an,
// alle anderen "New Resource Record"-Dialoge sind klassisches OK/Abbrechen.
// ---------------------------------------------------------------------

class GenericPropsDialog : public Box {
	FXDECLARE(GenericPropsDialog)
private:
	std::vector<FXTextField*> fields;
protected:
	GenericPropsDialog() {}
public:
	virtual void create() {
		for (auto* t : fields) {   // Eingabetaste = OK
			t->setTarget(this);
			t->setSelector(ID_ACCEPT);
			t->setTextStyle(t->getTextStyle() | TEXTFIELD_ENTER_ONLY);
		}
		Box::create();
		if (!fields.empty()) { fields[0]->setFocus(); fields[0]->selectAll(); }
	}
	GenericPropsDialog(FXWindow* owner, const FXString& title, const FXString& infoLine,
	                    const std::vector<FXString>& labels, const std::vector<FXString>& initial)
		: Box(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0, 0, 420, 0, 0,0,0,0) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		if (!infoLine.empty()) new FXLabel(main, infoLine);

		for (size_t i = 0; i < labels.size(); ++i) {
			new FXLabel(main, labels[i]);
			FXTextField* tf = new FXTextField(main, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			if (i < initial.size()) tf->setText(initial[i]);
			fields.push_back(tf);
		}

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,8,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "OK", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}

	FXString getValue(size_t i) const { return (i < fields.size()) ? fields[i]->getText() : FXString(""); }
	virtual ~GenericPropsDialog() {}
};
FXIMPLEMENT(GenericPropsDialog, Box, NULL, 0)

// ---------------------------------------------------------------------
// Dialog "Ressourcendatensatztyp auswählen" -- entspricht dem Original
// "Andere neue Datensätze..."; hier auf die haeufigsten, fuer BIND9
// sinnvollen Typen beschraenkt: NS, TXT, SRV, AAAA.
// ---------------------------------------------------------------------

class OtherRecordTypeDialog : public Box {
	FXDECLARE(OtherRecordTypeDialog)
private:
	FXListBox* typeList;
protected:
	OtherRecordTypeDialog() {}
public:
	OtherRecordTypeDialog(FXWindow* owner)
		: Box(owner, "Ressourcendatensatztyp auswählen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,360,0, 0,0,0,0) {

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10);
		new FXLabel(main, "Wählen Sie einen Ressourcendatensatztyp:");

		typeList = new FXListBox(main, NULL, 0, FRAME_SUNKEN | LAYOUT_FILL_X);
		typeList->appendItem("Namenserver (NS)");
		typeList->appendItem("Text (TXT)");
		typeList->appendItem("Dienst (SRV)");
		typeList->appendItem("IPv6-Host (AAAA)");
		typeList->setCurrentItem(0);
		typeList->setNumVisible(4);

		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,10,0);
		new FXFrame(btnf, LAYOUT_FILL_X);
		new FXButton(btnf, "&Erstellen...", NULL, this, FXDialogBox::ID_ACCEPT,
		             BUTTON_NORMAL | BUTTON_DEFAULT | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
		new FXButton(btnf, "&Abbrechen", NULL, this, FXDialogBox::ID_CANCEL,
		             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 14,14,3,3);
	}

	FXint getSelected() const { return typeList->getCurrentItem(); }
	virtual ~OtherRecordTypeDialog() {}
};
FXIMPLEMENT(OtherRecordTypeDialog, Box, NULL, 0)

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------

// Namensfilterung (Dialog 117 aus dnsmgr.dll). Gilt für alle Zonen;
// Ordner bleiben sichtbar.
struct NameFilter { FXint mode = 0; FXString starts, contains; };
static NameFilter g_filter;

static void applyFilter(std::vector<dns::Record>& v) {
	if (g_filter.mode == 0) return;
	const FXString needle = FXString(g_filter.mode == 1 ? g_filter.starts : g_filter.contains).lower();
	v.erase(std::remove_if(v.begin(), v.end(), [&](const dns::Record& r) {
		if (r.isFolder || r.rawType == "SOA") return false;
		const FXint p = F(r.name).lower().find(needle);
		return g_filter.mode == 1 ? p != 0 : p < 0;
	}), v.end());
}

class NameFilterDialog : public Box {
	FXint mode;
	FXDataTarget target;
	FXTextField *starts, *contains;
public:
	NameFilterDialog(FXWindow* owner) : Box(owner, "Namensfilterung", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE), mode(g_filter.mode), target(mode) {
		FXVerticalFrame* m = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
		new FXLabel(m, "Die ausgewählten Einstellungen gelten für das gesamte DNS-Snap-In.", NULL, JUSTIFY_LEFT);
		new FXLabel(m, "Folgendes anzeigen:", NULL, JUSTIFY_LEFT);
		new FXRadioButton(m, "&Alle Namen", &target, FXDataTarget::ID_OPTION + 0);
		FXMatrix* g = new FXMatrix(m, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,6);
		new FXRadioButton(g, "&Namen, die anfangen mit:", &target, FXDataTarget::ID_OPTION + 1, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		starts = new FXTextField(g, 22, this, ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		new FXRadioButton(g, "Na&men, die enthalten:", &target, FXDataTarget::ID_OPTION + 2, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		contains = new FXTextField(g, 22, this, ID_ACCEPT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		starts->setText(g_filter.starts);
		contains->setText(g_filter.contains);
		okCancel(m, this);
	}
	// Wer etwas eintippt, meint auch die Option davor
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (sel == FXSEL(SEL_CHANGED, ID_ACCEPT)) { mode = s == starts ? 1 : 2; return 1; }
		return Box::handle(s, sel, p);
	}
	NameFilter result() const {
		NameFilter f;
		f.starts = FXString(starts->getText()).trim();
		f.contains = FXString(contains->getText()).trim();
		f.mode = (mode == 1 && f.starts.empty()) || (mode == 2 && f.contains.empty()) ? 0 : mode;
		return f;
	}
};

// Neue Delegierung: der Assistent (Name, dann Namenserver) auf einer Seite.
class DelegationDialog : public Box {
	FXTextField *name, *server, *address;
	FXIconList* list;
	FXString parent;
	FXLabel* full;
	enum { ID_NAME = FXDialogBox::ID_LAST, ID_ADD, ID_REMOVE };
public:
	DelegationDialog(FXWindow* owner, const FXString& parentDomain)
		: Box(owner, "Neue Delegierung", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,470,0), parent(parentDomain) {
		FXVerticalFrame* m = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,5);
		new FXLabel(m, "Geben Sie den Namen der DNS-Domäne an, die Sie erstellen möchten.\nDie Autorität für sie geht an die folgenden Namenserver über.", NULL, JUSTIFY_LEFT);
		new FXLabel(m, "&Delegierte Domäne:", NULL, JUSTIFY_LEFT);
		name = new FXTextField(m, 30, this, ID_NAME, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		full = new FXLabel(m, "Vollständig qualifizierter Domänenname:   " + parent, NULL, JUSTIFY_LEFT);
		new FXLabel(m, "Namen&server:", NULL, JUSTIFY_LEFT);
		FXPacker* p = new FXPacker(m, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,110, 0,0,0,0);
		list = new FXIconList(p, NULL, 0, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		list->appendHeader("Servername", NULL, 270);
		list->appendHeader("IP-Adresse", NULL, 150);
		FXMatrix* g = new FXMatrix(m, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,4);
		new FXLabel(g, "Server&name (vollqualifiziert):", NULL, LAYOUT_CENTER_Y);
		server = new FXTextField(g, 28, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		new FXLabel(g, "&IP-Adresse:", NULL, LAYOUT_CENTER_Y);
		address = new FXTextField(g, 28, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
		FXHorizontalFrame* b = new FXHorizontalFrame(m, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		new FXButton(b, "&Hinzufügen", NULL, this, ID_ADD, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 10,10,3,3);
		new FXButton(b, "&Entfernen", NULL, this, ID_REMOVE, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK, 0,0,0,0, 10,10,3,3);
		okCancel(m, this);
	}
	virtual void create() { Box::create(); name->setFocus(); }
	bool addServer() {
		const FXString s = FXString(server->getText()).trim(), a = FXString(address->getText()).trim();
		if (s.empty()) return true;
		if (!dns::validZoneName(S(s)) || (!a.empty() && !dns::validAddress(S(a)))) {
			ice2kui::error(this, MBOX_OK, "DNS", "Geben Sie einen vollständigen Servernamen und eine gültige IP-Adresse an.");
			return false;
		}
		for (FXint i = list->getNumItems() - 1; i >= 0; i--)   // Adresse nachgetragen
			if (comparecase(list->getItemText(i).section('\t', 0), s) == 0) list->removeItem(i);
		list->appendItem(s + "\t" + a);
		server->setText("");
		address->setText("");
		return true;
	}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (sel == FXSEL(SEL_CHANGED, ID_NAME)) {
			const FXString n = FXString(name->getText()).trim();
			full->setText("Vollständig qualifizierter Domänenname:   " + (n.empty() ? parent : n + "." + parent));
			return 1;
		}
		if (sel == FXSEL(SEL_COMMAND, ID_NAME)) return 1;
		if (sel == FXSEL(SEL_COMMAND, ID_ADD)) { addServer(); return 1; }
		if (sel == FXSEL(SEL_COMMAND, ID_REMOVE)) { if (list->getCurrentItem() >= 0) list->removeItem(list->getCurrentItem()); return 1; }
		// Einen noch nicht übernommenen Server nicht verlieren.
		if (sel == FXSEL(SEL_COMMAND, ID_ACCEPT) && !addServer()) return 1;
		return Box::handle(s, sel, p);
	}
	std::string domain() const { return S(FXString(name->getText()).trim()); }
	std::vector<dns::NameServer> servers() const {
		std::vector<dns::NameServer> v;
		for (FXint i = 0; i < list->getNumItems(); i++)
			v.push_back({ S(list->getItemText(i).section('\t', 0)), S(list->getItemText(i).section('\t', 1)) });
		return v;
	}
};

// Alterung einer Zone (Dialog 121) bzw. aller Zonen (Dialog 124).
class AgingDialog : public Box {
	FXCheckButton* on;
	FXTextField *value[2];
	FXListBox* unit[2];
	static void fill(FXTextField* t, FXListBox* u, long hours) {
		const bool days = hours % 24 == 0;
		t->setText(FXStringVal((FXint)(days ? hours / 24 : hours)));
		u->setCurrentItem(days ? 1 : 0);
	}
public:
	AgingDialog(FXWindow* owner, bool all, const dns::Aging& a)
		: Box(owner, all ? "Serveralterung/Eigenschaften für Aufräumvorgang" : "Zonenalterung/Eigenschaften für Aufräumvorgang", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE) {
		FXVerticalFrame* m = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,8);
		on = new FXCheckButton(m, "Veraltete &Ressourceneinträge aufräumen");
		on->setCheck(a.on);
		struct { const char *title, *text, *label; } part[2] = {
			{ "Kein Aktualisierungsintervall", "Die Zeit zwischen der letzten Aktualisierung des Zeitstempels eines Eintrags\nund dem Zeitpunkt, ab dem der Zeitstempel wieder aktualisiert werden darf.", "&Kein Aktualisierungsintervall:" },
			{ "Aktualisierungsintervall", "Die Zeit zwischen dem frühesten Zeitpunkt, zu dem der Zeitstempel aktualisiert\nwerden kann, und dem Zeitpunkt, ab dem der Eintrag aufgeräumt werden darf.\nSie muss länger sein als der Abstand, in dem sich Computer neu registrieren.", "&Aktualisierungsintervall:" }
		};
		for (int i = 0; i < 2; i++) {
			FXGroupBox* g = new FXGroupBox(m, part[i].title, GROUPBOX_NORMAL | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8, 0,6);
			new FXLabel(g, part[i].text, NULL, JUSTIFY_LEFT);
			FXHorizontalFrame* r = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
			new FXLabel(r, part[i].label, NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,170,0);
			value[i] = new FXTextField(r, 5, NULL, 0, TEXTFIELD_INTEGER | FRAME_SUNKEN | FRAME_THICK);
			unit[i] = new FXListBox(r, NULL, 0, LISTBOX_NORMAL | FRAME_SUNKEN | FRAME_THICK);
			unit[i]->appendItem("Stunden");
			unit[i]->appendItem("Tage");
			unit[i]->setNumVisible(2);
			fill(value[i], unit[i], i ? a.refresh : a.noRefresh);
		}
		okCancel(m, this);
	}
	dns::Aging result() const {
		dns::Aging a;
		a.on = on->getCheck();
		long h[2];
		for (int i = 0; i < 2; i++) h[i] = std::min(87600L, std::max(1L, atol(value[i]->getText().text()) * (unit[i]->getCurrentItem() == 1 ? 24 : 1)));
		a.noRefresh = h[0];
		a.refresh = h[1];
		return a;
	}
};

// Alterung nützt nur, wenn Samba auch aufräumt.
static void offerScavenging(FXWindow* owner) {
	if (server().scavenging()) return;
	if (ice2kui::question(owner, MBOX_YES_NO, "DNS",
	        "Samba entfernt veraltete Einträge nur, wenn der Aufräumvorgang auf diesem Server\n"
	        "eingeschaltet ist (\"dns zone scavenging\" in smb.conf). Das ist er derzeit nicht.\n\n"
	        "Jetzt einschalten? Wirksam wird es mit dem nächsten Start des Domänencontrollers.") != MBOX_CLICKED_YES) return;
	std::string err;
	if (!server().setScavenging(true, err)) ice2kui::error(owner, MBOX_OK, "DNS", "%s", err.c_str());
}

class DnsManager : public FXMainWindow {
	FXDECLARE(DnsManager)
private:
	FXDockSite* topdock;
	FXHorizontalFrame* statusbarcont;
	FXLabel* statuslbl;

	FXToolBarShell* mbshell;
	FXMenuBar* menubar;
	FXMenuPane *konsolemenu, *fenstermenu, *hilfemenu;

	FXToolBarShell* tbshell;
	FXToolBar* toolbar;

	FXSplitter* splitter;
	FXTreeList* tree;
	mmc::List* list;
	mmc::Console* console = NULL;
	void treeMenu(FXMenuPane* menu);
	void listMenu(FXMenuPane* menu);

	FXTreeItem *rootItem, *serverItem, *fwdItem, *revItem;
	std::vector<FXTreeItem*> zoneItems;
	// AD-Zonen: Baumknoten der Unterdomänen -> (Zone, Pfad relativ zur Zone),
	// und je Zone der gerade angezeigte Pfad.
	std::map<FXTreeItem*, std::pair<int, std::string>> adSubItems;
	std::vector<std::string> adPath;
	// "Neue Domäne": leere Ordner, die erst mit dem ersten Eintrag in die Zone
	// gelangen. Zonenname -> Pfade.
	std::map<std::string, std::set<std::string>> newDomains;
	void loadPath(int zoneIdx, const std::string& path);
	// Domäne, in der neue Einträge landen: "labor.firma.test"
	FXString contextDomain() const { return F((contextPath().empty() ? "" : contextPath() + ".") + zones[contextZoneIdx].name); }
	std::string contextPath() const { return contextZoneIdx >= 0 && contextZoneIdx < (int)adPath.size() ? adPath[contextZoneIdx] : ""; }
	void addAdSubItems(FXTreeItem* parent, int zoneIdx);
	void showAdPath(int zoneIdx, const std::string& path);
	void reloadZoneView(int zoneIdx);
	std::vector<dns::Zone> deadZones;       // Dateizonen, die eine AD-Zone verdeckt
	std::set<std::string> askedDead;
	std::string adError, lastNotice;
	std::vector<dns::Zone> zones;
	std::vector<std::vector<dns::Record> > zoneRecords;
	bool demoData = false;    // nur Beispieldaten im Speicher
	bool isDc = false;
	bool canEdit(int zoneIdx, const char* what);
	bool setPtr(const std::string& oldIp, const std::string& newIp, const std::string& fqdn, std::string& err);
	void showZoneList(bool reverse);

	FXIcon *icoRoot, *icoServer, *icoFolder, *icoRecord;

	// Fuer die Kontextmenues "Neue Zone" / "Neuer Host" gemerkt:
	// welche Zone war unter dem Rechtsklick, der das Menue geoeffnet hat.
	int contextZoneIdx;

protected:
	DnsManager() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_REFRESH, ID_ABOUT, ID_NEWZONE, ID_NEWHOST,
	       ID_DELETEZONE, ID_DELETERECORD, ID_PROPERTIES, ID_NEWCNAME, ID_NEWMX, ID_ZONEPROPS, ID_NEWPTR,
	       ID_NEWOTHER, ID_SERVICECHECK, ID_NOTICE, ID_SERVERPROPS, ID_FLUSH, ID_TRANSFER,
	       ID_NEWDOMAIN, ID_NEWDELEGATION, ID_RELOADZONE, ID_WRITEZONE, ID_WRITEALL, ID_AGINGALL, ID_FILTER, ID_DELETEDOMAIN };

	long onTreeChanged(FXObject*, FXSelector, void*);
	long onTreeRightClick(FXObject*, FXSelector, void*);
	long onListDouble(FXObject*, FXSelector, void*);
	long onListRightClick(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	long onNewZone(FXObject*, FXSelector, void*);
	long onNewHost(FXObject*, FXSelector, void*);
	long onNewCname(FXObject*, FXSelector, void*);
	long onNewMx(FXObject*, FXSelector, void*);
	long onNewPtr(FXObject*, FXSelector, void*);
	long onNewOther(FXObject*, FXSelector, void*);
	long onZoneProperties(FXObject*, FXSelector, void*);
	long onDeleteZone(FXObject*, FXSelector, void*);
	long onServerProperties(FXObject*, FXSelector, void*);
	long onFlushCache(FXObject*, FXSelector, void*);
	long onTransfer(FXObject*, FXSelector, void*);
	long onNewDomain(FXObject*, FXSelector, void*);
	long onNewDelegation(FXObject*, FXSelector, void*);
	long onZoneCommand(FXObject*, FXSelector, void*);
	long onAgingAll(FXObject*, FXSelector, void*);
	long onFilter(FXObject*, FXSelector, void*);
	long onDeleteDomain(FXObject*, FXSelector, void*);
	long onDeleteRecord(FXObject*, FXSelector, void*);
	long onProperties(FXObject*, FXSelector, void*);

	DnsManager(FXApp* a);
	void loadZones();
	void showZoneRecords(int idx);
	void openHostProperties(int zoneIdx, int recIdx);
	int currentZoneIdxFromTree();
	bool appendZoneRecord(int zoneIdx, const FXString& fullLine, FXString& errorMsg);
	bool createHostRecord(int zoneIdx, const FXString& host, const FXString& ip, bool wantPtr, FXString& errorMsg);
	bool createCnameRecord(int zoneIdx, const FXString& alias, const FXString& target, FXString& errorMsg);
	bool createMxRecord(int zoneIdx, const FXString& name, const FXString& target, int priority, FXString& errorMsg);
	bool createPtrRecord(int zoneIdx, const FXString& lastOctet, const FXString& hostFqdn, FXString& errorMsg);
	bool modifyRecord(int zoneIdx, const dns::Record& old, const FXString& newFullLine, FXString& errorMsg);
	virtual void create();
	bool checkService();
	long onServiceCheck(FXObject*, FXSelector, void*);
	long onNotice(FXObject*, FXSelector, void*);
	bool serviceErrorShown = false;
	virtual ~DnsManager() {}
};

FXDEFMAP(DnsManager) DnsManagerMap[] = {
	FXMAPFUNC(SEL_CHANGED, DnsManager::ID_TREE, DnsManager::onTreeChanged),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, DnsManager::ID_TREE, DnsManager::onTreeRightClick),
	FXMAPFUNC(SEL_DOUBLECLICKED, DnsManager::ID_LIST, DnsManager::onListDouble),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, DnsManager::ID_LIST, DnsManager::onListRightClick),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_REFRESH, DnsManager::onRefresh),
	FXMAPFUNC(SEL_TIMEOUT, DnsManager::ID_SERVICECHECK, DnsManager::onServiceCheck),
	FXMAPFUNC(SEL_CHORE, DnsManager::ID_NOTICE, DnsManager::onNotice),
	FXMAPFUNC(SEL_TIMEOUT, DnsManager::ID_NOTICE, DnsManager::onNotice),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_ABOUT, DnsManager::onAbout),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_NEWZONE, DnsManager::onNewZone),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_NEWHOST, DnsManager::onNewHost),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_NEWCNAME, DnsManager::onNewCname),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_NEWMX, DnsManager::onNewMx),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_NEWPTR, DnsManager::onNewPtr),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_NEWOTHER, DnsManager::onNewOther),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_ZONEPROPS, DnsManager::onZoneProperties),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_DELETEZONE, DnsManager::onDeleteZone),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_SERVERPROPS, DnsManager::onServerProperties),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_FLUSH, DnsManager::onFlushCache),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_TRANSFER, DnsManager::onTransfer),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_NEWDOMAIN, DnsManager::onNewDomain),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_NEWDELEGATION, DnsManager::onNewDelegation),
	FXMAPFUNCS(SEL_COMMAND, DnsManager::ID_RELOADZONE, DnsManager::ID_WRITEALL, DnsManager::onZoneCommand),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_AGINGALL, DnsManager::onAgingAll),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_FILTER, DnsManager::onFilter),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_DELETEDOMAIN, DnsManager::onDeleteDomain),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_DELETERECORD, DnsManager::onDeleteRecord),
	FXMAPFUNC(SEL_COMMAND, DnsManager::ID_PROPERTIES, DnsManager::onProperties),
};
FXIMPLEMENT(DnsManager, FXMainWindow, DnsManagerMap, ARRAYNUMBER(DnsManagerMap))

DnsManager::DnsManager(FXApp* a)
	: FXMainWindow(a, "DNS", NULL, NULL, DECOR_ALL, 0, 0, 780, 480, 0,0,0,0,0,0) {

	topdock = new FXDockSite(this, FRAME_SUNKEN | DOCKSITE_NO_WRAP | LAYOUT_SIDE_TOP | LAYOUT_FILL_X);

	statusbarcont = new FXHorizontalFrame(this, JUSTIFY_LEFT | LAYOUT_FILL_X | LAYOUT_SIDE_BOTTOM,
	                                       0,0,0,0, 0,1,2,0,2,2);
	statuslbl = new FXLabel(statusbarcont, " ", NULL,
	                         LABEL_NORMAL | FRAME_SUNKEN | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 1,1,1,1);

	mbshell = new FXToolBarShell(this, FRAME_SUNKEN);
	menubar = new FXMenuBar(topdock, mbshell,
	                         LAYOUT_DOCK_SAME | LAYOUT_SIDE_TOP | LAYOUT_FILL_Y | FRAME_RAISED,
	                         0,0,0,0, 2,6,2,2, 4,4);
	new FXToolBarGrip(menubar, menubar, FXMenuBar::ID_TOOLBARGRIP, TOOLBARGRIP_SINGLE, 0,0,0,0, 0,2,0,0);

	konsolemenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&Konsole", NULL, konsolemenu);
	new FXMenuCommand(konsolemenu, "&Beenden", NULL, getApp(), FXApp::ID_QUIT);

	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->canConnect = true;
	console->treeMenu = [this](FXMenuPane* m) { treeMenu(m); };
	console->listMenu = [this](FXMenuPane* m) { listMenu(m); };
	console->viewMenu = [this](FXMenuPane* m) { new FXMenuCommand(m, "&Filter...", NULL, this, ID_FILTER); };
	// Unterordner werden erst beim Öffnen geladen.
	console->expandNode = [this](FXTreeItem* item) {
		if (item->getFirst()) return;
		auto sub = adSubItems.find(item);
		if (sub == adSubItems.end()) return;
		loadPath(sub->second.first, sub->second.second);
		addAdSubItems(item, sub->second.first);
	};
	new FXMenuTitle(menubar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(menubar, "&Ansicht", NULL, console->viewPane());

	fenstermenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&Fenster", NULL, fenstermenu);
	console->fillWindowMenu(fenstermenu);

	hilfemenu = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&?", NULL, hilfemenu);
	new FXMenuCommand(hilfemenu, "&Info...", NULL, this, ID_ABOUT);

	tbshell = new FXToolBarShell(this, FRAME_SUNKEN);
	toolbar = new FXToolBar(topdock, tbshell,
	                         LAYOUT_FILL_Y | LAYOUT_DOCK_SAME | LAYOUT_SIDE_TOP | FRAME_RAISED,
	                         0,0,0,0, 0,5,0,0, 1,1);
	new FXToolBarGrip(toolbar, toolbar, FXToolBar::ID_TOOLBARGRIP, TOOLBARGRIP_SINGLE, 0,0,0,0, 2,3,2,2);

	console->toolbar(toolbar);

	new FXSeparator(this, SEPARATOR_NONE|LAYOUT_FIX_HEIGHT, 0,0,0,2);

	splitter = new FXSplitter(this, LAYOUT_FILL_X|LAYOUT_FILL_Y|SPLITTER_TRACKING);

	FXPacker* treeframe = new FXPacker(splitter, FRAME_NORMAL|LAYOUT_FILL_Y, 0,0,270,0, 0,0,0,0);
	tree = new FXTreeList(treeframe, this, ID_TREE,
	                       SCROLLERS_DONT_TRACK|FRAME_NORMAL|LAYOUT_FILL_X|LAYOUT_FILL_Y|
	                       TREELIST_SHOWS_BOXES|TREELIST_SHOWS_LINES|TREELIST_BROWSESELECT|TREELIST_ROOT_BOXES);

	FXPacker* listframe = new FXPacker(splitter, FRAME_NORMAL|LAYOUT_FILL_Y|LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(listframe, this, ID_LIST, LAYOUT_FILL_X|LAYOUT_FILL_Y|FRAME_NORMAL);
	console->attach(tree, treeframe, list);
	console->part("Standardsym&bolleiste", toolbar);
	console->part("&Statusleiste", statusbarcont);
	list->appendHeader("Name", NULL, 200);
	list->appendHeader("Typ", NULL, 110);
	list->appendHeader("Daten", NULL, 260);

	icoRoot = new FXPNGIcon(getApp(), resico_network, IMAGE_NEAREST); icoRoot->create();
	icoServer = new FXPNGIcon(getApp(), resico_server, IMAGE_NEAREST); icoServer->create();
	icoFolder = new FXPNGIcon(getApp(), resico_folder, IMAGE_NEAREST); icoFolder->create();
	icoRecord = new FXPNGIcon(getApp(), resico_record, IMAGE_NEAREST); icoRecord->create();

	rootItem = tree->appendItem(0, "DNS", icoRoot, icoRoot);
	serverItem = tree->appendItem(rootItem, F(hostName()), icoServer, icoServer);
	fwdItem = tree->appendItem(serverItem, "Forward-Lookupzonen", icoFolder, icoFolder);
	revItem = tree->appendItem(serverItem, "Reverse-Lookupzonen", icoFolder, icoFolder);
	tree->expandTree(rootItem);
	tree->expandTree(serverItem);

	loadZones();
}

void DnsManager::loadZones() {
	// Alte Zonen-Knoten aus dem Baum entfernen, bevor wir sie neu anlegen --
	// sonst haeufen sich bei jedem loadZones()-Aufruf doppelte Eintraege an.
	FXTreeItem* loop = fwdItem->getFirst();
	while (loop) { FXTreeItem* n = loop->getNext(); tree->removeItem(loop); loop = n; }
	loop = revItem->getFirst();
	while (loop) { FXTreeItem* n = loop->getNext(); tree->removeItem(loop); loop = n; }

	// Fehlt named.conf.local ganz und haben wir Root-Rechte: gleich eine
	// echte Demo-Zone auf die Platte schreiben.
	if (g_haveRoot && namedConfLocalIsMissing()) {
		statuslbl->setText(seedDemoZoneOnDisk()
			? "Keine Konfiguration gefunden -- Demo-Zone nach /etc/bind/ geschrieben."
			: "Demo-Zone konnte nicht nach /etc/bind/ geschrieben werden.");
	}

	zones.clear();
	zoneRecords.clear();
	zoneItems.clear();
	adSubItems.clear();
	demoData = false;
	isDc = server().isDc();

	// Bedingte Weiterleitungen stehen in den Servereigenschaften, nicht im Baum.
	for (auto& z : server().fileZones())
		if (z.type != dns::ZoneType::Forward) zones.push_back(z);

	// AD-integrierte Zonen des Domänencontrollers
	size_t fileCount = zones.size();
	deadZones.clear();
	adError.clear();
	if (g_haveRoot && isDc) {
		const bool dlz = server().usesDlz();
		for (auto& z : server().adZones(adError)) {
			bool dup = false;
			for (size_t i = 0; i < zones.size() && !dup; i++) if (!zones[i].adIntegrated && comparecase(F(zones[i].name), F(z.name)) == 0) {
				// Antwortet Samba selbst, gilt die Zone im Active Directory
				if (dlz) dup = true; else { deadZones.push_back(zones[i]); zones.erase(zones.begin() + i--); fileCount--; }
			}
			if (!dup) zones.push_back(z);
		}
	}

	if (zones.empty() && isDc) {
		statuslbl->setText(g_haveRoot
			? "Die Active Directory-Zonen konnten nicht gelesen werden (samba-tool dns)."
			: "Keine Root-Rechte -- die Active Directory-Zonen lassen sich nicht lesen.");
	} else if (zones.empty()) {
		statuslbl->setText(g_haveRoot
			? "Konnte keine Zonen laden -- zeige Demo-Daten nur im Speicher."
			: "Keine Root-Rechte -- zeige Demo-Daten nur im Speicher (nichts wird geschrieben).");
		demoData = true;
		dns::Zone demo;
		demo.name = "zwiebelchen.org";
		zones.push_back(demo);
		zoneRecords.push_back(dns::parseZoneText(
			"@ IN SOA win2k-server. admin. 1 604800 86400 2419200 604800\n@ IN NS win2k-server.\nwin2k-server IN A 10.10.10.91\n", demo.name));
	} else {
		for (auto& z : zones) { zoneRecords.push_back(server().records(z)); applyFilter(zoneRecords.back()); }
		if (zones.size() > fileCount)
			statuslbl->setText(F(std::to_string(zones.size() - fileCount)) + " Active Directory-integrierte Zone(n) geladen.");
	}

	for (auto& z : zones) {
		FXTreeItem* parent = z.isReverse ? revItem : fwdItem;
		// Beispieldaten deutlich kennzeichnen, damit sie niemand für echt hält.
		zoneItems.push_back(tree->appendItem(parent, F(z.name) + (demoData ? " (Beispieldaten)" : ""), icoFolder, icoFolder));
	}
	if (!adError.empty()) statuslbl->setText("Die Active Directory-Zonen konnten nicht gelesen werden: " + F(adError));
	getApp()->addChore(this, ID_NOTICE);
	adPath.assign(zones.size(), std::string());
	// Unterdomänen als Unterordner im Baum, wie im Original.
	for (size_t i = 0; i < zones.size(); i++)
		addAdSubItems(zoneItems[i], (int)i);
}

// Rechts die Zonen mit ihrem Typ, wenn links "Forward-" oder
// "Reverse-Lookupzonen" gewählt ist.
void DnsManager::showZoneList(bool reverse) {
	list->clearItems();
	for (auto& z : zones) {
		if (z.isReverse != reverse) continue;
		FXString from;
		for (auto& m : z.masters) from += (from.empty() ? "Masterserver: " : ", ") + F(m);
		list->appendItem(F(z.name) + "\t" + zoneTypeText(z) + "\t" + from, icoFolder, icoFolder);
	}
}

void DnsManager::showZoneRecords(int idx) {
	list->clearItems();
	if (idx < 0 || idx >= (int)zoneRecords.size()) return;
	for (auto& r : zoneRecords[idx]) {
		FXString txt = F(r.name) + "\t" + F(r.type) + "\t" + F(r.data);
		FXIcon* i = r.isFolder ? icoFolder : icoRecord;
		list->appendItem(txt, i, i);
	}
}

// Unterordner für die Unterdomänen, die zoneRecords[zoneIdx] gerade enthält.
void DnsManager::addAdSubItems(FXTreeItem* parent, int zoneIdx) {
	if (parent->getFirst()) return;   // schon aufgebaut
	for (auto& r : zoneRecords[zoneIdx]) {
		if (!r.isFolder) continue;
		FXTreeItem* child = tree->appendItem(parent, F(r.name), icoFolder, icoFolder);
		adSubItems[child] = { zoneIdx, r.rawName };
	}
}

// Datensätze eines Knotens laden, samt noch leerer neuer Domänen.
void DnsManager::loadPath(int zoneIdx, const std::string& path) {
	zoneRecords[zoneIdx] = server().records(zones[zoneIdx], path);
	auto fresh = newDomains.find(zones[zoneIdx].name);
	if (fresh != newDomains.end()) {
		for (auto& d : fresh->second) {
			const size_t dot = d.find('.');
			if ((dot == std::string::npos ? std::string() : d.substr(dot + 1)) != path) continue;
			bool there = false;
			for (auto& r : zoneRecords[zoneIdx]) if (r.isFolder && comparecase(F(r.rawName), F(d)) == 0) there = true;
			if (there) continue;
			dns::Record r;
			r.name = d.substr(0, dot);
			r.rawName = d;
			r.type = "(Unterdomäne)";
			r.isFolder = true;
			zoneRecords[zoneIdx].push_back(r);
		}
	}
	applyFilter(zoneRecords[zoneIdx]);
	adPath[zoneIdx] = path;
}

// Einträge eines Knotens laden und anzeigen.
void DnsManager::showAdPath(int zoneIdx, const std::string& path) {
	getApp()->beginWaitCursor();
	loadPath(zoneIdx, path);
	getApp()->endWaitCursor();
	showZoneRecords(zoneIdx);
}

long DnsManager::onTreeChanged(FXObject*, FXSelector, void*) {
	FXTreeItem* cur = tree->getCurrentItem();
	if (!cur) return 1;
	for (size_t i = 0; i < zoneItems.size(); ++i) {
		if (zoneItems[i] == cur) {
			if (!demoData && !adPath[i].empty()) showAdPath((int)i, "");
			else showZoneRecords((int)i);
			return 1;
		}
	}
	auto sub = adSubItems.find(cur);
	if (sub != adSubItems.end()) {
		showAdPath(sub->second.first, sub->second.second);
		addAdSubItems(cur, sub->second.first);   // nächste Ebene erst bei Bedarf
		return 1;
	}
	if (cur == fwdItem || cur == revItem) showZoneList(cur == revItem);
	else list->clearItems();
	return 1;
}

// Beschriftungen aus dnsmgr.dll (deutsches Windows 2000 SP4), Texte
// 1531-1603.
void DnsManager::treeMenu(FXMenuPane* menu) {
	FXTreeItem* item = tree->getCurrentItem();
	// Unterdomänen einer AD-Zone gehören zu ihrer Zone; neue Einträge landen dort.
	contextZoneIdx = currentZoneIdxFromTree();
	const bool subdomain = adSubItems.count(item) != 0;
	if (item == serverItem) {
		new FXMenuCommand(menu, "&Neue Zone...", NULL, this, ID_NEWZONE);
		bool ad = false;
		for (auto& z : zones) if (dns::Server::canAge(z)) ad = true;
		if (ad) new FXMenuCommand(menu, "&Alterung/Aufräumvorgang für alle Zonen festlegen...", NULL, this, ID_AGINGALL);
		new FXMenuCommand(menu, "Ser&verdatendateien aktualisieren", NULL, this, ID_WRITEALL);
		new FXMenuCommand(menu, "Cache &löschen", NULL, this, ID_FLUSH);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_SERVERPROPS);
	} else if (item == fwdItem || item == revItem) {
		new FXMenuCommand(menu, "&Neue Zone...", NULL, this, ID_NEWZONE);
	} else if (contextZoneIdx >= 0) {
		const dns::Zone& z = zones[contextZoneIdx];
		if (!z.adIntegrated && z.type != dns::ZoneType::Primary) {
			// Kopie einer fremden Zone: Einträge ändert man auf dem Master.
			new FXMenuCommand(menu, "Über&tragung vom Master", NULL, this, ID_TRANSFER);
		} else {
			if (!z.adIntegrated && !subdomain) {
				new FXMenuCommand(menu, "&Serverdatendatei aktualisieren", NULL, this, ID_WRITEZONE);
				new FXMenuCommand(menu, "&Neu laden", NULL, this, ID_RELOADZONE);
				new FXMenuSeparator(menu);
			}
			if (z.isReverse) new FXMenuCommand(menu, "Neuer &Zeiger...", NULL, this, ID_NEWPTR);
			else {
				new FXMenuCommand(menu, "Neuer &Host...", NULL, this, ID_NEWHOST);
				new FXMenuCommand(menu, "Neuer A&lias...", NULL, this, ID_NEWCNAME);
				new FXMenuCommand(menu, "Neuer &Mail-Exchanger...", NULL, this, ID_NEWMX);
			}
			new FXMenuCommand(menu, "Neue D&omäne...", NULL, this, ID_NEWDOMAIN);
			new FXMenuCommand(menu, "Neue &Delegierung...", NULL, this, ID_NEWDELEGATION);
			new FXMenuCommand(menu, "Andere neue &Einträge...", NULL, this, ID_NEWOTHER);
		}
		if (subdomain) {
			if (z.editable()) new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETEDOMAIN);
			return;
		}
		new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETEZONE);
		new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_ZONEPROPS);
	}
}

long DnsManager::onTreeRightClick(FXObject*, FXSelector, void* ptr) { return console->treeRightClick(ptr); }

long DnsManager::onNewZone(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte",
			"Ohne Root-Rechte kann keine neue Zone angelegt werden.\n"
			"Starte den DNS-Manager neu und gib dein Passwort ein.");
		return 1;
	}

	NewZoneWizardDialog dlg(this, tree->getCurrentItem() == revItem, isDc, server().realm());
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	const std::string name = S(dlg.getZoneName());
	if (name.empty()) return 1;
	for (auto& z : zones)
		if (!demoData && comparecase(F(z.name), F(name)) == 0) {
			ice2kui::error(this, MBOX_OK, "Zone existiert bereits", "Die Zone \"%s\" ist schon vorhanden.", name.c_str());
			return 1;
		}

	// AD-integriert: in die Samba-Datenbank. Alles andere liegt in BIND --
	// im Windows-2000-kompatiblen Modus reicht Sambas DNS-Server Anfragen
	// für fremde Zonen dorthin weiter.
	std::string err;
	getApp()->beginWaitCursor();
	bool ok = dlg.isAd()        ? server().createAd(name, dlg.scope(), err)
	        : dlg.isSecondary() ? server().createSecondary(name, dlg.getMasters(), err)
	        : dlg.isStub()      ? server().createStub(name, dlg.getMasters(), err)
	                            : server().createPrimary(name, fullHostName(), err);
	getApp()->endWaitCursor();
	if (!ok) {
		ice2kui::error(this, MBOX_OK, "Neue Zone", "Die Zone konnte nicht angelegt werden:\n\n%s", err.c_str());
		return 1;
	}
	onRefresh(NULL, 0, NULL);
	statuslbl->setText("Zone " + F(name) + " angelegt.");
	return 1;
}

// Darf man in dieser Zone Einträge anlegen? Meldet sonst, warum nicht.
bool DnsManager::canEdit(int zoneIdx, const char* what) {
	if (zoneIdx < 0 || zoneIdx >= (int)zones.size()) return false;
	if (demoData) {
		ice2kui::error(this, MBOX_OK, "Keine Zonendatei",
			"Das sind nur Beispieldaten, die im Speicher angezeigt werden -- es wurde\n"
			"keine Zone gefunden. Legen Sie über \"Neue Zone...\" eine Zone an.");
		return false;
	}
	if (!zones[zoneIdx].editable()) {
		ice2kui::error(this, MBOX_OK, "DNS", "Die Zone \"%s\" ist eine Kopie und lässt sich nur auf dem Masterserver ändern.", zones[zoneIdx].name.c_str());
		return false;
	}
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann kein %s angelegt werden.", what);
		return false;
	}
	return true;
}

// --- Servereigenschaften: Weiterleitungen, bedingte Weiterleitungen ------
long DnsManager::onServerProperties(FXObject*, FXSelector, void*) {
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte lassen sich die Servereigenschaften nicht bearbeiten.");
		return 1;
	}
	const dns::Forwarders oldF = server().forwarders();
	const std::vector<dns::Zone> oldC = server().conditionalForwarders();
	ServerPropertiesDialog dlg(this, F(hostName()), oldF, oldC);
	while (dlg.execute(PLACEMENT_OWNER)) {
		const dns::Forwarders f = dlg.getForwarders();
		std::string err;
		bool ok = (f.servers == oldF.servers && (f.only == oldF.only || f.servers.empty())) || server().setForwarders(f, err);
		// Bei Windows 2000 gibt es keine bedingten Weiterleitungen im
		// Dialog; vorhandene bleiben unangetastet.
		if (ok && TOOLS >= ice2kedition::Srv03) ok = server().setConditionalForwarders(dlg.getConditional(), err);
		if (ok) { statuslbl->setText("Weiterleitungen gespeichert."); break; }
		ice2kui::error(this, MBOX_OK, "DNS", "Die Weiterleitungen konnten nicht gespeichert werden:\n\n%s", err.c_str());
	}
	return 1;
}

long DnsManager::onFlushCache(FXObject*, FXSelector, void*) {
	std::string err;
	if (server().flushCache(err)) statuslbl->setText("Der Cache wurde gelöscht.");
	else ice2kui::error(this, MBOX_OK, "DNS", "Der Cache konnte nicht gelöscht werden:\n\n%s", err.c_str());
	return 1;
}

long DnsManager::onTransfer(FXObject*, FXSelector, void*) {
	if (contextZoneIdx < 0 || contextZoneIdx >= (int)zones.size()) return 1;
	std::string err;
	if (server().retransfer(zones[contextZoneIdx], err))
		statuslbl->setText("Übertragung angestoßen -- \"Aktualisieren\" zeigt das Ergebnis.");
	else
		ice2kui::error(this, MBOX_OK, "DNS", "Die Übertragung konnte nicht gestartet werden:\n\n%s", err.c_str());
	return 1;
}

long DnsManager::onNewHost(FXObject*, FXSelector, void*) {
	if (!canEdit(contextZoneIdx, "Host")) return 1;

	// Der Dialog bleibt offen und legt bei jedem Klick auf "Host hinzufügen"
	// sofort einen weiteren Host an -- genau wie im Original-Assistenten.
	NewHostDialog dlg(this, this, contextZoneIdx, contextDomain());
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long DnsManager::onNewCname(FXObject*, FXSelector, void*) {
	if (!canEdit(contextZoneIdx, "Alias")) return 1;
	NewAliasDialog dlg(this, this, contextZoneIdx, contextDomain());
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long DnsManager::onNewMx(FXObject*, FXSelector, void*) {
	if (!canEdit(contextZoneIdx, "Mailserver")) return 1;
	NewMxDialog dlg(this, this, contextZoneIdx, contextDomain());
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long DnsManager::onNewPtr(FXObject*, FXSelector, void*) {
	if (!canEdit(contextZoneIdx, "Zeiger")) return 1;
	const dns::Zone& z = zones[contextZoneIdx];
	// Netzwerk-Praefix aus dem Zonennamen ableiten: "c.b.a.in-addr.arpa" -> "a.b.c"
	FXString netPrefix = F(z.name);
	int p = netPrefix.find(".in-addr.arpa");
	if (p >= 0) netPrefix = netPrefix.left(p);
	std::vector<std::string> octs;
	std::istringstream iss(std::string(netPrefix.text()));
	std::string o;
	while (std::getline(iss, o, '.')) octs.push_back(o);
	FXString displayPrefix = netPrefix;
	if (octs.size() == 3) displayPrefix = FXString(octs[2].c_str()) + "." + octs[1].c_str() + "." + octs[0].c_str();

	NewPtrDialog dlg(this, this, contextZoneIdx, F(z.name), displayPrefix);
	dlg.execute(PLACEMENT_OWNER);
	return 1;
}

long DnsManager::onNewOther(FXObject*, FXSelector, void*) {
	if (!canEdit(contextZoneIdx, "Datensatz")) return 1;

	OtherRecordTypeDialog typeDlg(this);
	if (!typeDlg.execute(PLACEMENT_OWNER)) return 1;
	int sel = typeDlg.getSelected();
	FXString zoneName = contextDomain();
	FXString err;

	if (sel == 0) { // Namenserver (NS)
		GenericPropsDialog dlg(this, "Neuer Namenserver", "Neuer Namenserver in Zone: " + zoneName,
			{ "Name (bei Nichtangabe wird übergeordnete Domäne verwendet):", "Nameserver (FQDN):" },
			{ FXString(""), FXString("") });
		if (!dlg.execute(PLACEMENT_OWNER)) return 1;
		FXString name = dlg.getValue(0).trim();
		FXString target = dlg.getValue(1).trim();
		if (target.empty()) { ice2kui::error(this, MBOX_OK, "Fehler", "Bitte einen Nameserver angeben."); return 1; }
		if (target[target.length()-1] != '.') target += ".";
		FXString rname = name.empty() ? FXString("@") : name;
		FXString fullLine = rname + "\tIN\tNS\t" + target;
		if (appendZoneRecord(contextZoneIdx, fullLine, err)) {
			statuslbl->setText("Namenserver " + target + " in Zone " + zoneName + " angelegt.");
			ice2kui::information(this, MBOX_OK, "Neuer Namenserver",
				"Der Namenserverdatensatz für \"%s\" wurde erfolgreich erstellt.", target.text());
		} else ice2kui::error(this, MBOX_OK, "Fehler", "%s", err.text());

	} else if (sel == 1) { // Text (TXT)
		GenericPropsDialog dlg(this, "Neuer Textdatensatz", "Neuer Textdatensatz in Zone: " + zoneName,
			{ "Name (bei Nichtangabe wird übergeordnete Domäne verwendet):", "Text:" },
			{ FXString(""), FXString("") });
		if (!dlg.execute(PLACEMENT_OWNER)) return 1;
		FXString name = dlg.getValue(0).trim();
		FXString text = dlg.getValue(1);
		FXString rname = name.empty() ? FXString("@") : name;
		FXString fullLine = rname + "\tIN\tTXT\t\"" + text + "\"";
		if (appendZoneRecord(contextZoneIdx, fullLine, err)) {
			statuslbl->setText("Textdatensatz in Zone " + zoneName + " angelegt.");
			ice2kui::information(this, MBOX_OK, "Neuer Textdatensatz",
				"Der Textdatensatz für \"%s\" wurde erfolgreich erstellt.", rname.text());
		} else ice2kui::error(this, MBOX_OK, "Fehler", "%s", err.text());

	} else if (sel == 2) { // Dienst (SRV)
		GenericPropsDialog dlg(this, "Neuer Dienstdatensatz", "Neuer Dienstdatensatz in Zone: " + zoneName,
			{ "Dienst (z.B. _sip._tcp):", "Priorität:", "Gewichtung:", "Port:", "Zielhost (FQDN):" },
			{ FXString(""), FXString("0"), FXString("0"), FXString("0"), FXString("") });
		if (!dlg.execute(PLACEMENT_OWNER)) return 1;
		FXString svc = dlg.getValue(0).trim();
		FXString prio = dlg.getValue(1).trim();
		FXString weight = dlg.getValue(2).trim();
		FXString port = dlg.getValue(3).trim();
		FXString target = dlg.getValue(4).trim();
		if (svc.empty() || target.empty()) {
			ice2kui::error(this, MBOX_OK, "Fehler", "Bitte Dienst und Zielhost angeben.");
			return 1;
		}
		if (target[target.length()-1] != '.') target += ".";
		FXString fullLine = svc + "\tIN\tSRV\t" + prio + "\t" + weight + "\t" + port + "\t" + target;
		if (appendZoneRecord(contextZoneIdx, fullLine, err)) {
			statuslbl->setText("Dienstdatensatz " + svc + " in Zone " + zoneName + " angelegt.");
			ice2kui::information(this, MBOX_OK, "Neuer Dienstdatensatz",
				"Der Dienstdatensatz für \"%s\" wurde erfolgreich erstellt.", svc.text());
		} else ice2kui::error(this, MBOX_OK, "Fehler", "%s", err.text());

	} else if (sel == 3) { // IPv6-Host (AAAA)
		GenericPropsDialog dlg(this, "Neuer IPv6-Host", "Neuer IPv6-Host in Zone: " + zoneName,
			{ "Name (bei Nichtangabe wird übergeordnete Domäne verwendet):", "IPv6-Adresse:" },
			{ FXString(""), FXString("::1") });
		if (!dlg.execute(PLACEMENT_OWNER)) return 1;
		FXString name = dlg.getValue(0).trim();
		FXString ip6 = dlg.getValue(1).trim();
		if (ip6.empty()) { ice2kui::error(this, MBOX_OK, "Fehler", "Bitte eine IPv6-Adresse angeben."); return 1; }
		FXString rname = name.empty() ? FXString("@") : name;
		FXString fullLine = rname + "\tIN\tAAAA\t" + ip6;
		if (appendZoneRecord(contextZoneIdx, fullLine, err)) {
			statuslbl->setText("IPv6-Host " + rname + " (" + ip6 + ") in Zone " + zoneName + " angelegt.");
			ice2kui::information(this, MBOX_OK, "Neuer IPv6-Host",
				"Der IPv6-Hostdatensatz für \"%s\" wurde erfolgreich erstellt.", rname.text());
		} else ice2kui::error(this, MBOX_OK, "Fehler", "%s", err.text());
	}
	return 1;
}

long DnsManager::onZoneProperties(FXObject*, FXSelector, void*) {
	if (contextZoneIdx < 0 || contextZoneIdx >= (int)zones.size()) return 1;
	const dns::Zone z = zones[contextZoneIdx];
	dns::Soa soa;
	const bool soaOk = !demoData && server().soa(z, soa);

	FXString networkId = F(z.name);
	std::vector<std::string> octs;
	std::istringstream iss(z.name.substr(0, z.name.find(".in-addr.arpa")));
	std::string o;
	while (std::getline(iss, o, '.')) octs.push_back(o);
	if (z.isReverse && octs.size() == 3) networkId = F(octs[2] + "." + octs[1] + "." + octs[0] + ".0/24");

	ZonePropertiesDialog dlg(this, z, soaOk ? &soa : NULL, networkId);
	while (dlg.execute(PLACEMENT_OWNER)) {
		const std::vector<std::string> m = dlg.getMasters();
		if (z.adIntegrated || z.type == dns::ZoneType::Primary || z.type == dns::ZoneType::Other || m == z.masters) break;
		std::string err;
		if (server().setMasters(z, m, err)) {
			onRefresh(NULL, 0, NULL);
			statuslbl->setText("Masterserver für " + F(z.name) + " gespeichert.");
			break;
		}
		ice2kui::error(this, MBOX_OK, "DNS", "Die Masterserver konnten nicht gespeichert werden:\n\n%s", err.c_str());
	}
	if (dlg.agingWanted) {
		std::string err;
		dns::Aging a;
		if (!server().aging(z, a, err)) { ice2kui::error(this, MBOX_OK, "DNS", "%s", err.c_str()); return 1; }
		AgingDialog ad(this, false, a);
		if (!ad.execute(PLACEMENT_OWNER)) return 1;
		if (!server().setAging(z, ad.result(), err)) { ice2kui::error(this, MBOX_OK, "DNS", "Die Einstellungen konnten nicht gespeichert werden:\n\n%s", err.c_str()); return 1; }
		statuslbl->setText("Alterung für " + F(z.name) + " gespeichert.");
		if (ad.result().on) offerScavenging(this);
	}
	return 1;
}

// Hängt einen Datensatz an und zeigt die Zone neu an.
// Nach einer Änderung: denselben Knoten neu anzeigen und seine Unterordner
// im Baum nachziehen.
// Meldungen nach dem Laden oder Ändern: erst, wenn das Fenster steht
long DnsManager::onNotice(FXObject*, FXSelector, void*) {
	if (!shown()) { getApp()->addTimeout(this, ID_NOTICE, 300); return 1; }
	const std::string n = server().notice;
	server().notice.clear();
	if (!n.empty() && n != lastNotice) ice2kui::error(this, MBOX_OK, "DNS-Manager", "%s", n.c_str());
	lastNotice = n;
	const std::vector<dns::Zone> dead = deadZones;
	deadZones.clear();
	bool gone = false;
	for (auto& z : dead) {
		if (!askedDead.insert(z.name).second) continue;
		if (ice2kui::question(this, MBOX_YES_NO, "DNS-Manager", "Die Dateizone \"%s\" ist wirkungslos: Samba beantwortet diesen Namen selbst, aus der Zone im\nActive Directory. Angezeigt wird deshalb nur noch die Zone im Active Directory.\n\nSoll die Dateizone gelöscht werden?", z.name.c_str()) != MBOX_CLICKED_YES) continue;
		std::string err;
		if (server().deleteZone(z, err)) gone = true; else ice2kui::error(this, MBOX_OK, "DNS-Manager", "Die Dateizone konnte nicht gelöscht werden.\n\n%s", err.c_str());
	}
	if (gone) loadZones();
	return 1;
}

void DnsManager::reloadZoneView(int zoneIdx) {
	getApp()->addChore(this, ID_NOTICE);
	showAdPath(zoneIdx, adPath[zoneIdx]);
	FXTreeItem* cur = tree->getCurrentItem();
	if (!cur || currentZoneIdxFromTree() != zoneIdx) return;
	std::set<std::string> want;
	for (auto& r : zoneRecords[zoneIdx]) if (r.isFolder) want.insert(r.rawName);
	for (FXTreeItem *c = cur->getFirst(), *next; c; c = next) {
		next = c->getNext();
		auto it = adSubItems.find(c);
		if (it == adSubItems.end()) continue;
		if (want.erase(it->second.second)) continue;
		// samt der Einträge für alles darunter
		const std::string gone = it->second.second;
		for (auto s = adSubItems.begin(); s != adSubItems.end(); ) {
			const std::string& p = s->second.second;
			const bool under = s->second.first == zoneIdx && (p == gone || (p.size() > gone.size() && p.compare(p.size() - gone.size() - 1, std::string::npos, "." + gone) == 0));
			if (under) s = adSubItems.erase(s); else ++s;
		}
		tree->removeItem(c);
	}
	for (auto& r : zoneRecords[zoneIdx]) if (r.isFolder && want.count(r.rawName)) {
		FXTreeItem* child = tree->appendItem(cur, F(r.name), icoFolder, icoFolder);
		adSubItems[child] = { zoneIdx, r.rawName };
	}
}

bool DnsManager::appendZoneRecord(int zoneIdx, const FXString& fullLine, FXString& errorMsg) {
	if (zoneIdx < 0 || zoneIdx >= (int)zones.size()) { errorMsg = "Ungültige Zone."; return false; }
	std::string err;
	// in der gerade gewählten Unterdomäne
	if (!server().addRecord(zones[zoneIdx], adPath[zoneIdx], S(fullLine), err)) { errorMsg = F(err); return false; }
	reloadZoneView(zoneIdx);
	return true;
}

// Zeiger auf fqdn von oldIp nach newIp umziehen (oldIp leer = nur anlegen).
// Ohne passende /24-Reverse-Zone passiert nichts -- wie im Original.
bool DnsManager::setPtr(const std::string& oldIp, const std::string& newIp, const std::string& fqdn, std::string& err) {
	std::string last;
	const std::string target = fqdn + ".";
	const std::vector<dns::Zone> all = zones;
	if (!oldIp.empty()) {
		const std::string rev = dns::reverseZoneFor(oldIp, last);
		for (auto& z : all)
			if (z.name == rev && z.editable())
				for (auto& r : server().records(z))
					if (r.rawType == "PTR" && r.rawName == last && comparecase(F(r.rawData + (!r.rawData.empty() && r.rawData.back() == '.' ? "" : ".")), F(target)) == 0 && !server().deleteRecord(z, r, err)) return false;
	}
	const std::string rev = dns::reverseZoneFor(newIp, last);
	for (auto& z : all)
		if (!rev.empty() && z.name == rev && z.editable())
			return server().addRecord(z, "", last + "\tIN\tPTR\t" + target, err);
	return true;
}

// Legt einen A-Record an, ergaenzt best-effort einen PTR-Eintrag.
// Wird von NewHostDialog::onAddHost aufgerufen (siehe unten).
bool DnsManager::createHostRecord(int zoneIdx, const FXString& host, const FXString& ip, bool wantPtr, FXString& errorMsg) {
	if (zoneIdx < 0 || zoneIdx >= (int)zones.size()) { errorMsg = "Ungültige Zone."; return false; }
	FXString zoneName = F(zones[zoneIdx].name);

	const std::string& path = adPath[zoneIdx];
	const std::string fqdn = (host == "@" ? "" : S(host) + ".") + (path.empty() ? "" : path + ".") + S(zoneName);
	FXString fullLine = host + "\tIN\tA\t" + ip;
	if (!appendZoneRecord(zoneIdx, fullLine, errorMsg)) return false;

	std::string err;
	if (wantPtr && !setPtr("", S(ip), fqdn, err)) {
		errorMsg = "Der Host wurde angelegt, der PTR-Eintrag nicht:\n\n" + F(err);
		return false;
	}

	statuslbl->setText("Host " + host + " (" + ip + ") in Zone " + zoneName + " angelegt.");
	return true;
}

// Legt einen CNAME-Alias an. Aufgerufen von NewAliasDialog::onAddAlias.
bool DnsManager::createCnameRecord(int zoneIdx, const FXString& alias, const FXString& target, FXString& errorMsg) {
	if (zoneIdx < 0 || zoneIdx >= (int)zones.size()) { errorMsg = "Ungültige Zone."; return false; }
	FXString zoneName = F(zones[zoneIdx].name);

	FXString aliasName = alias.empty() ? FXString("@") : alias;
	FXString targetFqdn = target;
	if (!targetFqdn.empty() && targetFqdn[targetFqdn.length()-1] != '.') targetFqdn += ".";
	if (targetFqdn.empty()) { errorMsg = "Bitte einen Zielhost angeben."; return false; }

	FXString fullLine = aliasName + "\tIN\tCNAME\t" + targetFqdn;
	if (!appendZoneRecord(zoneIdx, fullLine, errorMsg)) return false;

	statuslbl->setText("Alias " + aliasName + " -> " + targetFqdn + " in Zone " + zoneName + " angelegt.");
	return true;
}

// Legt einen MX-Eintrag an. Aufgerufen von NewMxDialog::onAddMx.
bool DnsManager::createMxRecord(int zoneIdx, const FXString& name, const FXString& target, int priority, FXString& errorMsg) {
	if (zoneIdx < 0 || zoneIdx >= (int)zones.size()) { errorMsg = "Ungültige Zone."; return false; }
	FXString zoneName = F(zones[zoneIdx].name);

	FXString rname = name.empty() ? FXString("@") : name;
	FXString targetFqdn = target;
	if (!targetFqdn.empty() && targetFqdn[targetFqdn.length()-1] != '.') targetFqdn += ".";
	if (targetFqdn.empty()) { errorMsg = "Bitte einen Mailserver angeben."; return false; }

	FXString fullLine = rname + "\tIN\tMX\t" + FXString(std::to_string(priority).c_str()) + "\t" + targetFqdn;
	if (!appendZoneRecord(zoneIdx, fullLine, errorMsg)) return false;

	statuslbl->setText("Mailserver " + targetFqdn + " (Priorität " + FXString(std::to_string(priority).c_str()) + ") in Zone " + zoneName + " angelegt.");
	return true;
}

// Legt einen PTR-Zeiger in einer Reverse-Zone an. Aufgerufen von
// NewPtrDialog::onAddPtr.
bool DnsManager::createPtrRecord(int zoneIdx, const FXString& lastOctet, const FXString& hostFqdn, FXString& errorMsg) {
	if (zoneIdx < 0 || zoneIdx >= (int)zones.size()) { errorMsg = "Ungültige Zone."; return false; }
	FXString zoneName = F(zones[zoneIdx].name);

	if (lastOctet.empty()) { errorMsg = "Bitte die Host-IP-Nummer angeben."; return false; }
	FXString targetFqdn = hostFqdn;
	if (!targetFqdn.empty() && targetFqdn[targetFqdn.length()-1] != '.') targetFqdn += ".";
	if (targetFqdn.empty()) { errorMsg = "Bitte einen Hostnamen angeben."; return false; }

	FXString fullLine = lastOctet + "\tIN\tPTR\t" + targetFqdn;
	if (!appendZoneRecord(zoneIdx, fullLine, errorMsg)) return false;

	statuslbl->setText("Zeiger " + lastOctet + " -> " + targetFqdn + " in Zone " + zoneName + " angelegt.");
	return true;
}

// Die folgenden Handler muessen nach der vollstaendigen
// DnsManager-Definition stehen, da sie auf deren Methoden zugreifen
// (die Dialoge kennen DnsManager bis hierher nur als Vorwaertsdeklaration).

long NewHostDialog::onAddHost(FXObject*, FXSelector, void*) {
	FXString host = hostField->getText().trim();
	FXString ip = ip1->getText() + "." + ip2->getText() + "." + ip3->getText() + "." + ip4->getText();
	if (host.empty()) host = "@";   // der übergeordnete Domänenname
	FXString errorMsg;
	if (mgr->createHostRecord(zoneIdx, host, ip, ptrCheck->getCheck(), errorMsg)) {
		ice2kui::information(this, MBOX_OK, "Neuer Host",
			"Der Hostdatensatz für \"%s\" wurde erfolgreich erstellt.", host.text());
		resetFields();
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

long NewAliasDialog::onAddAlias(FXObject*, FXSelector, void*) {
	FXString alias = aliasField->getText().trim();
	FXString target = targetField->getText().trim();
	if (target.empty()) {
		ice2kui::error(this, MBOX_OK, "Zielhost fehlt", "Bitte einen Zielhost (FQDN) eingeben.");
		return 1;
	}
	FXString errorMsg;
	if (mgr->createCnameRecord(zoneIdx, alias, target, errorMsg)) {
		ice2kui::information(this, MBOX_OK, "Neuer Alias",
			"Der Aliasdatensatz für \"%s\" wurde erfolgreich erstellt.", alias.empty() ? "@" : alias.text());
		resetFields();
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

long NewMxDialog::onAddMx(FXObject*, FXSelector, void*) {
	FXString name = nameField->getText().trim();
	FXString target = targetField->getText().trim();
	int prio = atoi(prioField->getText().text());
	if (target.empty()) {
		ice2kui::error(this, MBOX_OK, "Mailserver fehlt", "Bitte einen Mailserver (FQDN) eingeben.");
		return 1;
	}
	FXString errorMsg;
	if (mgr->createMxRecord(zoneIdx, name, target, prio, errorMsg)) {
		ice2kui::information(this, MBOX_OK, "Neuer Mailserver",
			"Der Mailserverdatensatz für \"%s\" wurde erfolgreich erstellt.", target.text());
		resetFields();
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

long NewPtrDialog::onAddPtr(FXObject*, FXSelector, void*) {
	FXString lastOctet = lastOctetField->getText().trim();
	FXString host = hostField->getText().trim();
	if (lastOctet.empty()) {
		ice2kui::error(this, MBOX_OK, "IP-Nummer fehlt", "Bitte die Host-IP-Nummer eingeben.");
		return 1;
	}
	if (host.empty()) {
		ice2kui::error(this, MBOX_OK, "Hostname fehlt", "Bitte einen Hostnamen (FQDN) eingeben.");
		return 1;
	}
	FXString errorMsg;
	if (mgr->createPtrRecord(zoneIdx, lastOctet, host, errorMsg)) {
		ice2kui::information(this, MBOX_OK, "Neuer Zeiger",
			"Der Zeigerdatensatz für \"%s\" wurde erfolgreich erstellt.", lastOctet.text());
		resetFields();
	} else {
		ice2kui::error(this, MBOX_OK, "Fehler", "%s", errorMsg.text());
	}
	return 1;
}

int DnsManager::currentZoneIdxFromTree() {
	FXTreeItem* curZone = tree->getCurrentItem();
	for (size_t i = 0; i < zoneItems.size(); ++i) if (zoneItems[i] == curZone) return (int)i;
	auto sub = adSubItems.find(curZone);
	if (sub != adSubItems.end()) return sub->second.first;
	return -1;
}

void DnsManager::openHostProperties(int zoneIdx, int recIdx) {
	if (zoneIdx < 0 || zoneIdx >= (int)zoneRecords.size()) return;
	if (recIdx < 0 || recIdx >= (int)zoneRecords[zoneIdx].size()) return;
	const dns::Record rec = zoneRecords[zoneIdx][recIdx];
	if (rec.rawType == "SOA" || rec.isFolder) return; // SOA nicht editierbar in diesem Prototyp
	if (!demoData && !zones[zoneIdx].editable()) {
		statuslbl->setText("Kopie einer fremden Zone -- Einträge lassen sich nur auf dem Masterserver ändern.");
		return;
	}
	struct { FXString type, data, rawName; } rr = { F(rec.type), F(rec.data), F(rec.rawName) };

	FXString zoneName = F(zones[zoneIdx].name);
	FXString hostDisplay = (rr.rawName == "@") ? zoneName : rr.rawName;

	if (rr.type == "Host") {
		HostPropertiesDialog dlg(this, zoneName, hostDisplay, rr.data);
		if (!dlg.execute(PLACEMENT_OWNER)) return;
		FXString newIp = dlg.getNewIp(), err;
		if (newIp == rr.data || demoData) return;
		if (!dns::validAddress(S(newIp))) {
			ice2kui::error(this, MBOX_OK, "DNS", "\"%s\" ist keine gültige IP-Adresse.", newIp.text());
			return;
		}
		if (modifyRecord(zoneIdx, rec, rr.rawName + "\tIN\tA\t" + newIp, err)) {
			std::string perr;
			if (dlg.updatePtr() && !setPtr(rec.rawData, S(newIp), rec.rawName == "@" ? S(zoneName) : rec.rawName + "." + S(zoneName), perr))
				ice2kui::error(this, MBOX_OK, "DNS", "Der Host wurde geändert, der PTR-Eintrag nicht:\n\n%s", perr.c_str());
			statuslbl->setText("Host " + hostDisplay + " aktualisiert auf " + newIp);
		}
		return;
	}

	const FXString typeKeyword = F(rec.rawType);
	if (rec.type == rec.rawType) return; // Typ ohne eigenen Dialog

	FXString info = "Eigenschaften von " + hostDisplay + " (" + rr.type + ") in Zone " + zoneName;

	if (rr.type == "Mailaustausch") {
		// rr.data hat die Form "[prio] ziel" -- fuer die Bearbeitung auftrennen
		FXString d = rr.data;
		int lb = d.find('['), rb = d.find(']');
		FXString prio = (lb >= 0 && rb > lb) ? d.mid(lb+1, rb-lb-1) : FXString("10");
		FXString target = (rb >= 0) ? d.mid(rb+1, d.length()-rb-1).trim() : d;

		GenericPropsDialog dlg(this, "Eigenschaften von " + hostDisplay, info,
			{ "Priorität:", "Zielhost (FQDN):" }, { prio, target });
		if (!dlg.execute(PLACEMENT_OWNER)) return;
		FXString newTarget = dlg.getValue(1).trim();
		if (!newTarget.empty() && newTarget[newTarget.length()-1] != '.') newTarget += ".";
		FXString fullLine = rr.rawName + "\tIN\tMX\t" + dlg.getValue(0).trim() + "\t" + newTarget;
		FXString err;
		if (modifyRecord(zoneIdx, rec, fullLine, err)) {
			showZoneRecords(zoneIdx);
			statuslbl->setText("Mailserver für " + hostDisplay + " aktualisiert.");
		} else statuslbl->setText(err);

	} else if (rr.type == "Dienst") {
		// rr.data hat die Form "[prio][weight][port] ziel"
		FXString d = rr.data;
		std::vector<FXString> nums;
		int pos = 0;
		while (true) {
			int lb = d.find('[', pos), rb = d.find(']', pos);
			if (lb < 0 || rb < 0) break;
			nums.push_back(d.mid(lb+1, rb-lb-1));
			pos = rb + 1;
		}
		FXString target = (pos < (int)d.length()) ? d.mid(pos, d.length()-pos).trim() : FXString("");
		FXString prio = nums.size() > 0 ? nums[0] : FXString("0");
		FXString weight = nums.size() > 1 ? nums[1] : FXString("0");
		FXString port = nums.size() > 2 ? nums[2] : FXString("0");

		GenericPropsDialog dlg(this, "Eigenschaften von " + hostDisplay, info,
			{ "Priorität:", "Gewichtung:", "Port:", "Zielhost (FQDN):" }, { prio, weight, port, target });
		if (!dlg.execute(PLACEMENT_OWNER)) return;
		FXString newTarget = dlg.getValue(3).trim();
		if (!newTarget.empty() && newTarget[newTarget.length()-1] != '.') newTarget += ".";
		FXString fullLine = rr.rawName + "\tIN\tSRV\t" + dlg.getValue(0).trim() + "\t" + dlg.getValue(1).trim() + "\t" + dlg.getValue(2).trim() + "\t" + newTarget;
		FXString err;
		if (modifyRecord(zoneIdx, rec, fullLine, err)) {
			showZoneRecords(zoneIdx);
			statuslbl->setText("Dienstdatensatz für " + hostDisplay + " aktualisiert.");
		} else statuslbl->setText(err);

	} else {
		// Alias/Zeiger/Namenserver/IPv6-Host: ein Datenfeld; Text: Freitext
		FXString label = "Wert:";
		if (rr.type == "Alias" || rr.type == "Zeiger") label = "Zielhost (FQDN):";
		else if (rr.type == "Namenserver") label = "Nameserver (FQDN):";
		else if (rr.type == "IPv6-Host") label = "IPv6-Adresse:";
		else if (rr.type == "Text") label = "Text:";

		GenericPropsDialog dlg(this, "Eigenschaften von " + hostDisplay, info, { label }, { rr.data });
		if (!dlg.execute(PLACEMENT_OWNER)) return;
		FXString newVal = dlg.getValue(0).trim();

		FXString fullLine;
		if (rr.type == "Text") {
			fullLine = rr.rawName + "\tIN\tTXT\t\"" + dlg.getValue(0) + "\"";
		} else {
			// Eine IPv6-Adresse bekommt keinen Schlusspunkt.
			if (rr.type != "IPv6-Host" && !newVal.empty() && newVal[newVal.length()-1] != '.') newVal += ".";
			fullLine = rr.rawName + "\tIN\t" + typeKeyword + "\t" + newVal;
		}
		FXString err;
		if (modifyRecord(zoneIdx, rec, fullLine, err)) {
			showZoneRecords(zoneIdx);
			statuslbl->setText(rr.type + "-Eintrag für " + hostDisplay + " aktualisiert.");
		} else statuslbl->setText(err);
	}
}

// Ersetzt genau diesen Datensatz und zeigt die Zone neu an.
bool DnsManager::modifyRecord(int zoneIdx, const dns::Record& old, const FXString& newFullLine, FXString& errorMsg) {
	std::string err;
	if (demoData) { errorMsg = "Beispieldaten lassen sich nicht ändern."; return false; }
	if (!server().modifyRecord(zones[zoneIdx], old, S(newFullLine), err)) {
		errorMsg = F(err);
		ice2kui::error(this, MBOX_OK, "DNS", "Der Eintrag konnte nicht geändert werden:\n\n%s", err.c_str());
		return false;
	}
	reloadZoneView(zoneIdx);
	return true;
}

long DnsManager::onListDouble(FXObject*, FXSelector, void*) {
	int zoneIdx = currentZoneIdxFromTree();
	int sel = list->currentRow();
	if (zoneIdx < 0) {   // Zonenliste: die Zone im Baum öffnen
		console->openChild(list->rowText(sel).section('\t', 0));
		return 1;
	}
	if (sel >= 0 && sel < (int)zoneRecords[zoneIdx].size() && zoneRecords[zoneIdx][sel].isFolder) {
		// Wie im Original: Doppelklick auf einen Ordner öffnet ihn im Baum.
		std::string target = zoneRecords[zoneIdx][sel].rawName;
		FXTreeItem* cur = tree->getCurrentItem();
		if (cur) {
			addAdSubItems(cur, zoneIdx);
			tree->expandTree(cur);
			for (FXTreeItem* c = cur->getFirst(); c; c = c->getNext()) {
				auto sub = adSubItems.find(c);
				if (sub != adSubItems.end() && sub->second.second == target) {
					tree->setCurrentItem(c, TRUE);
					tree->selectItem(c);
					tree->makeItemVisible(c);
					break;
				}
			}
		}
		return 1;
	}
	openHostProperties(zoneIdx, sel);
	return 1;
}

long DnsManager::onProperties(FXObject*, FXSelector, void*) {
	int zoneIdx = currentZoneIdxFromTree();
	if (zoneIdx < 0) return 1;
	openHostProperties(zoneIdx, list->currentRow());
	return 1;
}

void DnsManager::listMenu(FXMenuPane* menu) {
	const int zoneIdx = currentZoneIdxFromTree(), idx = list->currentRow();
	if (zoneIdx < 0 || idx < 0 || idx >= (int)zoneRecords[zoneIdx].size()) return;
	const dns::Record& rr = zoneRecords[zoneIdx][idx];
	if (!zones[zoneIdx].editable() && !demoData) return;
	if (rr.isFolder) { new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETEDOMAIN); return; }
	if (rr.rawType == "SOA") return;
	new FXMenuCommand(menu, "&Löschen", NULL, this, ID_DELETERECORD);
	new FXMenuCommand(menu, "&Eigenschaften", NULL, this, ID_PROPERTIES);
}

long DnsManager::onListRightClick(FXObject*, FXSelector, void* ptr) { return console->listRightClick(ptr); }

long DnsManager::onDeleteRecord(FXObject*, FXSelector, void*) {
	int zoneIdx = currentZoneIdxFromTree();
	if (zoneIdx < 0 || demoData) return 1;
	int sel = list->currentRow();
	if (sel < 0 || sel >= (int)zoneRecords[zoneIdx].size()) return 1;

	const dns::Record rr = zoneRecords[zoneIdx][sel];
	const dns::Zone z = zones[zoneIdx];
	if (rr.rawType == "SOA" || !z.editable()) return 1;
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts gelöscht werden.");
		return 1;
	}
	if (rr.isFolder) return onDeleteDomain(NULL, 0, NULL);
	if (ice2kui::question(this, MBOX_YES_NO, "Löschen bestätigen", "%s-Eintrag \"%s\" (%s) wirklich löschen?",
	        rr.type.c_str(), rr.rawName.c_str(), rr.data.c_str()) != MBOX_CLICKED_YES) return 1;
	std::string err;
	if (!server().deleteRecord(z, rr, err)) {
		ice2kui::error(this, MBOX_OK, "DNS", "Der Eintrag konnte nicht gelöscht werden:\n\n%s", err.c_str());
		return 1;
	}
	reloadZoneView(zoneIdx);
	statuslbl->setText(F(rr.type) + "-Eintrag \"" + F(rr.rawName) + "\" gelöscht.");
	return 1;
}

// "Neue Domäne..." (Dialog 218). Ein leerer Ordner steht nirgends in der
// Zone; gespeichert wird er mit dem ersten Eintrag.
long DnsManager::onNewDomain(FXObject*, FXSelector, void*) {
	if (!canEdit(contextZoneIdx, "Domäne")) return 1;
	const int zi = contextZoneIdx;
	const std::string path = contextPath();
	GenericPropsDialog dlg(this, "Neue Domäne", "", { zones[zi].isReverse ? "Geben Sie das nächste Oktett in die Adresse ein:" : "Geben Sie den neuen Domänennamen ein:" }, { FXString("") });
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	const std::string name = S(dlg.getValue(0).trim());
	if (!dns::validLabel(name) || name == "*") { ice2kui::error(this, MBOX_OK, "DNS", "Der Name ist ungültig."); return 1; }
	newDomains[zones[zi].name].insert(path.empty() ? name : name + "." + path);
	reloadZoneView(zi);
	console->openChild(F(name));
	statuslbl->setText("Die Domäne \"" + F(name) + "\" wird mit ihrem ersten Eintrag gespeichert.");
	return 1;
}

long DnsManager::onNewDelegation(FXObject*, FXSelector, void*) {
	if (!canEdit(contextZoneIdx, "Delegierung")) return 1;
	const int zi = contextZoneIdx;
	const dns::Zone z = zones[zi];
	const std::string path = contextPath();
	DelegationDialog dlg(this, F((path.empty() ? "" : path + ".") + z.name));
	while (dlg.execute(PLACEMENT_OWNER)) {
		std::string err;
		if (server().createDelegation(z, path, dlg.domain(), dlg.servers(), err)) {
			reloadZoneView(zi);
			statuslbl->setText("Die Domäne \"" + F(dlg.domain()) + "\" wurde delegiert.");
			break;
		}
		ice2kui::error(this, MBOX_OK, "DNS", "%s", err.c_str());
	}
	return 1;
}

long DnsManager::onDeleteDomain(FXObject*, FXSelector, void*) {
	int zi = currentZoneIdxFromTree();
	if (zi < 0 || demoData) return 1;
	std::string path = adPath[zi];
	const bool fromList = console->listSide();
	if (fromList) {
		const int row = list->currentRow();
		if (row < 0 || row >= (int)zoneRecords[zi].size() || !zoneRecords[zi][row].isFolder) return 1;
		path = zoneRecords[zi][row].rawName;
	}
	if (path.empty()) return 1;
	const dns::Zone z = zones[zi];
	if (!g_haveRoot) { ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann nichts gelöscht werden."); return 1; }
	// Diese Einträge braucht Active Directory; ohne sie findet niemand mehr
	// den Domänencontroller.
	const std::string& realm = server().realm();
	const std::string last = path.substr(path.rfind('.') == std::string::npos ? 0 : path.rfind('.') + 1);
	const bool adZone = !realm.empty() && (comparecase(F(z.name), F(realm)) == 0 || comparecase(F(z.name), F("_msdcs." + realm)) == 0);
	if (adZone && (z.name.compare(0, 7, "_msdcs.") == 0 || last[0] == '_' || last == "DomainDnsZones" || last == "ForestDnsZones")) {
		ice2kui::error(this, MBOX_OK, "DNS", "Die Domäne \"%s\" gehört zu Active Directory und wird für die Anmeldung benötigt.\nSie lässt sich nicht löschen.", path.c_str());
		return 1;
	}
	if (ice2kui::question(this, MBOX_YES_NO, "DNS", "Möchten Sie die Domäne \"%s\" mit allen Einträgen darunter wirklich löschen?", path.c_str()) != MBOX_CLICKED_YES) return 1;
	std::string err;
	getApp()->beginWaitCursor();
	const bool ok = server().deleteDomain(z, path, err);
	getApp()->endWaitCursor();
	if (ok) {
		auto& fresh = newDomains[z.name];
		for (auto it = fresh.begin(); it != fresh.end(); )
			if (*it == path || (it->size() > path.size() && it->compare(it->size() - path.size() - 1, std::string::npos, "." + path) == 0)) it = fresh.erase(it);
			else ++it;
	} else ice2kui::error(this, MBOX_OK, "DNS", "Die Domäne konnte nicht vollständig gelöscht werden:\n\n%s", err.c_str());
	if (!fromList) {
		mmc::Console::Path p = console->currentPath();
		p.pop_back();
		console->restore(p);
	}
	reloadZoneView(zi);
	if (ok) statuslbl->setText("Domäne \"" + F(path) + "\" gelöscht.");
	return 1;
}

long DnsManager::onZoneCommand(FXObject*, FXSelector sel, void*) {
	const FXuint id = FXSELID(sel);
	if (id != ID_WRITEALL && (contextZoneIdx < 0 || contextZoneIdx >= (int)zones.size())) return 1;
	std::string err;
	bool ok;
	if (id == ID_RELOADZONE) ok = server().reloadZone(zones[contextZoneIdx], err);
	else ok = server().writeDataFiles(id == ID_WRITEALL ? NULL : &zones[contextZoneIdx], err);
	if (!ok) { ice2kui::error(this, MBOX_OK, "DNS", "Der DNS-Server hat den Befehl nicht ausgeführt:\n\n%s", err.c_str()); return 1; }
	onRefresh(NULL, 0, NULL);
	statuslbl->setText(id == ID_RELOADZONE ? "Die Zone wurde neu geladen." : "Dynamische Änderungen wurden in die Zonendateien geschrieben.");
	return 1;
}

long DnsManager::onAgingAll(FXObject*, FXSelector, void*) {
	std::string err;
	dns::Aging a;
	std::vector<dns::Zone> ad;
	for (auto& z : zones) if (dns::Server::canAge(z)) ad.push_back(z);
	if (ad.empty()) return 1;
	server().aging(ad[0], a, err);
	AgingDialog dlg(this, true, a);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	std::string failed;
	getApp()->beginWaitCursor();
	for (auto& z : ad) if (!server().setAging(z, dlg.result(), err)) failed += z.name + ": " + err + "\n";
	getApp()->endWaitCursor();
	if (!failed.empty()) ice2kui::error(this, MBOX_OK, "DNS", "Für diese Zonen konnten die Einstellungen nicht gespeichert werden:\n\n%s", failed.c_str());
	else statuslbl->setText("Alterung für " + F(std::to_string(ad.size())) + " Zone(n) gespeichert.");
	if (dlg.result().on) offerScavenging(this);
	return 1;
}

long DnsManager::onFilter(FXObject*, FXSelector, void*) {
	NameFilterDialog dlg(this);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	g_filter = dlg.result();
	onRefresh(NULL, 0, NULL);
	if (g_filter.mode) statuslbl->setText("Filter aktiviert -- nicht alle Einträge werden angezeigt.");
	return 1;
}

long DnsManager::onDeleteZone(FXObject*, FXSelector, void*) {
	if (contextZoneIdx < 0 || contextZoneIdx >= (int)zones.size() || demoData) return 1;
	const dns::Zone z = zones[contextZoneIdx];
	if (!g_haveRoot) {
		ice2kui::error(this, MBOX_OK, "Keine Root-Rechte", "Ohne Root-Rechte kann keine Zone gelöscht werden.");
		return 1;
	}
	const std::string& realm = server().realm();
	if (z.adIntegrated && !realm.empty() &&
	    (comparecase(F(z.name), F(realm)) == 0 || comparecase(F(z.name), F("_msdcs." + realm)) == 0)) {
		ice2kui::error(this, MBOX_OK, "Zone löschen",
			"Die Zone \"%s\" gehört zur Domäne und wird für Active Directory benötigt.\n"
			"Sie lässt sich nicht löschen.", z.name.c_str());
		return 1;
	}
	if (ice2kui::question(this, MBOX_YES_NO, "Zone löschen",
	        z.adIntegrated ? "Active Directory-integrierte Zone \"%s\" wirklich löschen?"
	                       : "Zone \"%s\" wirklich löschen? Die Zonendatei wird ebenfalls entfernt.", z.name.c_str()) != MBOX_CLICKED_YES) return 1;
	std::string err;
	const bool ok = server().deleteZone(z, err);
	onRefresh(NULL, 0, NULL);
	if (ok) statuslbl->setText("Zone " + F(z.name) + " gelöscht.");
	else ice2kui::error(this, MBOX_OK, "Zone löschen", "Die Zone konnte nicht gelöscht werden:\n\n%s", err.c_str());
	return 1;
}

long DnsManager::onRefresh(FXObject*, FXSelector, void*) {
	mmc::Console::Path path = console->currentPath();
	list->clearItems();
	loadZones();
	console->restore(path);
	statuslbl->setText("Aktualisiert.");
	// "Aktualisieren" fragt erneut nach, falls BIND/Samba fehlt oder steht.
	serviceErrorShown = false;
	checkService();
	return 1;
}

long DnsManager::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Über DNS",
		"DNS-Manager für ice2k\n\n"
		"Ein Nachbau des DNS-Manager-Snapins von Windows Server.\n"
		"Funktionsumfang: %s\n\n"
		"Verwaltet BIND9 (/etc/bind) und die Active Directory-Zonen von Samba.", ice2kedition::name(TOOLS));
	return 1;
}

// Prueft, ob BIND laeuft: "rndc status" spricht mit dem Dienst selbst.
// Ohne den Dienst zeigt dnsmgr nur den Inhalt der Zonendateien -- das kann
// vom laufenden Zustand abweichen, und "rndc reload" erreicht niemanden.
bool DnsManager::checkService() {
	// Gefragt ("installieren?"/"starten?") wird einmal pro Sitzung;
	// "Aktualisieren" setzt das zurueck.
	bool ask = !serviceErrorShown && shown();
	auto status = [this](const char* t) { statuslbl->setText(t); };

	// Im Windows-2000-kompatiblen Modus beantwortet Sambas eigener
	// DNS-Server die AD-Zonen; BIND läuft dort nur für die Dateizonen und die
	// Weiterleitung. Im modernen Modus (DLZ) und ohne Domänencontroller ist
	// BIND der maßgebliche Dienst.
	if (server().isDc()) {
		if (!server().usesDlz()) {
			// Läuft Samba außerhalb von systemd (von Hand gestartet), zählt
			// der Prozess.
			auto sambaRunning = []() {
				svcprobe::UnitState st = svcprobe::unitState(svcprobe::localRunner(), "samba-ad-dc");
				return (st.known && st.running()) || runAsRoot({ FXString("pgrep"), FXString("-x"), FXString("samba") }) == 0;
			};
			bool sambaOk = sambaRunning();
			if (!sambaOk && ask) {
				serviceErrorShown = true;
				svcprompt::Service svc;
				svc.caption = "DNS-Manager";
				svc.what = "Der Domänencontroller (samba-ad-dc)";
				svc.unit = "samba-ad-dc";
				svc.pkgs = { "samba" };
				svc.missingHint = "Ohne ihn werden die AD-Zonen nicht beantwortet.";
				svcprompt::Outcome o = svcprompt::ensure(this, svc, rootRunner(), g_haveRoot, status);
				if (o == svcprompt::Unknown) {
					std::string out;
					runAsRootCaptured({ FXString("systemctl"), FXString("is-active"), FXString("samba-ad-dc") }, out);
					ice2kui::error(this, MBOX_OK, "DNS-Manager", "%s",
						svcprobe::message("Der Domänencontroller (Sambas DNS-Server)", "samba-ad-dc", svcprobe::trimmed(out)).c_str());
				}
				sambaOk = sambaRunning();
			}
			svcprobe::Result b = svcprobe::probe(rootRunner(), { "rndc", "status" }, "server is up");
			if (sambaOk) {
				serviceErrorShown = false;
				if (!b.ok) statuslbl->setText("BIND läuft nicht -- betrifft nur die Dateizonen und die Weiterleitung, nicht die AD-Zonen.");
				return true;
			}
			statuslbl->setText("Der Domänencontroller (samba-ad-dc) läuft nicht -- die AD-Zonen werden nicht beantwortet.");
			return false;
		}
	}

	// BIND: erst die Unit (installiert? läuft?), dann "rndc status" --
	// das spricht mit dem Dienst selbst und deckt auch einen laufenden
	// named ab, den rndc nicht erreicht (Schlüssel, Port).
	svcprompt::Outcome o = svcprompt::Unknown;
	if (ask) {
		serviceErrorShown = true;
		svcprompt::Service svc;
		svc.caption = "DNS-Manager";
		svc.what = "Der DNS-Dienst (BIND)";
		svc.unit = "named";
		svc.pkgs = { "bind9", "bind9-utils" };
		svc.missingHint = "Ohne ihn werden keine Namen aufgelöst; der DNS-Manager kann nur die\n"
		                  "Zonendateien bearbeiten.";
		o = svcprompt::ensure(this, svc, rootRunner(), g_haveRoot, status);
		if (o == svcprompt::Installed || o == svcprompt::InstalledOnly) {
			list->clearItems();
			loadZones();
		}
	}
	svcprobe::Result r = svcprobe::probe(rootRunner(), { "rndc", "status" }, "server is up");
	if (r.ok) {
		serviceErrorShown = false;
		if (o == svcprompt::Started || o == svcprompt::Installed) statuslbl->setText("Der DNS-Dienst läuft.");
		return true;
	}
	svcprobe::UnitState st = svcprobe::unitState(svcprobe::localRunner(), "named");
	statuslbl->setText(st.known && !st.installed()
		? "Der DNS-Dienst (BIND) ist nicht installiert -- Änderungen werden nicht wirksam."
		: "Der DNS-Dienst ist nicht erreichbar -- Änderungen werden nicht wirksam.");
	// Die Unit läuft (oder ist nicht befragbar), rndc erreicht sie aber
	// nicht -- dann die bisherige Meldung mit der Ausgabe von rndc.
	if (ask && (o == svcprompt::Unknown || o == svcprompt::Running || o == svcprompt::Started || o == svcprompt::Installed))
		ice2kui::error(this, MBOX_OK, "DNS-Manager", "%s", svcprobe::message("Der DNS-Dienst (BIND)", "named", r.detail).c_str());
	return false;
}

long DnsManager::onServiceCheck(FXObject*, FXSelector, void*) {
	checkService();
	return 1;
}

void DnsManager::create() {
	FXMainWindow::create();
	show(PLACEMENT_SCREEN);
	getApp()->addTimeout(this, ID_SERVICECHECK, 300);
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp application("DnsMgr", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	app = &application;
	application.init(argc, argv);

	// Root-Rechte anfragen, BEVOR das Hauptfenster aufgebaut wird -- exakt
	// wie sysdm/timedate im ice2k-Repo: i2ksudo zeigt die GUI-Passwortabfrage
	// im Win2k-Stil. Dank sudo-Timestamp-Caching muss man das i.d.R. nur
	// einmal pro Sitzung eingeben; alle folgenden runAsRoot()-Aufrufe
	// (Zonen/Hosts anlegen, IPs aendern, rndc reload) fragen dann nicht mehr.
	g_haveRoot = (runAsRoot({ FXString("true") }) == 0);

	if (g_haveRoot && runAsRoot({"test","-e","/var/lib/samba/private/sam.ldb"})==0) {
		std::string raw;
		int rc=runAsRootCaptured({"timeout","30","/usr/bin/python3","-I","-c",ice2kdc::probe},raw);
		if (ice2kdc::parse(rc,raw)!=ice2kdc::Writable) {
			FXMainWindow shell(&application,"Active Directory",nullptr,nullptr,DECOR_ALL,0,0,1,1);
			application.create();
			ice2kui::error(&shell,MBOX_OK,"Active Directory","RODC oder unklarer DC-Typ. Diese Verwaltung nur auf einem schreibbaren DC verwenden.");
			return 1;
		}
	}
	DnsManager* win = new DnsManager(&application);
	application.create();
	win->show(PLACEMENT_SCREEN);

	if (!g_haveRoot) {
		ice2kui::warning(win, MBOX_OK, "Keine Root-Rechte",
			"Es wurden keine Root-Rechte erlangt.\n\n"
			"Der DNS-Manager kann bestehende Zonen weiterhin anzeigen, aber keine\n"
			"neuen Zonen/Hosts anlegen, keine Einträge ändern und keine Demo-Zone\n"
			"nach /etc/bind/ schreiben.");
	}

	return application.run();
}
