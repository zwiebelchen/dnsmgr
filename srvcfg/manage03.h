// manage03.h -- "Serververwaltung" und "Serverkonfigurations-Assistent"
// von Windows Server 2003, aus srvcfg.cpp eingebunden, wenn der
// Versionsschalter auf 2003 oder später steht.
//
// Layout und die sichtbaren Texte nach Bildschirmfotos eines deutschen
// Windows Server 2003 R2. Die Beschreibungen der einzelnen Funktionen
// (außer "Domänencontroller") sind eigene Texte, ebenso alle Symbole.
#pragma once
#include "../common/ui/wizard03.h"
#include "../common/edition/edition.h"
#include <sstream>

// ---------------------------------------------------------------------
// Serverfunktionen, Reihenfolge wie im Original
// ---------------------------------------------------------------------
struct Role {
	const char* name;
	const char* shortName;                 // Überschrift in der Serververwaltung
	const char* description;
	bool (*configured)(const ServerFacts&);
	const char* program;                   // richtet ein und verwaltet; NULL = gibt es hier nicht
	const char* summary;                   // Zeile auf "Zusammenfassung der Auswahl"
	const char* manage;                    // Verweis in der Serververwaltung
	const char* second;                    // weitere Programme, "Text|Programm;Text|Programm"
};

static const Role ROLES[] = {
	{ "Dateiserver", "Dateiserver",
	  "Dateiserver stellen freigegebene\nOrdner bereit und verwalten den\nZugriff darauf (Samba).",
	  [](const ServerFacts& f) { return f.smb; }, "compmgmt",
	  "Die Computerverwaltung öffnen, um Ordner freizugeben", "Diesen Dateiserver verwalten", "Verteiltes Dateisystem (DFS)|dfs;Ressourcen-Manager für Dateiserver|fsrm" },
	{ "SharePoint Services", "SharePoint Services",
	  "SharePoint hat unter Linux kein\nGegenstück und lässt sich hier nicht\nhinzufügen.",
	  [](const ServerFacts&) { return false; }, NULL, NULL, NULL, NULL },
	{ "Druckserver", "Druckserver",
	  "Druckserver stellen Drucker im\nNetzwerk bereit (CUPS und Samba).",
	  [](const ServerFacts& f) { return f.cups; }, "printmgr",
	  "Die Druckerverwaltung öffnen, um Drucker einzurichten und freizugeben", "Drucker auf diesem Server verwalten", NULL },
	{ "Anwendungsserver (IIS, ASP.NET)", "Anwendungsserver",
	  "Anwendungsserver stellen Webseiten\nund Webanwendungen bereit. Unter\nLinux übernimmt das Apache.",
	  [](const ServerFacts& f) { return f.web; }, "inetmgr",
	  "Den Internetinformationsdienste-Manager öffnen, um Websites einzurichten", "Diesen Anwendungsserver verwalten", NULL },
	{ "Mailserver (POP3, SMTP)", "Mailserver",
	  "Mailserver nehmen E-Mail an, stellen\nsie zu und halten sie für die\nBenutzer bereit (Postfix, Dovecot).",
	  [](const ServerFacts& f) { return f.mail; }, "exsetup",
	  "Den Installations-Assistenten für Mail und Messaging ausführen,\num diesen Computer als Mailserver einzurichten", "Diesen Mailserver verwalten", NULL },
	{ "Terminalserver", "Terminalserver",
	  "Terminalserver lassen Benutzer auf\ndiesem Server arbeiten, als säßen sie\ndavor (xrdp).",
	  [](const ServerFacts& f) { return f.xrdp; }, "termsvc",
	  "Die Terminaldienste (xrdp) auf diesem Computer einrichten", "Terminaldienstekonfiguration öffnen", "Terminaldiensteverwaltung öffnen|tsadmin" },
	{ "RemoteApp-Server", "RemoteApp-Server",
	  "RemoteApp-Server stellen einzelne\nProgramme bereit, die sich wie lokale\nverhalten (weston-rail). Windows\nkannte das erst ab Server 2008.",
	  [](const ServerFacts& f) { return f.rail; }, "remoteapp",
	  "Den RemoteApp-Manager öffnen, um die RemoteApp-Dienste zu installieren und Programme zu veröffentlichen", "RemoteApp-Programme verwalten", "Terminaldiensteverwaltung öffnen|tsadmin" },
	{ "RAS/VPN-Server", "RAS/VPN-Server",
	  "RAS/VPN-Server verbinden entfernte\nBenutzer und Netzwerke mit dem\ninternen Netzwerk.",
	  [](const ServerFacts& f) { return f.rras; }, "rras",
	  "Routing und RAS öffnen, um Routing und VPN einzurichten", "Diesen RAS/VPN-Server verwalten", "Internetauthentifizierungsdienst öffnen (RADIUS)|ias" },
	{ "Domänencontroller (Active Directory)", "Domänencontroller (Active Directory)",
	  "Domänencontroller speichern\nVerzeichnisdaten und verwalten\nBenutzeranmeldeprozesse und\nVerzeichnissuchen.",
	  [](const ServerFacts& f) { return f.isDC; }, "dcpromo",
	  "Den Assistenten zum Installieren von Active Directory ausführen, um diesen Computer als\nDomänencontroller einzurichten", "Benutzer und Computer in Active Directory verwalten", "Domänen und Vertrauensstellungen verwalten|domadmin" },
	{ "DNS-Server", "DNS-Server",
	  "DNS-Server übersetzen DNS-Namen in\nIP-Adressen (BIND).",
	  [](const ServerFacts& f) { return f.dns; }, "dnsmgr",
	  "Den DNS-Server (BIND) installieren und die DNS-Verwaltung öffnen", "Diesen DNS-Server verwalten", NULL },
	{ "DHCP-Server", "DHCP-Server",
	  "DHCP-Server weisen den Computern im\nNetzwerk IP-Adressen zu (Kea).",
	  [](const ServerFacts& f) { return f.dhcp; }, "dhcpmgr",
	  "Den DHCP-Server (Kea) installieren und die DHCP-Verwaltung öffnen", "Diesen DHCP-Server verwalten", NULL },
	{ "Streaming Media-Server", "Streaming Media-Server",
	  "Streaming Media-Server übertragen\nTon und Bild. In diesem Projekt ist\ndafür nichts umgesetzt.",
	  [](const ServerFacts&) { return false; }, NULL, NULL, NULL, NULL },
	{ "WINS-Server", "WINS-Server",
	  "WINS-Server lösen NetBIOS-Namen in\nIP-Adressen auf. Das ist heute nicht\nmehr nötig und hier nicht umgesetzt.",
	  [](const ServerFacts&) { return false; }, NULL, NULL, NULL, NULL },
};
static const int ROLE_COUNT = sizeof(ROLES) / sizeof(ROLES[0]);

