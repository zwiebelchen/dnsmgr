// exsetup.cpp
//
// "Microsoft Exchange 2000-Installations-Assistent" fuer ice2k -- Nachbau
// des Setup-Programms von der Exchange-2000-CD, im Stil von dcpromo als
// eigenes Programm. Aufruf wie das Original:
//
//     exsetup               Server installieren (Komponentenauswahl)
//     exsetup /forestprep   nur die Gesamtstruktur vorbereiten
//     exsetup /domainprep   nur die Domäne vorbereiten
//
// Was jede Stufe im Active Directory und auf dem Server tut, steht in
// setupcore.h. Die Arbeit laeuft in einem eigenen Thread; die Oberflaeche
// fragt den Fortschritt per Timer ab und bleibt bedienbar.

#include <fx.h>
#include <FXPNGImage.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/edition/edition.h"
#include "../common/ui/msgbox.h"
#include "setupcore.h"

#include <string>
#include <vector>
#include <mutex>
#include <thread>
#include <atomic>
#include <fstream>
#include <algorithm>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>

// Produktname nach dem Schalter exchange= in /etc/ice2k/edition
static FXString ed(const char* t) {
	FXString s = t;
	if (ice2kedition::exchange() >= 2003) { s.substitute("Exchange 2000 Server", "Exchange Server 2003"); s.substitute("Microsoft Exchange 2000-", "Microsoft Exchange Server 2003-"); s.substitute("Exchange 2000", "Exchange Server 2003"); }
	return s;
}
#define CAPTION ed("Microsoft Exchange 2000-Installations-Assistent").text()

// ---------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------
static int runCaptured(const std::vector<std::string>& args, std::string& output) {
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back((char*)a.c_str());
	argv.push_back(NULL);
	int pipefd[2];
	if (pipe(pipefd) != 0) return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(pipefd[1], STDOUT_FILENO);
		dup2(pipefd[1], STDERR_FILENO);
		close(pipefd[0]);
		close(pipefd[1]);
		execvp(argv[0], argv.data());
		_exit(127);
	} else if (pid > 0) {
		close(pipefd[1]);
		char buf[8192];
		ssize_t n;
		while ((n = read(pipefd[0], buf, sizeof(buf))) > 0) output.append(buf, n);
		close(pipefd[0]);
		int status = 0;
		waitpid(pid, &status, 0);
		return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	}
	close(pipefd[0]);
	close(pipefd[1]);
	return -1;
}

static int runAsRootCaptured(const std::vector<std::string>& args, std::string& output) {
	std::vector<std::string> full = { "i2ksudo" };
	for (auto& a : args) full.push_back(a);
	return runCaptured(full, output);
}

static const exch::Runner rootRunner = runAsRootCaptured;

static std::string shortHostUpper() {
	char host[256] = { 0 };
	gethostname(host, sizeof(host) - 1);
	std::string h = host;
	size_t dot = h.find('.');
	if (dot != std::string::npos) h = h.substr(0, dot);
	return exch::upper(h);
}

static exch::AdInfo readAd() {
	std::ifstream in("/etc/samba/smb.conf");
	std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	return exch::detectAd(text);
}

// exadmin liegt neben exsetup (Quellbaum) oder in /usr/bin (Paket)
static std::string exadminPath() {
	char buf[4096];
	ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
	if (n > 0) {
		buf[n] = 0;
		std::string dir = buf;
		dir = dir.substr(0, dir.rfind('/'));
		if (access((dir + "/exadmin").c_str(), X_OK) == 0) return dir + "/exadmin";
	}
	return "/usr/bin/exadmin";
}

// ---------------------------------------------------------------------
// Der Assistent
// ---------------------------------------------------------------------
enum Mode { MODE_SERVER, MODE_FORESTPREP, MODE_DOMAINPREP };

class SetupWizard : public FXDialogBox {
	FXDECLARE(SetupWizard)
private:
	enum Page { P_WELCOME, P_LICENSE, P_COMPONENTS, P_INSTTYPE, P_ORGNAME, P_ADMIN, P_MAILDOMAIN, P_WEBUI, P_SUMMARY,
	            P_PROGRESS, P_FINISH, P_COUNT };
	// Aktionen in der Komponentenauswahl
	enum RootAction { RA_NONE, RA_TYPICAL, RA_CUSTOM };

	Mode mode;
	exch::AdInfo ad;
	std::string host;
	exsetup::OrgState state;
	std::string legacyName;
	bool installed[exsetup::C_COUNT] = { false, false, false, false };
	bool install[exsetup::C_COUNT] = { false, false, false, false };
	RootAction rootAction = RA_NONE;

	FXSwitcher* pages = nullptr;
	FXButton *backBtn = nullptr, *nextBtn = nullptr, *cancelBtn = nullptr;
	FXImage *watermark = nullptr, *header = nullptr;
	FXFont* boldFont = nullptr;
	FXRadioButton *agree = nullptr, *disagree = nullptr;
	FXIconList* compList = nullptr;
	FXLabel* compHint = nullptr;
	FXRadioButton *newOrg = nullptr, *joinOrg = nullptr;
	FXTextField *orgField = nullptr, *adminField = nullptr, *mailField = nullptr;
	FXCheckButton *pop3Check = nullptr, *imapCheck = nullptr;
	FXRadioButton* webRadio[owacore::FE_COUNT] = { nullptr, nullptr, nullptr };
	FXImage* webShot = nullptr;
	FXIconList* summaryList = nullptr;
	FXLabel* summaryInfo = nullptr;
	FXLabel *progComponent = nullptr, *progStatus = nullptr;
	FXProgressBar* progBar = nullptr;
	FXText* progLog = nullptr;
	FXLabel *finishTitle = nullptr, *finishText = nullptr;

	int page = P_WELCOME;
	std::vector<int> history;
	int popupRow = -1;

	// Zustand des Arbeits-Threads (unter mtx)
	std::mutex mtx;
	std::thread worker;
	std::atomic<bool> workerDone { false };
	bool workerOk = false;
	size_t stepIndex = 0, stepCount = 0;
	std::string curComponent, curText, workLog, workError;
	size_t shownLog = 0;
	bool finished = false;

protected:
	SetupWizard() : mode(MODE_SERVER) {}
public:
	enum { ID_BACK = FXDialogBox::ID_LAST, ID_NEXT, ID_AGREE, ID_COMPLIST, ID_ACT0, ID_ACT1, ID_ACT2, ID_ACT3, ID_POLL, ID_WEBUI };

	SetupWizard(FXApp* a, Mode m, const exch::AdInfo& adInfo)
		: FXDialogBox(a, CAPTION, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,503,363, 0,0,0,0, 0,0),
		  mode(m), ad(adInfo) {
		host = shortHostUpper();
		a->beginWaitCursor();
		state = exsetup::readState(rootRunner, ad, host);
		legacyName = exsetup::legacyOrgName(rootRunner);
		for (int i = 0; i < exsetup::C_COUNT; i++)
			installed[i] = exsetup::componentInstalled(rootRunner, (exsetup::Component)i);
		a->endWaitCursor();
		if (mode == MODE_SERVER) setRootAction(anyInstalled() ? RA_NONE : RA_TYPICAL);
		build();
		showPage();
	}

	bool anyInstalled() const {
		for (int i = 0; i < exsetup::C_COUNT; i++) if (installed[i]) return true;
		return false;
	}

	// -----------------------------------------------------------------
	// Aufbau
	// -----------------------------------------------------------------
	FXLabel* label(FXComposite* p, const char* text, bool bold = false) {
		FXLabel* l = new FXLabel(p, text, NULL, JUSTIFY_LEFT | LAYOUT_LEFT, 0,0,0,0, 0,0,0,0);
		if (bold) l->setFont(boldFont);
		return l;
	}
	FXLabel* hint(FXComposite* p, const char* text) {
		FXLabel* l = label(p, text);
		l->setTextColor(FXRGB(96,96,96));
		return l;
	}
	static const int BODY_H = 314;