// Programm zum Verwalten einer eingerichteten Funktion (dcpromo und exsetup
// richten nur ein).
static std::string manageProgram(const Role& r) {
	const std::string p = r.program ? r.program : "";
	return p == "dcpromo" ? "dsadmin" : p == "exsetup" ? "exadmin" : p;
}

static void programMissing(FXWindow* owner, const std::string& program) {
	ice2kui::error(owner, MBOX_OK, "Serververwaltung",
		"Das Programm \"%s\" wurde nicht gefunden.\n\nInstallieren Sie das Paket ice2k-%s.", program.c_str(), program.c_str());
}

// ---------------------------------------------------------------------
// Serverkonfigurations-Assistent
// ---------------------------------------------------------------------
class ConfigureWizard : public FXDialogBox {
	FXDECLARE(ConfigureWizard)
	enum { P_PREPARE, P_ROLE, P_SUMMARY, P_RUN, P_DONE };
	static const int W = 591;
	int page = P_PREPARE, role = -1;
	bool wasConfigured = false;
	pid_t child = 0;
	ServerFacts facts;
	wiz03::Header* header = NULL;
	FXSwitcher* sw = NULL;
	FXIconList* list = NULL;
	FXLabel *roleTitle = NULL, *roleText = NULL, *doneText = NULL, *runText = NULL;
	wiz03::Link* roleMore = NULL;
	FXText* summary = NULL;
	wiz03::Marquee* bar = NULL;
	FXButton *back = NULL, *next = NULL, *cancel = NULL, *help = NULL;
protected:
	ConfigureWizard() {}
public:
	enum { ID_BACK = FXDialogBox::ID_LAST, ID_NEXT, ID_HELP, ID_ROLE, ID_MORE, ID_SOFTWARE, ID_WAIT, ID_LAST };