	// Willkommens- und Abschlussseite: Wasserzeichen links, weißer Text rechts.
	FXVerticalFrame* outerPage(const char* title, FXLabel** titleOut = nullptr) {
		const FXColor white = FXRGB(255,255,255);
		FXHorizontalFrame* p = new FXHorizontalFrame(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		p->setBackColor(white);
		FXImageFrame* wm = new FXImageFrame(p, watermark, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,165,BODY_H, 0,0,0,0);
		wm->setBackColor(white);
		FXVerticalFrame* t = new FXVerticalFrame(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,10,14,0, 0,14);
		t->setBackColor(white);
		FXLabel* l = label(t, ed(title).text(), true);
		l->setBackColor(white);
		if (titleOut) *titleOut = l;
		return t;
	}
	void say(const char* t) { finishText->setText(ed(t)); }
	FXLabel* whiteLabel(FXComposite* p, const char* text) {
		FXLabel* l = label(p, ed(text).text());
		l->setBackColor(FXRGB(255,255,255));
		return l;
	}
	// Innere Seiten: weißer Kopf mit Titel, Untertitel und Symbol rechts.
	FXVerticalFrame* innerPage(const char* title, const char* subtitle, int padX = 30) {
		const FXColor white = FXRGB(255,255,255);
		FXVerticalFrame* p = new FXVerticalFrame(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		FXHorizontalFrame* h = new FXHorizontalFrame(p, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,59, 0,0,0,0, 0,0);
		h->setBackColor(white);
		FXVerticalFrame* ht = new FXVerticalFrame(h, LAYOUT_FIX_WIDTH | LAYOUT_FILL_Y, 0,0,440,0, 15,0,9,0, 0,2);
		ht->setBackColor(white);
		label(ht, title, true)->setBackColor(white);
		if (subtitle) {
			FXLabel* s = label(ht, subtitle);
			s->setBackColor(white);
			s->setPadLeft(16);
		}
		FXImageFrame* ic = new FXImageFrame(h, header, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT | LAYOUT_RIGHT, 0,0,49,49, 0,0,0,0);
		ic->setBackColor(white);
		ic->setPadTop(5); ic->setPadRight(4);
		new FXHorizontalSeparator(p, SEPARATOR_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		return new FXVerticalFrame(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, padX,padX - 10,14,0, 0,6);
	}

	void build() {
		watermark = new FXPNGImage(getApp(), resico_wiz_watermark, IMAGE_NEAREST);
		header = new FXPNGImage(getApp(), resico_wiz_header, IMAGE_NEAREST);
		FXFontDesc fd; getApp()->getNormalFont()->getFontDesc(fd); fd.weight = FXFont::Bold;
		boldFont = new FXFont(getApp(), fd);

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		pages = new FXSwitcher(main, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,BODY_H, 0,0,0,0);

		// P_WELCOME
		FXVerticalFrame* t = outerPage("Willkommen beim Microsoft Exchange 2000-\nInstallations-Assistenten");
		if (mode == MODE_FORESTPREP)
			whiteLabel(t, "Der Assistent bereitet die Active Directory-\n"
			              "Gesamtstruktur für Microsoft Exchange 2000 vor\n"
			              "(ForestPrep): Er legt die Exchange-Organisation an\n"
			              "und bestimmt das Konto, das Exchange verwalten\n"
			              "darf.");
		else if (mode == MODE_DOMAINPREP)
			whiteLabel(t, "Der Assistent bereitet die aktuelle Domäne für\n"
			              "Microsoft Exchange 2000 vor (DomainPrep). Danach\n"
			              "können in dieser Domäne Exchange-Server installiert\n"
			              "werden.");
		else
			whiteLabel(t, "Mit diesem Assistenten können Sie Microsoft\n"
			              "Exchange 2000 auf diesem Computer installieren\n"
			              "oder Komponenten hinzufügen.");
		whiteLabel(t, "Hinter den Komponenten stehen freie Dienste:\n"
		              "Postfix, Dovecot und Prosody im Active Directory\n"
		              "von Samba.");
		whiteLabel(t, "Klicken Sie auf \"Weiter\", um fortzufahren.");

		// P_LICENSE
		FXVerticalFrame* b = innerPage("Endbenutzer-Lizenzvertrag",
		                               "Lesen Sie den folgenden Lizenzvertrag sorgfältig durch.");
		FXHorizontalFrame* tf = new FXHorizontalFrame(b, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,150, 0,0,0,0);
		FXText* lic = new FXText(tf, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		lic->setText(ed(
			"ice2k -- Exchange 2000 Server (Nachbau)\n\n"
			"Dieses Programm ist freie Software: Sie können es unter den Bedingungen der "
			"GNU General Public License, Version 3, wie von der Free Software Foundation "
			"veröffentlicht, weitergeben und/oder ändern.\n\n"
			"Das Programm wird OHNE JEDE GEWÄHRLEISTUNG bereitgestellt, sogar ohne die "
			"implizite Gewährleistung der MARKTFÄHIGKEIT oder EIGNUNG FÜR EINEN BESTIMMTEN "
			"ZWECK. Einzelheiten finden Sie in der GNU General Public License.\n\n"
			"Die installierten Dienste stehen unter ihren eigenen Lizenzen: Postfix (EPL 2.0 "
			"bzw. IBM Public License), Dovecot (MIT und LGPL 2.1), Prosody (MIT), Samba (GPL 3).\n\n"
			"Microsoft und Exchange sind Marken der Microsoft Corporation. ice2k steht in "
			"keiner Verbindung zu Microsoft."));
		lic->setBackColor(getApp()->getBackColor());
		agree = new FXRadioButton(b, "Ich stimme &zu", this, ID_AGREE);
		disagree = new FXRadioButton(b, "Ich stimme &nicht zu", this, ID_AGREE);
		disagree->setCheck(TRUE);

		// P_COMPONENTS
		b = innerPage("Komponentenauswahl", "Wählen Sie für jede Komponente die gewünschte Aktion aus.", 15);
		label(b, "Klicken Sie in der Spalte \"Aktion\", um die Aktion festzulegen.");
		FXHorizontalFrame* lf = new FXHorizontalFrame(b, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,138, 0,0,0,0);
		compList = new FXIconList(lf, this, ID_COMPLIST, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		compList->appendHeader("Aktion", NULL, 92);
		compList->appendHeader("Komponentenname", NULL, 300);
		compList->appendHeader("Aktuell", NULL, 70);
		compHint = hint(b, "");
		fillComponents();

		// P_INSTTYPE
		b = innerPage("Installationsart", "Wählen Sie aus, ob Sie eine neue Organisation erstellen möchten.");
		label(b, "Es wurde keine Exchange-Organisation gefunden. Wählen Sie\n"
		         "aus, wie Exchange installiert werden soll:");
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,4);
		newOrg = new FXRadioButton(b, "Neue Exchange-&Organisation erstellen");
		newOrg->setCheck(TRUE);
		joinOrg = new FXRadioButton(b, "Einer vorhandenen Exchange 5.5-Organisation &beitreten\noder deren Upgrade durchführen", NULL, 0, RADIOBUTTON_NORMAL | JUSTIFY_LEFT);
		joinOrg->disable();
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,8);
		hint(b, "Exchange 5.5 gibt es unter ice2k nicht; deshalb steht nur eine neue\n"
		        "Organisation zur Wahl.");

		// P_ORGNAME
		b = innerPage("Organisationsname", "Geben Sie den Namen der Organisation ein.");
		label(b, "Der Organisationsname ist der Name, unter dem Ihr gesamtes\n"
		         "Exchange-System geführt wird. Er kann nach der Installation\n"
		         "nicht mehr geändert werden.");
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,4);
		label(b, "&Organisationsname:");
		orgField = new FXTextField(b, 40, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		std::string def = ad.dnsDomain.substr(0, ad.dnsDomain.find('.'));
		if (!def.empty()) def[0] = (char)toupper((unsigned char)def[0]);
		orgField->setText(def.c_str());

		// P_ADMIN
		b = innerPage("Microsoft Exchange Server-Administratorkonto",
		              "Geben Sie das Konto an, das Exchange verwalten darf.");
		label(b, "Das angegebene Konto (Benutzer oder Gruppe) erhält die\n"
		         "Berechtigung, Exchange-Server zu installieren und die\n"
		         "Organisation zu verwalten.");
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,4);
		label(b, "&Konto:");
		adminField = new FXTextField(b, 40, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		adminField->setText((ad.netbios + "\\Administrator").c_str());
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,8);
		hint(b, "ice2k vermerkt das Konto an der Organisation im Active Directory.");

		// P_MAILDOMAIN (ice2k: im Original kam die Domäne aus dem AD)
		b = innerPage("E-Mail-Domäne", "Geben Sie an, für welche Domäne der Server E-Mails annimmt.");
		label(b, "Aus der E-Mail-Domäne entsteht die Empfängerrichtlinie\n"
		         "\"Default Policy\": Jeder Benutzer mit Postfach erhält die\n"
		         "Adresse <Benutzername>@<E-Mail-Domäne>.");
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,4);
		label(b, "E-Mail-&Domäne:");
		mailField = new FXTextField(b, 40, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		excore::MailConfig cur;
		excore::loadConfig(rootRunner, cur);
		mailField->setText((cur.mailDomain.empty() ? ad.dnsDomain : cur.mailDomain).c_str());
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,4);
		pop3Check = new FXCheckButton(b, "&POP3 aktivieren");
		pop3Check->setCheck(TRUE);
		imapCheck = new FXCheckButton(b, "&IMAP4 aktivieren");
		imapCheck->setCheck(TRUE);

		// P_WEBUI (ice2k: Weboberfläche für Outlook Web Access)
		b = innerPage("Outlook Web Access", "Wählen Sie die Weboberfläche unter /exchange aus.", 20);
		label(b, "Kalender und Kontakte liegen in SOGo, die Mail in Dovecot. Die\n"
		         "Weboberfläche lässt sich später im Exchange System-Manager\n"
		         "wechseln (HTTP -> Eigenschaften).");
		FXHorizontalFrame* shots = new FXHorizontalFrame(b, LAYOUT_FILL_X, 0,0,0,0, 0,0,6,0, 6,0);
		webShot = new FXPNGImage(getApp(), resico_wiz_owa, IMAGE_NEAREST);
		static const char* const labels[owacore::FE_COUNT] = {
			"OWA &2000 (ice2k)", "&SOGo", "&Roundcube" };
		static const char* const notes[owacore::FE_COUNT] = {
			"", "SOGos eigene\nOberfläche\n(modern)", "Skin \"owa2000\"\n-- folgt --" };
		for (int i = 0; i < owacore::FE_COUNT; i++) {
			owacore::Frontend fe = (owacore::Frontend)i;
			FXVerticalFrame* col = new FXVerticalFrame(shots, LAYOUT_TOP, 0,0,0,0, 0,0,0,0, 0,4);
			webRadio[i] = new FXRadioButton(col, labels[i], this, ID_WEBUI);
			if (i == owacore::FE_OWA) {
				new FXImageFrame(col, webShot, FRAME_SUNKEN | FRAME_THICK, 0,0,0,0, 0,0,0,0);
			} else {
				FXLabel* ph = new FXLabel(col, notes[i], NULL,
				                          FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT | JUSTIFY_CENTER_X | JUSTIFY_CENTER_Y,
				                          0,0,140,77);
				ph->setTextColor(FXRGB(96,96,96));
			}
			if (!owacore::frontendAvailable(fe)) webRadio[i]->disable();
		}
		webRadio[0]->setCheck(TRUE);

		// P_SUMMARY
		b = innerPage("Komponentenzusammenfassung", "Überprüfen Sie die Installationsoptionen.");
		FXHorizontalFrame* sf = new FXHorizontalFrame(b, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,130, 0,0,0,0);
		summaryList = new FXIconList(sf, NULL, 0, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		summaryList->appendHeader("Aktion", NULL, 92);
		summaryList->appendHeader("Komponentenname", NULL, 340);
		summaryInfo = label(b, "");

		// P_PROGRESS
		b = innerPage("Komponentenfortschritt", "Der Installations-Assistent führt die angeforderten Aktionen aus.");
		label(b, "Aktuelle Komponente:");
		progComponent = label(b, "", true);
		progComponent->setPadLeft(16);
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,2);
		label(b, "Komponentenstatus:");
		progStatus = label(b, "");
		progStatus->setPadLeft(16);
		progBar = new FXProgressBar(b, NULL, 0, PROGRESSBAR_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,18);
		progBar->setBarColor(FXRGB(0,0,128));
		FXHorizontalFrame* pf = new FXHorizontalFrame(b, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		progLog = new FXText(pf, NULL, 0, TEXT_READONLY | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		progLog->setTextColor(FXRGB(64,64,64));

		// P_FINISH
		t = outerPage("Fertigstellen des Microsoft Exchange 2000-\nInstallations-Assistenten", &finishTitle);
		finishText = whiteLabel(t, "");

		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		const FXint bw = std::max(75, getApp()->getNormalFont()->getTextWidth("Fertig stellen", 14) + 20);
		FXHorizontalFrame* btns = new FXHorizontalFrame(main, LAYOUT_RIGHT, 0,0,0,0, 10,10,11,11, 0,0);
		backBtn = new FXButton(btns, "< &Zurück", NULL, this, ID_BACK, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,bw,23);
		nextBtn = new FXButton(btns, "&Weiter >", NULL, this, ID_NEXT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,bw,23);
		new FXFrame(btns, LAYOUT_FIX_WIDTH, 0,0,8,0);
		cancelBtn = new FXButton(btns, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,bw,23);
	}

	virtual void create() {
		FXDialogBox::create();
		watermark->create();
		header->create();
		boldFont->create();
		webShot->create();
	}

	// -----------------------------------------------------------------
	// Komponentenauswahl
	// -----------------------------------------------------------------
	const char* rootActionText() const {
		switch (mode) {
		case MODE_FORESTPREP: return "ForestPrep";
		case MODE_DOMAINPREP: return "DomainPrep";
		default: return rootAction == RA_TYPICAL ? "Typisch" : rootAction == RA_CUSTOM ? "Benutzerdefiniert" : "";
		}
	}
	void setRootAction(RootAction ra) {
		rootAction = ra;
		for (int i = 0; i < exsetup::C_COUNT; i++) {
			if (ra == RA_NONE) install[i] = false;
			// "Typisch" wie im Original: ohne Instant Messaging
			else if (ra == RA_TYPICAL) install[i] = !installed[i] && i != exsetup::C_IM;
		}
	}
	void fillComponents() {
		int cur = compList->getCurrentItem();
		compList->clearItems();
		compList->appendItem(FXString(rootActionText()) + "\t" + ed("Microsoft Exchange 2000") + "\t" + (anyInstalled() ? "Installiert" : ""));
		if (mode == MODE_SERVER) {
			for (int i = 0; i < exsetup::C_COUNT; i++)
				compList->appendItem(FXString(install[i] ? "Installieren" : "") + "\t      " +
				                     exsetup::componentName((exsetup::Component)i) + "\t" + (installed[i] ? "Installiert" : ""));
		}
		if (cur >= 0 && cur < compList->getNumItems()) compList->setCurrentItem(cur);
		updateHint();
	}
	void updateHint() {
		int i = compList->getCurrentItem() - 1;
		const char* h =
			mode == MODE_FORESTPREP ? "Legt die Exchange-Organisation im Konfigurationscontainer des Active Directory an." :
			mode == MODE_DOMAINPREP ? "Legt die Gruppen \"Exchange Domain Servers\" und \"Exchange Enterprise Servers\" an." :
			i == exsetup::C_MAIL ? "Postfix (SMTP), Dovecot (POP3, IMAP4), Postfächer unter /var/vmail,\nEmpfängeraktualisierungsdienst" :
			i == exsetup::C_TOOLS ? "Exchange System-Manager (exadmin) und die Exchange-Reiter in \"Active\nDirectory-Benutzer und -Computer\" (dsadmin)" :
			i == exsetup::C_OWA ? "Apache, SOGo (Kalender, Kontakte, ActiveSync) und die Weboberfläche\nunter /exchange" :
			i == exsetup::C_IM ? "Prosody (XMPP) samt Anmeldung für den MSN Messenger Service aus\nWindows 2000" :
			"Hinter den Komponenten stehen freie Dienste unter Debian.";
		compHint->setText(h);
	}
	// Mögliche Aktionen einer Zeile
	std::vector<std::string> actionsFor(int row) const {
		if (mode != MODE_SERVER) return {};
		if (row == 0) return { "Typisch", "Benutzerdefiniert", "(Keine)" };
		int i = row - 1;
		if (installed[i]) return {};                // Entfernen folgt später
		return { "Installieren", "(Keine)" };
	}
	long onCompClicked(FXObject*, FXSelector, void* ptr) {
		updateHint();
		FXint row = (FXint)(FXival)ptr;
		if (row < 0) return 1;
		FXint x, y; FXuint buttons;
		compList->getCursorPosition(x, y, buttons);
		if (x - compList->getXPosition() > compList->getHeaderSize(0)) return 1;
		std::vector<std::string> acts = actionsFor(row);
		if (acts.empty()) { getApp()->beep(); return 1; }
		popupRow = row;
		FXMenuPane menu(this);
		for (size_t k = 0; k < acts.size() && k < 4; k++)
			new FXMenuCommand(&menu, acts[k].c_str(), NULL, this, ID_ACT0 + (FXSelector)k);
		menu.create();
		FXint rx, ry;
		compList->translateCoordinatesTo(rx, ry, getRoot(), x, y);
		menu.popup(NULL, rx, ry);
		menu.grabKeyboard();   // sonst wirkt Escape nicht
		getApp()->runModalWhileShown(&menu);
		return 1;
	}
	long onAction(FXObject*, FXSelector sel, void*) {
		std::vector<std::string> acts = actionsFor(popupRow);
		size_t k = FXSELID(sel) - ID_ACT0;
		if (k >= acts.size()) return 1;
		const std::string& a = acts[k];
		if (popupRow == 0) setRootAction(a == "Typisch" ? RA_TYPICAL : a == "Benutzerdefiniert" ? RA_CUSTOM : RA_NONE);
		else {
			install[popupRow - 1] = (a == "Installieren");
			bool any = false;
			for (int i = 0; i < exsetup::C_COUNT; i++) any = any || install[i];
			rootAction = any ? RA_CUSTOM : RA_NONE;
		}
		fillComponents();
		return 1;
	}
	bool anyAction() const {
		if (mode != MODE_SERVER) return true;
		for (int i = 0; i < exsetup::C_COUNT; i++) if (install[i]) return true;
		return false;
	}

	// -----------------------------------------------------------------
	// Ablauf der Seiten
	// -----------------------------------------------------------------
	// Ältere Installation (Dienste schon eingerichtet, aber ohne Organisation
	// im AD): ForestPrep übernimmt den Namen, den der System-Manager schon
	// zeigt, ohne nachzufragen.
	bool adopt() const { return mode == MODE_SERVER && !state.forestPrepped && anyInstalled(); }
	bool needOrg() const { return !state.forestPrepped && mode != MODE_DOMAINPREP && !adopt(); }
	bool pageUsed(int p) const {
		switch (p) {
		case P_INSTTYPE:
		case P_ORGNAME: return needOrg();
		case P_ADMIN: return mode == MODE_FORESTPREP && !state.forestPrepped;
		case P_MAILDOMAIN: return mode == MODE_SERVER && install[exsetup::C_MAIL];
		case P_WEBUI: return mode == MODE_SERVER && install[exsetup::C_OWA];
		default: return true;
		}
	}
	exsetup::Plan plan() const {
		exsetup::Plan pl;
		pl.forestPrep = !state.forestPrepped && mode != MODE_DOMAINPREP;
		pl.domainPrep = mode == MODE_DOMAINPREP ? true : (mode == MODE_SERVER && !state.domainPrepped);
		pl.server = mode == MODE_SERVER;
		for (int i = 0; i < exsetup::C_COUNT; i++) pl.install[i] = mode == MODE_SERVER && install[i];
		pl.orgName = adopt() ? legacyName : exch::trim(orgField->getText().text());
		pl.adminAccount = mode == MODE_FORESTPREP ? exch::trim(adminField->getText().text()) : ad.netbios + "\\Administrator";
		pl.mail.mailDomain = exch::lower(exch::trim(mailField->getText().text()));
		pl.mail.pop3 = pop3Check->getCheck();
		pl.mail.imap = imapCheck->getCheck();
		pl.exadminPath = exadminPath();
		pl.frontend = owacore::FE_OWA;
		for (int i = 0; i < owacore::FE_COUNT; i++) if (webRadio[i]->getCheck()) pl.frontend = (owacore::Frontend)i;
		pl.selfDir = pl.exadminPath.substr(0, pl.exadminPath.rfind('/'));
		return pl;
	}
	void fillSummary() {
		exsetup::Plan pl = plan();
		summaryList->clearItems();
		auto line = [&](const std::string& act, const std::string& what) {
			summaryList->appendItem(FXString(act.c_str()) + "\t" + ed(what.c_str()));
		};
		if (pl.forestPrep && adopt())
			line("ForestPrep", "Bestehende Installation übernehmen (Organisation \"" + pl.orgName + "\")");
		else if (pl.forestPrep) line("ForestPrep", "Microsoft Exchange 2000 (Organisation \"" + pl.orgName + "\")");
		if (pl.domainPrep) line("DomainPrep", "Microsoft Exchange 2000 (Domäne " + ad.dnsDomain + ")");
		if (pl.server && !state.serverRegistered) line("Installieren", "Microsoft Exchange 2000 (Server " + host + ")");
		for (int i = 0; i < exsetup::C_COUNT; i++)
			if (pl.install[i]) line("Installieren", std::string("      ") + exsetup::componentName((exsetup::Component)i));
		std::string s;
		if (!pl.forestPrep && mode != MODE_DOMAINPREP) s += "Organisation: " + state.orgName + "\n";
		if (pl.forestPrep && adopt())
			s += "Organisation: " + pl.orgName + " (wie im Exchange System-Manager angezeigt)\n";
		if (mode == MODE_FORESTPREP && pl.forestPrep) s += "Administratorkonto: " + pl.adminAccount + "\n";
		if (pl.install[exsetup::C_OWA])
			s += std::string("Weboberfläche: ") + owacore::frontendTitle(pl.frontend) + "\n";
		if (pl.install[exsetup::C_MAIL])
			s += "E-Mail-Domäne: " + pl.mail.mailDomain + " (" + (pl.mail.pop3 ? "POP3" : "") +
			     (pl.mail.pop3 && pl.mail.imap ? ", " : "") + (pl.mail.imap ? "IMAP4" : "") + ")\n";
		s += "\nKlicken Sie auf \"Weiter\", um die Installation zu starten.";
		summaryInfo->setText(s.c_str());
	}

	void showPage() {
		pages->setCurrent(page);
		backBtn->enable();
		if (page == P_WELCOME || page == P_PROGRESS || page == P_FINISH) backBtn->disable();
		nextBtn->setText(page == P_FINISH ? "Fertig stellen" : "&Weiter >");
		if (page == P_PROGRESS) { nextBtn->disable(); cancelBtn->disable(); }
		else { nextBtn->enable(); cancelBtn->enable(); }
		if (page == P_LICENSE && !agree->getCheck()) nextBtn->disable();
		if (page == P_FINISH) cancelBtn->disable();
		if (page == P_ORGNAME) orgField->setFocus();
		if (page == P_ADMIN) adminField->setFocus();
		if (page == P_MAILDOMAIN) mailField->setFocus();
		if (page == P_COMPONENTS) compList->setFocus();
	}
	long onAgree(FXObject* sender, FXSelector, void*) {
		agree->setCheck(sender == agree);
		disagree->setCheck(sender == disagree);
		showPage();
		return 1;
	}
	long onWebUi(FXObject* sender, FXSelector, void*) {
		for (int i = 0; i < owacore::FE_COUNT; i++) webRadio[i]->setCheck(sender == webRadio[i]);
		return 1;
	}
	long onBack(FXObject*, FXSelector, void*) {
		if (history.empty()) return 1;
		page = history.back();
		history.pop_back();
		showPage();
		return 1;
	}
	bool validate() {
		std::string why;
		if (page == P_COMPONENTS && !anyAction()) {
			ice2kui::information(this, MBOX_OK, CAPTION, "Alle Komponenten sind bereits installiert, oder es wurde keine\n"
			                     "Aktion ausgewählt. Wählen Sie in der Spalte \"Aktion\" aus, was\n"
			                     "installiert werden soll.");
			return false;
		}
		if (page == P_COMPONENTS && install[exsetup::C_OWA] && !installed[exsetup::C_MAIL] && !install[exsetup::C_MAIL]) {
			ice2kui::information(this, MBOX_OK, CAPTION, "Outlook Web Access setzt die Messaging and Collaboration Services\n"
			                     "voraus. Sie werden mit installiert.");
			install[exsetup::C_MAIL] = true;
			fillComponents();
		}
		if (page == P_ORGNAME && !exsetup::validOrgName(orgField->getText().text(), why)) {
			ice2kui::error(this, MBOX_OK, CAPTION, "%s", why.c_str());
			return false;
		}
		if (page == P_ADMIN && exch::trim(adminField->getText().text()).empty()) {
			ice2kui::error(this, MBOX_OK, CAPTION, "Geben Sie ein Konto an.");
			return false;
		}
		if (page == P_MAILDOMAIN) {
			mailField->setText(exch::lower(exch::trim(mailField->getText().text())).c_str());
			if (!exch::validSmtp(std::string("x@") + mailField->getText().text())) {
				ice2kui::error(this, MBOX_OK, CAPTION, "Geben Sie eine gültige E-Mail-Domäne an, z.B. firma.de.");
				return false;
			}
		}
		return true;
	}
	long onNext(FXObject*, FXSelector, void*) {
		if (page == P_FINISH) return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
		if (!validate()) return 1;
		int next = page + 1;
		while (next < P_PROGRESS && !pageUsed(next)) next++;
		if (next == P_SUMMARY) fillSummary();
		history.push_back(page);
		page = next;
		showPage();
		if (page == P_PROGRESS) startWork();
		return 1;
	}
	long onCmdCancel(FXObject* s, FXSelector sel, void* p) {
		if (page == P_PROGRESS) return 1;     // läuft: nicht abbrechen
		if (page != P_FINISH && ice2kui::question(this, MBOX_YES_NO, CAPTION,
		        "Möchten Sie den Installations-Assistenten wirklich beenden?") != MBOX_CLICKED_YES)
			return 1;
		return FXDialogBox::onCmdCancel(s, sel, p);
	}

	// -----------------------------------------------------------------
	// Ausführung
	// -----------------------------------------------------------------
	void startWork() {
		exsetup::Plan pl = plan();
		std::vector<exsetup::Step> steps = exsetup::buildSteps(rootRunner, ad, host, pl);
		stepCount = steps.size();
		progBar->setTotal((FXuint)std::max<size_t>(1, stepCount));
		progBar->setProgress(0);
		workerDone = false;
		worker = std::thread([this, steps]() {
			bool ok = true;
			for (size_t i = 0; i < steps.size() && ok; i++) {
				{
					std::lock_guard<std::mutex> g(mtx);
					stepIndex = i;
					curComponent = steps[i].component;
					curText = steps[i].text;
					workLog += "> " + steps[i].text + "\n";
				}
				std::string log, err;
				ok = steps[i].run(log, err);
				std::lock_guard<std::mutex> g(mtx);
				workLog += log;
				if (!ok) workError = err;
			}
			{
				std::lock_guard<std::mutex> g(mtx);
				stepIndex = steps.size();
				workerOk = ok;
			}
			workerDone = true;
		});
		getApp()->addTimeout(this, ID_POLL, 200);
	}
	long onPoll(FXObject*, FXSelector, void*) {
		bool done = workerDone;
		{
			std::lock_guard<std::mutex> g(mtx);
			progComponent->setText(curComponent.c_str());
			progStatus->setText(curText.c_str());
			progBar->setProgress((FXuint)stepIndex);
			if (workLog.size() > shownLog) {
				progLog->appendText(workLog.c_str() + shownLog, (FXint)(workLog.size() - shownLog));
				progLog->setBottomLine(progLog->getLength());
				shownLog = workLog.size();
			}
		}
		if (!done) { getApp()->addTimeout(this, ID_POLL, 200); return 1; }
		worker.join();
		finish();
		return 1;
	}
	void finish() {
		finished = true;
		if (!workerOk) {
			ice2kui::error(this, MBOX_OK, CAPTION, "Bei der Installation ist ein Fehler aufgetreten:\n\n%s", workError.c_str());
			say(
				"Die Installation wurde wegen eines Fehlers nicht\n"
				"abgeschlossen. Beheben Sie die Ursache, und\n"
				"starten Sie den Assistenten erneut; erledigte\n"
				"Schritte werden dabei übersprungen.");
		} else if (mode == MODE_FORESTPREP) {
			say(
				"Die Gesamtstruktur wurde für Microsoft Exchange 2000\n"
				"vorbereitet.\n\n"
				"Führen Sie als Nächstes in jeder Domäne, in der\n"
				"Exchange-Server oder Postfächer stehen sollen,\n"
				"DomainPrep aus (exsetup /domainprep).");
		} else if (mode == MODE_DOMAINPREP) {
			say(
				"Die Domäne wurde für Microsoft Exchange 2000\n"
				"vorbereitet.\n\n"
				"Sie können jetzt Exchange-Server in dieser\n"
				"Domäne installieren.");
		} else {
			say(
				"Microsoft Exchange 2000 wurde erfolgreich\n"
				"installiert.\n\n"
				"Verwalten Sie Exchange mit dem Exchange System-\n"
				"Manager (Start -> Programme -> Verwaltung). Ein\n"
				"Postfach erhält ein Benutzer, sobald er in \"Active\n"
				"Directory-Benutzer und -Computer\" eine SMTP-\n"
				"Adresse hat.\n\n"
				"Klicken Sie auf \"Fertig stellen\", um den\n"
				"Assistenten zu beenden.");
		}
		history.clear();
		page = P_FINISH;
		showPage();
	}
	bool succeeded() const { return finished && workerOk; }

	virtual ~SetupWizard() {
		getApp()->removeTimeout(this, ID_POLL);
		if (worker.joinable()) worker.join();
		delete watermark; delete header; delete boldFont; delete webShot;
	}
};

FXDEFMAP(SetupWizard) SetupWizardMap[] = {
	FXMAPFUNC(SEL_COMMAND, SetupWizard::ID_BACK, SetupWizard::onBack),
	FXMAPFUNC(SEL_COMMAND, SetupWizard::ID_NEXT, SetupWizard::onNext),
	FXMAPFUNC(SEL_COMMAND, SetupWizard::ID_AGREE, SetupWizard::onAgree),
	FXMAPFUNC(SEL_COMMAND, SetupWizard::ID_WEBUI, SetupWizard::onWebUi),
	FXMAPFUNC(SEL_CLICKED, SetupWizard::ID_COMPLIST, SetupWizard::onCompClicked),
	FXMAPFUNCS(SEL_COMMAND, SetupWizard::ID_ACT0, SetupWizard::ID_ACT3, SetupWizard::onAction),
	FXMAPFUNC(SEL_TIMEOUT, SetupWizard::ID_POLL, SetupWizard::onPoll),
	FXMAPFUNC(SEL_COMMAND, FXDialogBox::ID_CANCEL, SetupWizard::onCmdCancel),
	FXMAPFUNC(SEL_CLOSE, 0, SetupWizard::onCmdCancel),
};
FXIMPLEMENT(SetupWizard, FXDialogBox, SetupWizardMap, ARRAYNUMBER(SetupWizardMap))

// Meldung ohne Fenster (vor dem Assistenten): wie ice2kui, aber mittig
static void startError(FXApp* a, const char* text) {
	FXDialogBox dlg(a, CAPTION, DECOR_TITLE | DECOR_BORDER, 0,0,0,0, 12,12,12,12, 0,0);
	FXVerticalFrame* main = new FXVerticalFrame(&dlg, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,10);
	FXHorizontalFrame* body = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 16,0);
	FXIcon* icon = ice2kui::boxIcon(a, 2);
	if (icon) new FXLabel(body, "", icon, LAYOUT_CENTER_Y);
	new FXLabel(body, ed(text), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
	new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	new FXButton(main, "OK", NULL, &dlg, FXDialogBox::ID_ACCEPT,
	             BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | BUTTON_DEFAULT | BUTTON_INITIAL | LAYOUT_CENTER_X, 0,0,0,0, 16,16,3,3);
	dlg.execute(PLACEMENT_SCREEN);
}

// ---------------------------------------------------------------------
int main(int argc, char* argv[]) {
	Mode mode = MODE_SERVER;
	for (int i = 1; i < argc; i++) {
		std::string a = exch::lower(argv[i]);
		if (a == "/forestprep" || a == "--forestprep" || a == "-forestprep") mode = MODE_FORESTPREP;
		else if (a == "/domainprep" || a == "--domainprep" || a == "-domainprep") mode = MODE_DOMAINPREP;
	}
	FXApp application("ExSetup", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	application.init(argc, argv);
	application.create();

	std::string probe;
	if (runAsRootCaptured({ "true" }, probe) != 0) {
		startError(&application,
			"Für die Installation sind Root-Rechte erforderlich.\n\n"
			"Es wurden keine Root-Rechte erlangt (i2ksudo).");
		return 1;
	}
	exch::AdInfo ad = readAd();
	if (!ad.isDC) {
		startError(&application,
			"Es wurde kein Active Directory gefunden.\n\n"
			"Microsoft Exchange 2000 setzt Active Directory voraus. Stufen Sie diesen Server\n"
			"zuerst mit \"Active Directory installieren\" (dcpromo) zum Domänencontroller herauf.");
		return 1;
	}
	if (!exsetup::readState(rootRunner, ad, "").reachable) {
		startError(&application,
			"Das Active Directory konnte nicht gelesen werden.\n\n"
			"Prüfen Sie, ob Samba läuft (systemctl status samba-ad-dc) und ob\n"
			"ldapsearch installiert ist (Paket ldap-utils).");
		return 1;
	}
		SetupWizard* wiz = new SetupWizard(&application, mode, ad);
	wiz->create();
	wiz->execute(PLACEMENT_SCREEN);
	int rc = wiz->succeeded() ? 0 : 2;
	delete wiz;
	return rc;
}