	ConfigureWizard(FXWindow* owner, FXIcon* icon)
		: FXDialogBox(owner, "Serverkonfigurations-Assistent", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 0,0,0,0, 0,0) {
		using namespace wiz03;
		FXVerticalFrame* m = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		m->setBackColor(WHITE);
		header = new Header(m, icon, W, 64, 21, 43);
		line(m);
		sw = new FXSwitcher(m, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,W,315, 0,0,0,0);
		FXPacker* p;

		p = newPage();
		text(p, "Vergewissern Sie sich, dass folgende Schritte durchgeführt wurden, bevor Sie den Vorgang fortsetzen.", 42, 11, WHITE);
		const struct { int y; const char* t; } steps[] = {
			{ 31, "Alle Modems und Netzwerkkarten sind installiert." },
			{ 53, "Alle erforderlichen Kabel sind angeschlossen." },
			{ 76, "Die Internetverbindung wurde hergestellt, falls dieser Server für Internetkonnektivität verwendet\nwerden soll." },
			{ 110, "Alle Peripheriegeräte, wie z. B. Drucker und externe Laufwerke, sind eingeschaltet." },
			{ 133, "Die Paketquellen (apt) sind erreichbar, oder die benötigten Pakete sind bereits installiert." } };
		for (auto& s : steps) { text(p, "•", 48, s.y, WHITE); text(p, s.t, 67, s.y, WHITE); }
		text(p, "Klicken Sie auf \"Weiter\", um die Serverfunktionen zu ermitteln.", 42, 169, WHITE);

		p = newPage();
		text(p, "Wählen Sie eine Funktion aus. Sie können noch nicht hinzugefügte Funktionen hinzufügen und Funktionen\nentfernen. Öffnen Sie", 42, 11, WHITE);
		new Link(p, "Dienste", 42 + getApp()->getNormalFont()->getTextWidth("entfernen. Öffnen Sie "), 24, this, ID_SOFTWARE, WHITE, LINK, true);
		text(p, ", wenn die gewünschte Funktion nicht aufgeführt ist.", 42 + getApp()->getNormalFont()->getTextWidth("entfernen. Öffnen Sie Dienste"), 24, WHITE);
		FXPacker* lf = new FXPacker(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_EXPLICIT, 43, 42, 295, 258, 0,0,0,0);
		list = new FXIconList(lf, this, ID_ROLE, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | HSCROLLER_NEVER | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		list->appendHeader("Serverfunktion", NULL, 218);
		list->appendHeader("Konfiguriert", NULL, 73);
		roleTitle = text(p, "", 360, 42, WHITE, wiz03::font(getApp(), 80, true));
		roleText = text(p, "", 360, 79, WHITE);
		roleMore = new Link(p, "", 360, 160, this, ID_MORE, WHITE, LINK, true);

		p = newPage();
		text(p, "Zusammenfassung:", 42, 11, WHITE);
		FXPacker* sf = new FXPacker(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_EXPLICIT, 43, 28, 506, 251, 0,0,0,0);
		summary = new FXText(sf, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 3,3,3,3);
		text(p, "Klicken Sie zum Ändern der Auswahl auf \"Zurück\". Klicken Sie zum Fortsetzen auf \"Weiter\".", 42, 291, WHITE);

		p = newPage();
		runText = text(p, "", 42, 11, WHITE);
		bar = new Marquee(p, 43, 37, 506);

		p = newPage();
		doneText = text(p, "", 42, 11, WHITE);

		line(m);
		FXPacker* f = new FXPacker(m, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,W,46, 0,0,0,0);
		f->setBackColor(WHITE);
		auto btn = [&](const char* t, FXSelector sel, FXObject* tgt, int x, FXuint o = 0) {
			return new FXButton(f, t, NULL, tgt, sel, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_EXPLICIT | o, x, 13, 75, 23, 2,2,1,1);
		};
		back = btn("< &Zurück", ID_BACK, this, 260);
		next = btn("&Weiter >", ID_NEXT, this, 335, BUTTON_DEFAULT | BUTTON_INITIAL);
		cancel = btn("Abbrechen", FXDialogBox::ID_CANCEL, this, 421);
		help = btn("Hilfe", ID_HELP, this, 507);
		go(P_PREPARE);
	}
	virtual ~ConfigureWizard() { getApp()->removeTimeout(this, ID_WAIT); }

	FXPacker* newPage() {
		FXPacker* p = new FXPacker(sw, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		p->setBackColor(wiz03::WHITE);
		return p;
	}
	static void line(FXComposite* p) {
		FXFrame* f = new FXFrame(p, FRAME_NONE | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,1, 0,0,0,0);
		f->setBackColor(FXRGB(128,128,128));
	}

	void fillRoles() {
		facts = collectFacts();
		list->clearItems();
		for (auto& r : ROLES) list->appendItem(FXString(r.name) + "\t" + (r.configured(facts) ? "Ja" : "Nein"));
		list->killSelection();   // wie im Original: nichts vorausgewählt
		role = -1;
		roleTitle->setText("");
		roleText->setText("");
		roleMore->hide();
	}

	void go(int p) {
		page = p;
		sw->setCurrent(p);
		back->enable(); next->enable(); cancel->enable(); help->enable();
		next->setText("&Weiter >");
		switch (p) {
		case P_PREPARE:
			header->set("Vorbereitung", "Führen Sie folgenden Schritte durch, damit der Server erfolgreich konfiguriert wird.");
			back->disable();
			break;
		case P_ROLE:
			header->set("Serverfunktion", "Dieser Server kann zum Ausführen einer oder mehrerer Funktionen eingerichtet werden. Wenn Sie\nmehr als eine Funktion zu diesem Server hinzufügen möchten, können Sie den Assistenten erneut\nausführen.");
			if (!canContinue()) next->disable();
			break;
		case P_SUMMARY:
			header->set("Zusammenfassung der Auswahl", "Bestätigen Sie die ausgewählten Optionen.");
			break;
		case P_RUN:
			header->set("Auswahl wird übernommen", "Die ausgewählte Funktion wird diesem Server hinzugefügt bzw. von ihm entfernt.");
			back->disable(); next->disable(); cancel->disable(); help->disable();
			break;
		case P_DONE:
			next->setText("&Fertig stellen");
			back->disable(); cancel->disable();
			break;
		}
		recalc();
	}

	// Hinzufügen: es muss ein Programm geben. Entfernen kann bisher nur
	// dcpromo.
	bool canContinue() const {
		if (role < 0) return false;
		if (!ROLES[role].program) return false;
		return !ROLES[role].configured(facts) || std::string(ROLES[role].program) == "dcpromo";
	}

	long onRole(FXObject*, FXSelector, void*) {
		role = list->getCurrentItem();
		if (role < 0 || role >= ROLE_COUNT) { role = -1; return 1; }
		const Role& r = ROLES[role];
		const bool have = r.configured(facts);
		std::string t = r.name;                       // Titel zweizeilig umbrechen
		if (t.size() > 26) { size_t s = t.rfind(' '); if (s != std::string::npos) t[s] = '\n'; }
		roleTitle->setText(t.c_str());
		FXString d = r.description;
		if (have && !canContinue())
			d += "\n\nDiese Funktion ist bereits hinzugefügt.\nEntfernen lässt sie sich hier noch nicht;\nüber \"Dienste\" können Sie den Dienst\nbeenden und deaktivieren.";
		else if (have)
			d += "\n\nDiese Funktion ist bereits hinzugefügt.\nKlicken Sie auf \"Weiter\", um sie zu\nentfernen.";
		roleText->setText(d);
		roleText->setY(roleTitle->getY() + (t.find('\n') == std::string::npos ? 24 : 37));
		roleText->position(360, roleText->getY(), roleText->getDefaultWidth(), roleText->getDefaultHeight());
		const std::string mp = manageProgram(r);
		if (have && !mp.empty()) {
			roleMore->setText("Verwaltungsprogramm öffnen");
			roleMore->position(360, roleText->getY() + roleText->getDefaultHeight() + 13, roleMore->getDefaultWidth(), roleMore->getDefaultHeight());
			roleMore->show();
		} else roleMore->hide();
		if (canContinue()) next->enable(); else next->disable();
		roleTitle->recalc();
		return 1;
	}
	long onMore(FXObject*, FXSelector, void*) {
		if (role < 0) return 1;
		const std::string miss = launch(manageProgram(ROLES[role]));
		if (!miss.empty()) programMissing(this, miss);
		return 1;
	}
	long onSoftware(FXObject*, FXSelector, void*) {
		const std::string miss = launch("services");
		if (!miss.empty()) programMissing(this, miss);
		return 1;
	}
	long onHelp(FXObject*, FXSelector, void*) {
		ice2kui::information(this, MBOX_OK, "Serverkonfigurations-Assistent",
			"Wählen Sie eine Serverfunktion und klicken Sie auf \"Weiter\". Der Assistent\n"
			"startet das passende Programm; es installiert fehlende Pakete auf Nachfrage\n"
			"und richtet den Dienst ein.");
		return 1;
	}
	long onBack(FXObject*, FXSelector, void*) { if (page == P_ROLE || page == P_SUMMARY) go(page - 1); return 1; }

	long onNext(FXObject*, FXSelector, void*) {
		if (page == P_PREPARE) {
			getApp()->beginWaitCursor();
			fillRoles();
			getApp()->endWaitCursor();
			go(P_ROLE);
		} else if (page == P_ROLE && canContinue()) {
			wasConfigured = ROLES[role].configured(facts);
			FXString s = wasConfigured
				? "Den Assistenten zum Installieren von Active Directory ausführen, um Active Directory von diesem Computer zu entfernen"
				: ROLES[role].summary;
			s.substitute('\n', ' ');
			summary->setText(s);
			go(P_SUMMARY);
		} else if (page == P_SUMMARY) {
			const std::string prog = ROLES[role].program;
			if (!commandExists(prog)) { programMissing(this, prog); return 1; }
			child = fork();
			if (child == 0) {
				execlp(prog.c_str(), prog.c_str(), (char*)NULL);
				_exit(127);
			}
			if (child < 0) { child = 0; return 1; }
			runText->setText(FXString("Schließen Sie \"") + ROLES[role].shortName + "\" im geöffneten Programm ab. Danach geht es hier weiter.");
			go(P_RUN);
			bar->start();
			getApp()->addTimeout(this, ID_WAIT, 300);
		} else if (page == P_DONE) {
			handle(this, FXSEL(SEL_COMMAND, FXDialogBox::ID_ACCEPT), NULL);
		}
		return 1;
	}

	long onWait(FXObject*, FXSelector, void*) {
		int status = 0;
		if (waitpid(child, &status, WNOHANG) == 0) { getApp()->addTimeout(this, ID_WAIT, 300); return 1; }
		child = 0;
		bar->stop();
		facts = collectFacts();
		const bool now = ROLES[role].configured(facts);
		const FXString name = ROLES[role].shortName;
		if (now != wasConfigured) {
			header->set(now ? "Die Serverfunktion wurde hinzugefügt" : "Die Serverfunktion wurde entfernt", name);
			doneText->setText(now
				? "Die Funktion \"" + name + "\" wurde diesem Server hinzugefügt.\n\nVerwalten können Sie sie jederzeit über die Serververwaltung."
				: "Die Funktion \"" + name + "\" wurde von diesem Server entfernt.");
		} else {
			header->set("Der Assistent konnte nicht abgeschlossen werden", name);
			doneText->setText("An der Funktion \"" + name + "\" hat sich nichts geändert.\n\nDas Programm wurde beendet, ohne den Dienst einzurichten bzw. zu entfernen.\nSie können den Assistenten jederzeit erneut ausführen.");
		}
		go(P_DONE);
		return 1;
	}
	// Nicht schließen, solange das gestartete Programm noch arbeitet
	long onCancel(FXObject* s, FXSelector sel, void* p) { return page == P_RUN ? 1 : FXDialogBox::onCmdCancel(s, sel, p); }
};
FXDEFMAP(ConfigureWizard) ConfigureWizardMap[] = {
	FXMAPFUNC(SEL_COMMAND, ConfigureWizard::ID_BACK, ConfigureWizard::onBack),
	FXMAPFUNC(SEL_COMMAND, ConfigureWizard::ID_NEXT, ConfigureWizard::onNext),
	FXMAPFUNC(SEL_COMMAND, ConfigureWizard::ID_HELP, ConfigureWizard::onHelp),
	FXMAPFUNC(SEL_CHANGED, ConfigureWizard::ID_ROLE, ConfigureWizard::onRole),
	FXMAPFUNC(SEL_COMMAND, ConfigureWizard::ID_ROLE, ConfigureWizard::onRole),
	FXMAPFUNC(SEL_COMMAND, ConfigureWizard::ID_MORE, ConfigureWizard::onMore),
	FXMAPFUNC(SEL_COMMAND, ConfigureWizard::ID_SOFTWARE, ConfigureWizard::onSoftware),
	FXMAPFUNC(SEL_TIMEOUT, ConfigureWizard::ID_WAIT, ConfigureWizard::onWait),
	FXMAPFUNC(SEL_COMMAND, FXDialogBox::ID_CANCEL, ConfigureWizard::onCancel),
	FXMAPFUNC(SEL_CLOSE, 0, ConfigureWizard::onCancel),
};
FXIMPLEMENT(ConfigureWizard, FXDialogBox, ConfigureWizardMap, ARRAYNUMBER(ConfigureWizardMap))

// ---------------------------------------------------------------------
// Serververwaltung
// ---------------------------------------------------------------------
class ManageServerWindow : public FXMainWindow {
	FXDECLARE(ManageServerWindow)
	static const int W = 792, H = 573, HEAD = 64;
	FXTextField* search = NULL;
	FXCheckButton* hideAtLogon = NULL;
	FXVerticalFrame* body = NULL;
	FXWindow* content = NULL;
	FXFont *big = NULL, *bold = NULL;
	FXIcon *icoHead, *icoAdd, *icoManage, *icoGo, *icoHelp, *icoInfo, *icoSearch, *icoWizard;
	std::map<FXObject*, std::string> targets;   // "prog:NAME", "url:ADRESSE", "wizard", "roles", "text:..."
protected:
	ManageServerWindow() {}

	void link(FXComposite* p, const FXString& t, int x, int y, const std::string& target) {
		wiz03::Link* l = new wiz03::Link(p, t, x, y, this, ID_LINK, wiz03::WHITE, FXRGB(0,0,0), false);
		targets[l] = target;
	}
	void icon(FXComposite* p, FXIcon* i, int x, int y, FXColor bg = wiz03::WHITE) {
		FXLabel* l = new FXLabel(p, "", i, LAYOUT_FIX_X | LAYOUT_FIX_Y, x, y, 0, 0, 0,0,0,0);
		l->setBackColor(bg);
	}
	// Kasten rechts: graue Überschrift, darunter Verweise
	void panel(FXComposite* p, int y, int h, const char* title, const std::vector<std::pair<const char*, std::string>>& links) {
		const FXColor line = getApp()->getBaseColor();
		FXPacker* f = new FXPacker(p, FRAME_NONE | LAYOUT_EXPLICIT, 594, y, 186, h, 0,0,0,0);
		f->setBackColor(line);
		FXPacker* in = new FXPacker(f, FRAME_NONE | LAYOUT_EXPLICIT, 1, 29, 184, h - 30, 0,0,0,0);
		in->setBackColor(wiz03::WHITE);
		FXLabel* t = wiz03::text(f, title, 14, 8, line, bold);
		(void)t;
		int ly = 13;
		for (auto& l : links) {
			link(in, l.first, 13, ly, l.second);
			ly += FXString(l.first).contains('\n') * 13 + 19;
		}
	}
public:
	enum { ID_LINK = FXMainWindow::ID_LAST, ID_SEARCH, ID_HIDE, ID_REFRESH, ID_LAST };

	ManageServerWindow(FXApp* a) : FXMainWindow(a, "Serververwaltung", NULL, NULL, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE | DECOR_MINIMIZE, 0,0, W, H) {
		using namespace wiz03;
		auto png = [&](const unsigned char* d) { FXIcon* i = new FXPNGIcon(a, d, 0, IMAGE_ALPHAGUESS | IMAGE_NEAREST); return i; };
		icoHead = new FXPNGIcon(a, resico_srv03_head, 0, IMAGE_OPAQUE);
		icoSearch = new FXPNGIcon(a, resico_srv03_search, 0, IMAGE_OPAQUE);
		icoWizard = new FXPNGIcon(a, resico_srv03_wizard, 0, IMAGE_OPAQUE);
		// Halbdurchsichtige Ränder auf Weiß rechnen, FOX-Masken sind hart.
		auto onWhite = [&](const unsigned char* d) { FXIcon* i = png(d); i->blend(WHITE); return i; };
		icoAdd = onWhite(resico_srv03_add); icoManage = onWhite(resico_srv03_manage); icoGo = onWhite(resico_srv03_go);
		icoHelp = onWhite(resico_srv03_help); icoInfo = onWhite(resico_srv03_info);
		bold = font(a, 80, true);
		big = font(a, 140, true);
		// Zum Messen (rechtsbündig, Umbruch) müssen die Schriften schon da sein.
		bold->create();
		a->getNormalFont()->create();

		body = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		body->setBackColor(WHITE);
		FXPacker* head = new FXPacker(body, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,HEAD, 0,0,0,0);
		head->setBackColor(NAVY);
		icon(head, icoHead, 10, 7, NAVY);
		auto white = [](FXLabel* l) { l->setTextColor(WHITE); return l; };
		new Heading(head, "Serververwaltung", 68, 5, NAVY, WHITE, font(a, 175, true));
		white(text(head, "Server:", 67, 39, NAVY, bold));
		char hn[256] = "";
		gethostname(hn, sizeof(hn) - 1);
		FXString host = FXString(hn).before('.');
		host.upper();
		white(text(head, host, 67 + bold->getTextWidth("Server: "), 39, NAVY));
		const char *s1 = "&Hilfe- und Supportcenter", *s2 = "durchsuchen";
		// Rechtsbündig vor dem Suchfeld (Breite aus der erzeugten Schrift)
		white(text(head, s1, 613 - bold->getTextWidth("Hilfe- und Supportcenter"), 18, NAVY, bold));
		white(text(head, s2, 613 - a->getNormalFont()->getTextWidth(s2), 32, NAVY));
		search = new FXTextField(head, 10, this, ID_SEARCH, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_EXPLICIT, 618, 20, 116, 22, 2,2,1,1);
		FXButton* go = new FXButton(head, "\tSuchen", icoSearch, this, ID_SEARCH, FRAME_NONE | LAYOUT_EXPLICIT, 738, 18, 24, 24, 0,0,0,0);
		go->setBackColor(NAVY);

		FXHorizontalFrame* foot = new FXHorizontalFrame(body, LAYOUT_BOTTOM | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,34, 66,0,6,0);
		foot->setBackColor(WHITE);
		hideAtLogon = new FXCheckButton(foot, "&Diese Seite bei der Anmeldung nicht anzeigen", this, ID_HIDE);
		hideAtLogon->setBackColor(WHITE);
		hideAtLogon->setCheck(!readFileUnprivileged(offFile().c_str()).empty());
		build();
	}

	static std::string offFile() { return std::string(getenv("HOME") ? getenv("HOME") : "/root") + "/.ice2k-srvcfg-off"; }

	// Inhalt neu aufbauen: eingerichtete Funktionen stehen unter
	// "Serverfunktionen verwalten".
	void build() {
		using namespace wiz03;
		if (content) { delete content; targets.clear(); }
		const ServerFacts f = collectFacts();
		FXScrollWindow* sw = new FXScrollWindow(body, LAYOUT_FILL_X | LAYOUT_FILL_Y | HSCROLLER_NEVER);
		sw->setBackColor(WHITE);
		content = sw;
		FXPacker* c = new FXPacker(sw, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,20);
		c->setBackColor(WHITE);

		icon(c, icoAdd, 21, 31);
		new Heading(c, "Funktionen zum Server\nhinzufügen", 68, 27, WHITE, FXRGB(0,0,0), big);
		text(c, "Das Hinzufügen von Funktionen zum Server bewirkt, dass dieser\nbestimmte Aufgaben durchführen kann. Beispielsweise kann der\n"
		        "Server mit der Dateiserverfunktion Dateien freigeben. Starten Sie\nzum Hinzufügen einer Funktion den Serverkonfigurations-\n"
		        "Assistenten, indem Sie auf \"Funktion hinzufügen oder entfernen\"\nklicken.", 67, 80, WHITE);
		icon(c, icoGo, 418, 83);
		link(c, "Funktion hinzufügen oder\nentfernen", 440, 86, "wizard");
		icon(c, icoHelp, 418, 117);
		link(c, "Informationen zu\nServerfunktionen", 440, 118, "roles");

		icon(c, icoManage, 21, 205);
		new Heading(c, "Serverfunktionen verwalten", 68, 201, WHITE, FXRGB(0,0,0), big);
		int n = 0;
		for (auto& r : ROLES) if (r.configured(f)) n++;
		int y = 231;
		if (!n) {
			text(c, "Kehren Sie jederzeit zu dieser Seite zurück, nachdem Sie eine\nFunktion hinzugefügt haben, um Tools und hilfreiche Informationen\nfür die täglichen Verwaltungsaufgaben zu erhalten.", 69, y, WHITE);
			icon(c, icoInfo, 72, 284);
			text(c, "Es wurden keine Funktionen zu diesem Server hinzugefügt.\nKlicken Sie auf \"Funktion hinzufügen oder entfernen\", um eine\nFunktion hinzuzufügen.", 95, 287, WHITE);
		} else {
			text(c, "Verwenden Sie die Tools und Informationen, die für diesen Server\nangezeigt werden, um die täglichen Verwaltungsaufgaben\ndurchzuführen.", 69, y, WHITE);
			y += 54;
			for (auto& r : ROLES) {
				if (!r.configured(f)) continue;
				FXFrame* sep = new FXFrame(c, FRAME_NONE | LAYOUT_EXPLICIT, 69, y, 500, 1, 0,0,0,0);
				sep->setBackColor(getApp()->getBaseColor());
				text(c, r.shortName, 69, y + 9, WHITE, bold);
				FXString d = r.description;
				d.substitute('\n', ' ');
				FXLabel* dl = text(c, wrap(d, 320), 69, y + 26, WHITE);
				int ly = y + 11;
				auto item = [&](FXIcon* ic, const FXString& t, const std::string& target) {
					const FXString w = wrap(t, 145);
					icon(c, ic, 418, ly - 2);
					link(c, w, 440, ly, target);
					ly += w.contains('\n') * 13 + 22;
				};
				const std::string mp = manageProgram(r);
				if (r.manage) item(icoGo, r.manage, "prog:" + mp);
				std::istringstream more(r.second ? r.second : "");
				for (std::string s; std::getline(more, s, ';'); ) {
					const size_t bar = s.find('|');
					if (s.substr(bar + 1) == "fsrm" && ice2kedition::tools() < ice2kedition::Srv03R2) continue;     // neu in R2
					item(icoGo, s.substr(0, bar).c_str(), "prog:" + s.substr(bar + 1));
				}
				y = std::max(y + 26 + dl->getDefaultHeight(), ly) + 12;
			}
		}

		panel(c, 12, 185, "&Tools und Updates", {
			{ "Verwaltung", "tools" }, { "Weitere Tools", "more" }, { "Windows Update", "update" },
			{ "Computer- und\nDomänennameninformationen", "prog:sysdm" }, { "Verstärkte\nSicherheitskonfiguration für\nInternet Explorer", "iesec" } });
		const std::string ms = "url:https://learn.microsoft.com/de-de/previous-versions/windows/it-pro/windows-server-2003/";
		panel(c, 209, 222, "W&eitere Informationen", {
			{ "Hilfe und Support", "url:https://github.com/zwiebelchen/dnsmgr" }, { "Microsoft TechNet", ms }, { "Bereitstellungs- und Resource\nKits", ms },
			{ "Liste häufiger\nVerwaltungsaufgaben", ms }, { "Windows Server Communities", "url:https://learn.microsoft.com/de-de/answers/" }, { "Neuigkeiten", ms },
			{ "Strategic Technology Protection\nProgram", ms } });
	}

	// Text auf eine Breite in Pixeln umbrechen
	FXString wrap(const FXString& t, int w) {
		FXFont* f = getApp()->getNormalFont();
		FXString out, line;
		for (int i = 0; i < t.contains(' ') + 1; i++) {
			const FXString word = t.section(' ', i);
			if (!line.empty() && f->getTextWidth(line + " " + word) > w) { out += line + "\n"; line = word; }
			else line += (line.empty() ? "" : " ") + word;
		}
		return out + line;
	}

	void rebuild() {
		build();
		content->create();
		body->recalc();
	}

	virtual void create() { FXMainWindow::create(); show(PLACEMENT_SCREEN); }

	void openUrl(const std::string& url) {
		pid_t p = fork();
		if (p == 0) { setsid(); execlp("xdg-open", "xdg-open", url.c_str(), (char*)NULL); _exit(127); }
		if (!commandExists("xdg-open")) ice2kui::information(this, MBOX_OK, "Serververwaltung", "Kein Browser gefunden. Die Adresse lautet:\n\n%s", url.c_str());
	}

	void popup(FXObject* at, const std::vector<std::pair<const char*, const char*>>& items) {
		FXMenuPane menu(this);
		for (auto& i : items) {
			if (std::string(i.second) == "adfs" && ice2kedition::tools() < ice2kedition::Srv03R2) continue;
			if (!commandExists(FXString(i.second).before(' ').text())) continue;
			FXMenuCommand* m = new FXMenuCommand(&menu, i.first, NULL, this, ID_LINK);
			targets[m] = std::string("prog:") + i.second;
		}
		if (!menu.numChildren()) { ice2kui::information(this, MBOX_OK, "Serververwaltung", "Es sind noch keine Verwaltungsprogramme installiert."); return; }
		int x, y;
		((FXWindow*)at)->translateCoordinatesTo(x, y, getRoot(), 0, ((FXWindow*)at)->getHeight());
		menu.create();
		menu.popup(NULL, x, y);
		menu.grabKeyboard();   // sonst wirkt Escape nicht
		getApp()->runModalWhileShown(&menu);
		for (FXWindow* w = menu.getFirst(); w; w = w->getNext()) targets.erase(w);
	}

	long onLink(FXObject* sender, FXSelector, void*) {
		auto it = targets.find(sender);
		if (it == targets.end()) return 1;
		const std::string t = it->second;
		if (t.compare(0, 5, "prog:") == 0) {
			const std::string p = t.substr(5);
			const size_t sp = p.find(' ');
			const std::string miss = sp == std::string::npos ? launch(p) : launchWithArg(p.substr(0, sp), p.substr(sp + 1));
			if (!miss.empty()) programMissing(this, miss);
		} else if (t.compare(0, 4, "url:") == 0) openUrl(t.substr(4));
		else if (t == "wizard") {
			ConfigureWizard w(this, icoWizard);
			w.execute(PLACEMENT_OWNER);
			// Erst nach dem Rücksprung neu bauen: der Verweis, der uns gerade
			// aufruft, wird dabei gelöscht.
			getApp()->addChore(this, ID_REFRESH);
		} else if (t == "tools") {
			popup(sender, { { "Active Directory-Benutzer und -Computer", "dsadmin" }, { "Active Directory-Domänen und -Vertrauensstellungen", "domadmin" },
				{ "Active Directory-Standorte und -Dienste", "dssite" }, { "Verbunddienste (Keycloak)", "adfs" }, { "Linux-Identitätsverwaltung (FreeIPA)", "ipamgr" }, { "Computerverwaltung", "compmgmt" }, { "DHCP", "dhcpmgr" }, { "Dienste", "services" },
				{ "DNS", "dnsmgr" }, { "Druckserver", "printmgr" }, { "Ereignisanzeige", "eventvwr" }, { "Gruppenrichtlinienverwaltung", "gpmc" }, { "Hyper-V-Manager", "hvmgr" }, { "Internetauthentifizierungsdienst", "ias" }, { "Internetinformationsdienste-Manager", "inetmgr" }, { "Lokale Sicherheitsrichtlinie", "secpol --local" }, { "Routing und RAS", "rras" },
				{ "Systemmonitor", "perfmon" }, { "RemoteApp-Manager", "remoteapp" }, { "Terminaldienstekonfiguration", "termsvc" }, { "Terminaldiensteverwaltung", "tsadmin" }, { "Verteiltes Dateisystem (DFS)", "dfs" }, { "Zertifizierungsstelle", "certsrv" } });
		} else if (t == "more") {
			popup(sender, { { "Datenträgerverwaltung", "diskmgmt" }, { "Exchange System-Manager", "exadmin" }, { "Sicherheitsrichtlinie für Domänen", "secpol --domain" },
				{ "Sicherheitsrichtlinie für Domänencontroller", "secpol --dc" }, { "Task-Manager", "taskmgr" } });
		} else if (t == "update") {
			ice2kui::information(this, MBOX_OK, "Windows Update", "Aktualisierungen liefert hier die Paketverwaltung von Debian:\n\n    sudo apt update && sudo apt full-upgrade");
		} else if (t == "iesec") {
			ice2kui::information(this, MBOX_OK, "Verstärkte Sicherheitskonfiguration", "Diese Einstellung betrifft nur den Internet Explorer und hat hier keine Entsprechung.");
		} else if (t == "roles") {
			if (commandExists("servermgr")) {
				launchWithArg("servermgr", "--roles");
				return 1;
			}
			FXString s = "Diese Funktionen kennt der Serverkonfigurations-Assistent:\n";
			for (auto& r : ROLES) { FXString d = r.description; d.substitute('\n', ' '); s += FXString("\n") + r.name + (r.program ? "" : "  (hier nicht verfügbar)"); }
			ice2kui::information(this, MBOX_OK, "Informationen zu Serverfunktionen", "%s", s.text());
		}
		return 1;
	}
	long onRefresh(FXObject*, FXSelector, void*) { rebuild(); return 1; }
	long onSearch(FXObject*, FXSelector, void*) {
		FXString q = search->getText().trim();
		if (q.empty()) return 1;
		std::string enc;
		char buf[4];
		for (unsigned char ch : std::string(q.text()))
			if (isalnum(ch)) enc += (char)ch; else { snprintf(buf, sizeof(buf), "%%%02X", ch); enc += buf; }
		openUrl("https://learn.microsoft.com/de-de/search/?terms=" + enc);
		return 1;
	}
	long onHide(FXObject*, FXSelector, void*) {
		if (hideAtLogon->getCheck()) std::ofstream(offFile()) << "Die Serververwaltung wird bei der Anmeldung nicht angezeigt.\n";
		else unlink(offFile().c_str());
		return 1;
	}
	virtual ~ManageServerWindow() { getApp()->removeChore(this, ID_REFRESH); }
};
FXDEFMAP(ManageServerWindow) ManageServerWindowMap[] = {
	FXMAPFUNC(SEL_COMMAND, ManageServerWindow::ID_LINK, ManageServerWindow::onLink),
	FXMAPFUNC(SEL_COMMAND, ManageServerWindow::ID_SEARCH, ManageServerWindow::onSearch),
	FXMAPFUNC(SEL_COMMAND, ManageServerWindow::ID_HIDE, ManageServerWindow::onHide),
	FXMAPFUNC(SEL_CHORE, ManageServerWindow::ID_REFRESH, ManageServerWindow::onRefresh),
};
FXIMPLEMENT(ManageServerWindow, FXMainWindow, ManageServerWindowMap, ARRAYNUMBER(ManageServerWindowMap))
