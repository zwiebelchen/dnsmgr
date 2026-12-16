// exadmin.cpp
//
// "Exchange System-Manager" fuer ice2k -- Nachbau des Snap-Ins aus
// Exchange 2000 Server. Baum, Beschriftungen und Symbole wie im deutschen
// Original (exadmin.dll); die DLL selbst liegt nicht im Repository.
//
// Dahinter stehen freie Dienste statt Exchange:
//   Instant Messaging (RVP)  -> Prosody (XMPP), siehe imcore.h
//   SMTP                     -> Postfix        (folgt)
//   POP3, IMAP4              -> Dovecot        (folgt)
//   HTTP (Outlook Web Access)-> SOGo/Roundcube (folgt)
//   NNTP                     -> INN2           (folgt)
// Zweige, die noch kein Backend haben, zeigen den Zustand des passenden
// Dienstes an.

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXPNGImage.h>
#include <FXGIFIcon.h>
#include "res/foxres.h"
#include "../common/ui/msgbox.h"
#include "../common/svcprobe/svcprobe.h"
#include "../common/svcprobe/svcprompt.h"
#include "imcore.h"

#include <string>
#include <vector>
#include <map>
#include <memory>
#include <algorithm>
#include <fstream>
#include <unistd.h>
#include <sys/wait.h>

static FXApp* app = NULL;
static bool g_haveRoot = false;
static const char* CAPTION = "Exchange System-Manager";

// ---------------------------------------------------------------------
// Hilfsfunktionen
// ---------------------------------------------------------------------
static std::string trimStr(const std::string& s) {
	size_t a = s.find_first_not_of(" \t\r\n");
	if (a == std::string::npos) return "";
	size_t b = s.find_last_not_of(" \t\r\n");
	return s.substr(a, b - a + 1);
}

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

static const imcore::Runner rootRunner = runAsRootCaptured;

static std::string shortHost() {
	char host[256] = { 0 };
	gethostname(host, sizeof(host) - 1);
	std::string h = host;
	size_t dot = h.find('.');
	if (dot != std::string::npos) h = h.substr(0, dot);
	return h;
}

static std::string upper(std::string s) {
	for (auto& c : s) c = (char)toupper((unsigned char)c);
	return s;
}

static std::string lowerStr(std::string s) {
	for (auto& c : s) c = (char)tolower((unsigned char)c);
	return s;
}

static std::string fqdn() {
	std::string out;
	if (runCaptured({ "hostname", "-f" }, out) == 0 && trimStr(out).find('.') != std::string::npos)
		return lowerStr(trimStr(out));
	return lowerStr(shortHost());
}

// Name der Exchange-Organisation: /etc/ice2k/exchange.conf ("organisation=..."),
// sonst der erste Teil der DNS-Domäne wie bei einer frischen Installation.
static std::string organisationName() {
	std::ifstream in("/etc/ice2k/exchange.conf");
	std::string line;
	while (std::getline(in, line)) {
		line = trimStr(line);
		if (line.compare(0, 13, "organisation=") == 0 && line.size() > 13) return line.substr(13);
	}
	std::string f = fqdn();
	size_t dot = f.find('.');
	if (dot != std::string::npos) {
		std::string rest = f.substr(dot + 1);
		size_t d2 = rest.find('.');
		return d2 == std::string::npos ? rest : rest.substr(0, d2);
	}
	return "Erste Organisation";
}

// Zustand eines Dienstes in den Worten des Originals (exadmin.dll 1261/1264).
static FXString serviceStateText(const std::string& unit) {
	svcprobe::UnitState st = svcprobe::unitState(svcprobe::localRunner(), unit);
	if (!st.known) return "Unbekannt";
	if (!st.installed()) return "Nicht installiert";
	if (st.running()) return "Wird ausgeführt";
	if (st.failed()) return "Fehlgeschlagen";
	return "Beendet";
}

// ---------------------------------------------------------------------
// Assistent für neue virtuelle Instant Messaging-Server
// (Texte wortgleich aus dem Original-Assistenten)
// ---------------------------------------------------------------------
class ImServerWizard : public FXDialogBox {
	FXDECLARE(ImServerWizard)
public:
	typedef std::function<bool(const imcore::VirtualServer&, std::string&)> CreateFn;
private:
	FXSwitcher* pages = nullptr;
	FXButton *backBtn = nullptr, *nextBtn = nullptr, *cancelBtn = nullptr;
	FXTextField *nameField = nullptr, *domainField = nullptr;
	FXListBox* siteBox = nullptr;
	FXCheckButton* homeCheck = nullptr;
	FXImage *watermark = nullptr, *header = nullptr;
	FXFont* boldFont = nullptr;
	std::vector<std::string> existing;
	CreateFn createFn;
	int page = 0;
	bool created = false;
	static const int PAGES = 6;
	static const int BODY_H = 314;
protected:
	ImServerWizard() {}
public:
	enum { ID_BACK = FXDialogBox::ID_LAST, ID_NEXT };
	ImServerWizard(FXWindow* owner, const std::vector<std::string>& existingDomains, CreateFn fn)
		: FXDialogBox(owner, "Assistent für neue virtuelle Instant Messaging-Server", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE,
		              0,0,503,363, 0,0,0,0, 0,0), existing(existingDomains), createFn(fn) {
		const FXColor white = FXRGB(255,255,255);
		watermark = new FXPNGImage(getApp(), resico_wiz_watermark, IMAGE_NEAREST);
		header = new FXPNGImage(getApp(), resico_wiz_header, IMAGE_NEAREST);
		FXFontDesc fd; getApp()->getNormalFont()->getFontDesc(fd); fd.weight = FXFont::Bold;
		boldFont = new FXFont(getApp(), fd);

		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		pages = new FXSwitcher(main, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,BODY_H, 0,0,0,0);

		auto label = [&](FXComposite* p, const char* text, bool bold = false) {
			FXLabel* l = new FXLabel(p, text, NULL, JUSTIFY_LEFT | LAYOUT_LEFT, 0,0,0,0, 0,0,0,0);
			if (bold) l->setFont(boldFont);
			return l;
		};
		// Willkommens- und Abschlussseite: Wasserzeichen links, weißer Text rechts.
		auto outerPage = [&](const char* title, const char* text, const char* hint) {
			FXHorizontalFrame* p = new FXHorizontalFrame(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
			p->setBackColor(white);
			FXImageFrame* wm = new FXImageFrame(p, watermark, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,165,BODY_H, 0,0,0,0);
			wm->setBackColor(white);
			FXVerticalFrame* t = new FXVerticalFrame(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,10,14,0, 0,14);
			t->setBackColor(white);
			for (const char* s : { title, text, hint }) {
				if (!s) continue;
				FXLabel* l = label(t, s);
				l->setBackColor(white);
			}
			return p;
		};
		// Innere Seiten: weißer Kopf mit Titel, Untertitel und Symbol rechts.
		auto innerPage = [&](const char* title, const char* subtitle) {
			FXVerticalFrame* p = new FXVerticalFrame(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
			FXHorizontalFrame* h = new FXHorizontalFrame(p, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,59, 0,0,0,0, 0,0);
			h->setBackColor(white);
			// feste Breite: lange Untertitel dürfen das Symbol nicht hinausschieben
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
			return new FXVerticalFrame(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 46,40,16,0, 0,6);
		};

		// 1: Willkommen
		outerPage("Willkommen beim Assistenten für virtuelle Server.",
		          "Der Assistent hilft Ihnen beim Erstellen eines neuen\n"
		          "virtuellen Servers für das Instant Messaging-Netzwerk. Der\n"
		          "virtuelle Server kann Instant-Nachrichten an andere Server\n"
		          "weiterleiten und auch als Stammserver für Instant\n"
		          "Messaging-Benutzerkonten dienen.",
		          "Klicken Sie auf \"Weiter\", um fortzufahren.");

		// 2: Anzeigename
		FXVerticalFrame* b = innerPage("Geben Sie den Anzeigenamen ein.", NULL);
		label(b, "Der Anzeigename ist der Name, der in MMC angezeigt wird, um diesen virtuellen Server\n"
		         "darzustellen.");
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,4);
		label(b, "&Anzeigename:");
		nameField = new FXTextField(b, 40, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);

		// 3: Website. Im Original eine IIS-Website; hier Prosodys eigener
		// HTTP-Dienst für Webclients (BOSH und WebSocket).
		b = innerPage("Virtuelle Website auswählen.", NULL);
		label(b, "Wählen Sie die virtuelle Website aus, die für Instant Messaging aktiviert werden soll.");
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,4);
		label(b, "&Websites:");
		siteBox = new FXListBox(b, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LISTBOX_NORMAL);
		siteBox->appendItem("Standardwebsite");
		siteBox->appendItem("(Keine)");
		siteBox->setNumVisible(2);
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,8);
		label(b, "Die Standardwebsite ist der HTTP-Dienst von Prosody (Anschluss 5280). Über sie\n"
		         "erreichen Webclients den Server per BOSH und WebSocket.")->setTextColor(FXRGB(96,96,96));

		// 4: Domänenname
		b = innerPage("Domänenname", "Der virtuelle Server muss einen gültigen DNS-Domänennamen besitzen.");
		label(b, "Der DNS-Domänenname ist der Name, mit dem der virtuelle Server im Netzwerk\n"
		         "identifiziert wird. Geben Sie den Domänennamen für den virtuellen Server ein.");
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,4);
		label(b, "&DNS-Domänenname:");
		domainField = new FXTextField(b, 40, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		domainField->setText(fqdn().c_str());
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,4);
		label(b, "Anschluss:");
		FXTextField* port = new FXTextField(b, 5, NULL, 0, FRAME_SUNKEN | FRAME_THICK | TEXTFIELD_READONLY);
		port->setText(FXStringVal(imcore::CLIENT_PORT));
		port->disable();

		// 5: Stammserver
		b = innerPage("Instant Messaging-Stammserver",
		              "Sie können diesen virtuellen Server als Instant Messaging-Stammserver\nverwenden.");
		label(b, "Ein Instant Messaging-Stammserver führt Benutzerkonten für Instant Messaging-Benutzer.\n"
		         "Wenn Sie auf \"Weiter\" klicken, wird der virtuelle Instant Messaging-Server erstellt.");
		new FXFrame(b, LAYOUT_FIX_HEIGHT, 0,0,0,6);
		homeCheck = new FXCheckButton(b, "Das &Führen von Benutzerkonten für diesen Server zulassen.");
		homeCheck->setCheck(TRUE);

		// 6: Abschluss
		outerPage("Abschließen des Assistenten für virtuelle Server.",
		          "Sie haben erfolgreich einen virtuellen Server für Ihr Instant\n"
		          "Messaging-Netzwerk eingerichtet.", NULL);

		new FXHorizontalSeparator(main, SEPARATOR_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		// Knöpfe gleich breit: 75 Pixel wie im Original, breiter nur, wenn
		// "Fertig stellen" in der eingestellten Schrift nicht hineinpasst.
		const FXint bw = std::max(75, getApp()->getNormalFont()->getTextWidth("Fertig stellen", 14) + 20);
		FXHorizontalFrame* btns = new FXHorizontalFrame(main, LAYOUT_RIGHT, 0,0,0,0, 10,10,11,11, 0,0);
		backBtn = new FXButton(btns, "< &Zurück", NULL, this, ID_BACK, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,bw,23);
		nextBtn = new FXButton(btns, "&Weiter >", NULL, this, ID_NEXT, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,bw,23);
		new FXFrame(btns, LAYOUT_FIX_WIDTH, 0,0,8,0);
		cancelBtn = new FXButton(btns, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,bw,23);
		showPage();
	}
	virtual void create() {
		FXDialogBox::create();
		watermark->create();
		header->create();
		boldFont->create();
	}
	void showPage() {
		pages->setCurrent(page);
		if (page == 0 || page == PAGES - 1) backBtn->disable(); else backBtn->enable();
		nextBtn->setText(page == PAGES - 1 ? "Fertig stellen" : "&Weiter >");
		if (page == 1) nameField->setFocus();
		if (page == 3) domainField->setFocus();
	}
	long onBack(FXObject*, FXSelector, void*) {
		if (page > 0) page--;
		showPage();
		return 1;
	}
	long onNext(FXObject*, FXSelector, void*) {
		const char* cap = "Assistent für neue virtuelle Instant Messaging-Server";
		if (page == PAGES - 1) return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
		if (page == 1 && trimStr(nameField->getText().text()).empty()) {
			ice2kui::error(this, MBOX_OK, cap, "Geben Sie einen Anzeigenamen ein.");
			return 1;
		}
		if (page == 3) {
			std::string d = lowerStr(trimStr(domainField->getText().text()));
			domainField->setText(d.c_str());
			if (!imcore::validDomain(d)) {
				ice2kui::error(this, MBOX_OK, cap, "Der DNS-Domänenname ist ungültig. Erlaubt sind Buchstaben,\nZiffern, Bindestriche und Punkte.");
				return 1;
			}
			if (std::find(existing.begin(), existing.end(), d) != existing.end()) {
				ice2kui::error(this, MBOX_OK, cap, "Ein virtueller Server mit dem Domänennamen \"%s\" ist bereits vorhanden.", d.c_str());
				return 1;
			}
		}
		if (page == 4) {
			// Wie im Original: "Weiter" auf dieser Seite erstellt den Server.
			getApp()->beginWaitCursor();
			std::string error;
			bool ok = createFn(result(), error);
			getApp()->endWaitCursor();
			if (!ok) {
				ice2kui::error(this, MBOX_OK, cap, "%s", error.c_str());
				return 1;
			}
			// Wie im Original bleibt "Abbrechen" aktiv; es schließt nur noch.
			created = true;
		}
		page++;
		showPage();
		return 1;
	}
	imcore::VirtualServer result() const {
		imcore::VirtualServer vs;
		vs.displayName = trimStr(nameField->getText().text());
		vs.domain = lowerStr(trimStr(domainField->getText().text()));
		vs.web = siteBox->getCurrentItem() == 0;
		vs.home = homeCheck->getCheck();
		vs.enabled = true;
		return vs;
	}
	bool wasCreated() const { return created; }
	virtual ~ImServerWizard() { delete watermark; delete header; delete boldFont; }
};
FXDEFMAP(ImServerWizard) ImServerWizardMap[] = {
	FXMAPFUNC(SEL_COMMAND, ImServerWizard::ID_BACK, ImServerWizard::onBack),
	FXMAPFUNC(SEL_COMMAND, ImServerWizard::ID_NEXT, ImServerWizard::onNext),
};
FXIMPLEMENT(ImServerWizard, FXDialogBox, ImServerWizardMap, ARRAYNUMBER(ImServerWizardMap))

// ---------------------------------------------------------------------
// Eigenschaften eines virtuellen Instant Messaging-Servers
// ---------------------------------------------------------------------
class ImServerProps : public FXDialogBox {
	FXDECLARE(ImServerProps)
private:
	FXTextField* nameField = nullptr;
	FXListBox* siteBox = nullptr;
	FXCheckButton* homeCheck = nullptr;
	FXLabel* certLabel = nullptr;
	FXIcon* bigIcon = nullptr;
	imcore::VirtualServer vs;
	bool renewCert = false;
protected:
	ImServerProps() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST, ID_RENEW };
	ImServerProps(FXWindow* owner, const imcore::VirtualServer& v)
		: FXDialogBox(owner, FXString("Eigenschaften von ") + v.displayName.c_str(), DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,470,0), vs(v) {
		bigIcon = new FXPNGIcon(getApp(), resico_ex_imvs32, IMAGE_NEAREST);
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8, 0,8);
		FXTabBook* tabs = new FXTabBook(main, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		new FXTabItem(tabs, "Allgemein");
		FXVerticalFrame* g = new FXVerticalFrame(tabs, FRAME_RAISED | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,8);
		FXHorizontalFrame* top = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,0);
		new FXLabel(top, FXString::null, bigIcon, LAYOUT_CENTER_Y);
		nameField = new FXTextField(top, 30, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
		nameField->setText(vs.displayName.c_str());
		new FXHorizontalSeparator(g, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		FXMatrix* m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,6);
		new FXLabel(m, "DNS-Domänenname:", NULL, JUSTIFY_LEFT);
		FXTextField* dom = new FXTextField(m, 28, NULL, 0, FRAME_SUNKEN | FRAME_THICK | TEXTFIELD_READONLY | LAYOUT_FILL_X);
		dom->setText(vs.domain.c_str());
		dom->setBackColor(getApp()->getBaseColor());
		new FXLabel(m, "Anschluss:", NULL, JUSTIFY_LEFT);
		new FXLabel(m, FXStringVal(imcore::CLIENT_PORT), NULL, JUSTIFY_LEFT);
		new FXLabel(m, "&Website:", NULL, JUSTIFY_LEFT);
		siteBox = new FXListBox(m, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LISTBOX_NORMAL);
		siteBox->appendItem("Standardwebsite");
		siteBox->appendItem("(Keine)");
		siteBox->setNumVisible(2);
		siteBox->setCurrentItem(vs.web ? 0 : 1);
		new FXLabel(m, "Status:", NULL, JUSTIFY_LEFT);
		new FXLabel(m, vs.enabled ? "Wird ausgeführt" : "Beendet", NULL, JUSTIFY_LEFT);
		homeCheck = new FXCheckButton(g, "Das &Führen von Benutzerkonten für diesen Server zulassen.");
		homeCheck->setCheck(vs.home);
		FXGroupBox* cg = new FXGroupBox(g, "Zertifikat", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,4,8);
		certLabel = new FXLabel(cg, FXString("/etc/prosody/certs/") + vs.domain.c_str() + ".crt", NULL, JUSTIFY_LEFT);
		new FXButton(cg, "Zertifikat &neu ausstellen", NULL, this, ID_RENEW, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_RIGHT, 0,0,0,0, 10,10,3,3);
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,80,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,80,0, 4,4,3,3);
	}
	virtual void create() { FXDialogBox::create(); bigIcon->create(); }
	long onOk(FXObject*, FXSelector, void*) {
		if (trimStr(nameField->getText().text()).empty()) {
			ice2kui::error(this, MBOX_OK, "Eigenschaften", "Geben Sie einen Anzeigenamen ein.");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	long onRenew(FXObject*, FXSelector, void*) {
		renewCert = true;
		certLabel->setText(FXString("/etc/prosody/certs/") + vs.domain.c_str() + ".crt (wird mit OK neu ausgestellt)");
		return 1;
	}
	imcore::VirtualServer result() const {
		imcore::VirtualServer r = vs;
		r.displayName = trimStr(nameField->getText().text());
		r.web = siteBox->getCurrentItem() == 0;
		r.home = homeCheck->getCheck();
		return r;
	}
	bool renew() const { return renewCert; }
	virtual ~ImServerProps() { delete bigIcon; }
};
FXDEFMAP(ImServerProps) ImServerPropsMap[] = {
	FXMAPFUNC(SEL_COMMAND, ImServerProps::ID_OK, ImServerProps::onOk),
	FXMAPFUNC(SEL_COMMAND, ImServerProps::ID_RENEW, ImServerProps::onRenew),
};
FXIMPLEMENT(ImServerProps, FXDialogBox, ImServerPropsMap, ARRAYNUMBER(ImServerPropsMap))

// Benutzerkonto anlegen bzw. Kennwort festlegen
class AccountDialog : public FXDialogBox {
	FXDECLARE(AccountDialog)
private:
	FXTextField *userField = nullptr, *pw1 = nullptr, *pw2 = nullptr;
protected:
	AccountDialog() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST };
	AccountDialog(FXWindow* owner, const std::string& domain, const std::string& user)
		: FXDialogBox(owner, user.empty() ? "Neues Benutzerkonto" : "Kennwort festlegen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,380,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,8);
		new FXLabel(main, user.empty()
			? FXString("Benutzerkonto für Instant Messaging auf ") + domain.c_str() + ":"
			: FXString("Neues Kennwort für ") + user.c_str() + "@" + domain.c_str() + ":", NULL, JUSTIFY_LEFT);
		FXMatrix* m = new FXMatrix(main, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 12,6);
		new FXLabel(m, "&Benutzername:", NULL, JUSTIFY_LEFT);
		userField = new FXTextField(m, 24, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		if (!user.empty()) { userField->setText(user.c_str()); userField->disable(); }
		new FXLabel(m, "&Kennwort:", NULL, JUSTIFY_LEFT);
		pw1 = new FXTextField(m, 24, NULL, 0, FRAME_SUNKEN | FRAME_THICK | TEXTFIELD_PASSWD | LAYOUT_FILL_X);
		new FXLabel(m, "Kennwort &bestätigen:", NULL, JUSTIFY_LEFT);
		pw2 = new FXTextField(m, 24, NULL, 0, FRAME_SUNKEN | FRAME_THICK | TEXTFIELD_PASSWD | LAYOUT_FILL_X);
		FXHorizontalFrame* btnf = new FXHorizontalFrame(main, LAYOUT_FILL_X, 0,0,0,0, 0,0,6,0, 6,0);
		new FXFrame(btnf, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		new FXButton(btnf, "OK", NULL, this, ID_OK, BUTTON_NORMAL | BUTTON_DEFAULT | BUTTON_INITIAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,80,0, 4,4,3,3);
		new FXButton(btnf, "Abbrechen", NULL, this, FXDialogBox::ID_CANCEL, BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,80,0, 4,4,3,3);
	}
	long onOk(FXObject*, FXSelector, void*) {
		if (userField->isEnabled() && !imcore::validUser(user())) {
			ice2kui::error(this, MBOX_OK, getTitle().text(), "Der Benutzername darf nur Buchstaben, Ziffern, Punkt,\nBindestrich und Unterstrich enthalten.");
			return 1;
		}
		if (pw1->getText().empty()) { ice2kui::error(this, MBOX_OK, getTitle().text(), "Geben Sie ein Kennwort ein."); return 1; }
		if (pw1->getText() != pw2->getText()) {
			ice2kui::error(this, MBOX_OK, getTitle().text(), "Die Kennwörter stimmen nicht überein.");
			return 1;
		}
		return handle(this, FXSEL(SEL_COMMAND, ID_ACCEPT), NULL);
	}
	std::string user() const { return lowerStr(trimStr(userField->getText().text())); }
	std::string password() const { return pw1->getText().text(); }
	virtual ~AccountDialog() {}
};
FXDEFMAP(AccountDialog) AccountDialogMap[] = {
	FXMAPFUNC(SEL_COMMAND, AccountDialog::ID_OK, AccountDialog::onOk),
};
FXIMPLEMENT(AccountDialog, FXDialogBox, AccountDialogMap, ARRAYNUMBER(AccountDialogMap))

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
enum NodeKind {
	NK_ROOT, NK_GLOBAL, NK_MSGFORMAT, NK_MSGDELIVERY, NK_IMSETTINGS,
	NK_RECIPIENTS, NK_RECIPPOLICY, NK_ADDRLISTS, NK_GALS, NK_OALS, NK_RUS, NK_DETAILTPL, NK_ADDRTPL,
	NK_SERVERS, NK_SERVER, NK_PROTOCOLS, NK_PROTO, NK_PROTOVS, NK_HTTPVS, NK_VDIR,
	NK_IM, NK_IMVS, NK_X400, NK_QUEUES, NK_SG, NK_STORE,
	NK_CONNECTORS, NK_TOOLS, NK_SRS, NK_MSGSTATUS, NK_MONITOR, NK_FOLDERS, NK_PUBFOLDERS
};

struct NodeRef {
	NodeKind kind = NK_ROOT;
	std::string key;
	bool operator==(const NodeRef& o) const { return kind == o.kind && key == o.key; }
};

// Protokoll -> freier Dienst
struct ProtoBackend { const char* proto; const char* vsName; const char* product; const char* unit; const char* pkg; };
static const ProtoBackend PROTOS[] = {
	{ "HTTP",  "Virtueller Exchange-Server",          "SOGo (Outlook Web Access)", "sogo",    "sogo" },
	{ "IMAP4", "Virtueller Standardserver für IMAP4", "Dovecot",                   "dovecot", "dovecot-imapd" },
	{ "NNTP",  "Virtueller Standardserver für NNTP",  "INN2",                      "inn2",    "inn2" },
	{ "POP3",  "Virtueller Standardserver für POP3",  "Dovecot",                   "dovecot", "dovecot-pop3d" },
	{ "SMTP",  "Virtueller Standardserver für SMTP",  "Postfix",                   "postfix", "postfix" },
};

static const ProtoBackend* backendFor(const std::string& proto) {
	for (auto& p : PROTOS) if (proto == p.proto) return &p;
	return nullptr;
}

class ExAdminWindow : public FXMainWindow {
	FXDECLARE(ExAdminWindow)
private:
	FXTreeList* tree = nullptr;
	FXIconList* list = nullptr;
	FXLabel* listTitle = nullptr;
	FXLabel *status1 = nullptr, *status2 = nullptr;
	FXVerticalFrame* treePane = nullptr;
	FXMenuPane* actionPane = nullptr;
	std::vector<std::unique_ptr<FXMenuPane>> tempPanes;
	std::map<std::string, FXIcon*> icons;
	std::map<FXTreeItem*, NodeRef> nodes;
	std::vector<NodeRef> listRefs;                   // Listeneintrag -> Knoten (wenn es einer ist)
	std::vector<imcore::VirtualServer> imServers;
	std::vector<imcore::Account> shownAccounts;      // Liste beim virtuellen IM-Server
	std::vector<NodeRef> history;
	int historyPos = -1;
	bool navigating = false;
	bool prosodyAsked = false;
	imcore::Paths paths;
	std::string org, server;
protected:
	ExAdminWindow() {}
public:
	enum {
		ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_BACK, ID_FORWARD, ID_UP, ID_TOGGLETREE,
		ID_PROPERTIES, ID_REFRESH, ID_EXPORT, ID_HELP, ID_ABOUT, ID_QUIT,
		ID_NEW_IMVS, ID_START, ID_STOP, ID_DELETE, ID_NEW_ACCOUNT, ID_SET_PASSWORD, ID_DEL_ACCOUNT,
		ID_VIEW_BIG, ID_VIEW_SMALL, ID_VIEW_LIST, ID_VIEW_DETAILS, ID_ACTIONMENU
	};
	ExAdminWindow(FXApp* a);
	virtual void create();
	long onTree(FXObject*, FXSelector, void*);
	long onTreeRight(FXObject*, FXSelector, void*);
	long onListRight(FXObject*, FXSelector, void*);
	long onListDouble(FXObject*, FXSelector, void*);
	long onBack(FXObject*, FXSelector, void*);
	long onForward(FXObject*, FXSelector, void*);
	long onUp(FXObject*, FXSelector, void*);
	long onToggleTree(FXObject*, FXSelector, void*);
	long onProperties(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*);
	long onExport(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	long onQuit(FXObject*, FXSelector, void*);
	long onNewImvs(FXObject*, FXSelector, void*);
	long onStartStop(FXObject*, FXSelector, void*);
	long onDelete(FXObject*, FXSelector, void*);
	long onNewAccount(FXObject*, FXSelector, void*);
	long onSetPassword(FXObject*, FXSelector, void*);
	long onDelAccount(FXObject*, FXSelector, void*);
	long onView(FXObject*, FXSelector, void*);
	long onActionMenu(FXObject*, FXSelector, void*);

	FXIcon* ico(const char* name) { return icons[name]; }
	void reload();
	void buildTree();
	void showFor(FXTreeItem* item);
	NodeRef current();
	NodeRef target();                     // ausgewählter Listeneintrag, sonst Baumknoten
	FXTreeItem* findItem(const NodeRef& r);
	bool select(const NodeRef& r);
	const imcore::VirtualServer* imServer(const std::string& domain);
	void fillActions(FXMenuPane* pane, const NodeRef& r, bool accountSelected);
	void popup(FXint x, FXint y, const NodeRef& r, bool accountSelected);
	bool ensureProsody();
	bool requireRoot();
	void setStatus(const FXString& a, const FXString& b = "") { status1->setText(FXString(" ") + a); status2->setText(b); }
	virtual ~ExAdminWindow() {}
};

FXDEFMAP(ExAdminWindow) ExAdminWindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, ExAdminWindow::ID_TREE, ExAdminWindow::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, ExAdminWindow::ID_TREE, ExAdminWindow::onTreeRight),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, ExAdminWindow::ID_LIST, ExAdminWindow::onListRight),
	FXMAPFUNC(SEL_DOUBLECLICKED, ExAdminWindow::ID_LIST, ExAdminWindow::onListDouble),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_BACK, ExAdminWindow::onBack),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_FORWARD, ExAdminWindow::onForward),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_UP, ExAdminWindow::onUp),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_TOGGLETREE, ExAdminWindow::onToggleTree),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_PROPERTIES, ExAdminWindow::onProperties),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_REFRESH, ExAdminWindow::onRefresh),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_EXPORT, ExAdminWindow::onExport),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_HELP, ExAdminWindow::onAbout),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_ABOUT, ExAdminWindow::onAbout),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_QUIT, ExAdminWindow::onQuit),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_NEW_IMVS, ExAdminWindow::onNewImvs),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_START, ExAdminWindow::onStartStop),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_STOP, ExAdminWindow::onStartStop),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_DELETE, ExAdminWindow::onDelete),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_NEW_ACCOUNT, ExAdminWindow::onNewAccount),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_SET_PASSWORD, ExAdminWindow::onSetPassword),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_DEL_ACCOUNT, ExAdminWindow::onDelAccount),
	FXMAPFUNCS(SEL_COMMAND, ExAdminWindow::ID_VIEW_BIG, ExAdminWindow::ID_VIEW_DETAILS, ExAdminWindow::onView),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_ACTIONMENU, ExAdminWindow::onActionMenu),
};
FXIMPLEMENT(ExAdminWindow, FXMainWindow, ExAdminWindowMap, ARRAYNUMBER(ExAdminWindowMap))

ExAdminWindow::ExAdminWindow(FXApp* a)
	: FXMainWindow(a, CAPTION, NULL, NULL, DECOR_ALL, 0,0, 1000,680) {
	// Symbole aus exadmin.dll (Exchange 2000 SP3, deutsch); die Ordner aus dem
	// Bildschirmfoto des Originals.
	struct { const char* n; const unsigned char* d; } table[] = {
		{ "root", resico_ex_root }, { "global", resico_ex_global }, { "msgformat", resico_ex_msgformat },
		{ "msgdelivery", resico_ex_msgdelivery }, { "imsettings", resico_ex_imsettings },
		{ "recipients", resico_ex_recipients }, { "recippolicy", resico_ex_recippolicy },
		{ "addrlist", resico_ex_addrlist }, { "folder", resico_ex_folder }, { "template", resico_ex_template },
		{ "servers", resico_ex_servers }, { "server", resico_ex_server }, { "protocols", resico_ex_protocols },
		{ "protofolder", resico_ex_protofolder }, { "httpvs", resico_ex_httpvs }, { "vdir", resico_ex_vdir },
		{ "imap4", resico_ex_imap4 }, { "nntp", resico_ex_nntp }, { "pop3", resico_ex_pop3 }, { "smtp", resico_ex_smtp },
		{ "imcontainer", resico_ex_imcontainer }, { "imvs", resico_ex_imvs }, { "x400", resico_ex_x400 },
		{ "queues", resico_ex_queues }, { "storagegroup", resico_ex_storagegroup }, { "mbxstore", resico_ex_mbxstore },
		{ "pubstore", resico_ex_pubstore }, { "connectors", resico_ex_connectors }, { "tools", resico_ex_tools },
		{ "srs", resico_ex_srs }, { "msgstatus", resico_ex_msgstatus }, { "folders", resico_ex_folders },
		{ "publicfolders", resico_ex_publicfolders }, { "user", resico_ex_user },
	};
	for (auto& t : table) icons[t.n] = new FXPNGIcon(a, t.d, IMAGE_NEAREST);
	setMiniIcon(icons["root"]);
	setIcon(new FXPNGIcon(a, resico_ex_root32, IMAGE_NEAREST));

	org = organisationName();
	server = upper(shortHost());

	// Menüzeile der Konsole (MMC): Konsole, Fenster, ?
	FXMenuBar* consoleBar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	FXMenuPane* konsole = new FXMenuPane(this);
	new FXMenuTitle(consoleBar, "&Konsole", NULL, konsole);
	new FXMenuCommand(konsole, "&Beenden", NULL, this, ID_QUIT);
	FXMenuPane* fenster = new FXMenuPane(this);
	new FXMenuTitle(consoleBar, "&Fenster", NULL, fenster);
	new FXMenuCommand(fenster, "&1 Exchange System-Manager", NULL, NULL, 0);
	FXMenuPane* hilfe = new FXMenuPane(this);
	new FXMenuTitle(consoleBar, "&?", NULL, hilfe);
	new FXMenuCommand(hilfe, "&Hilfethemen", NULL, this, ID_HELP);
	new FXMenuSeparator(hilfe);
	new FXMenuCommand(hilfe, "&Info über Exchange System-Manager...", NULL, this, ID_ABOUT);

	// Zweite Zeile: Vorgang, Ansicht und die Schaltflächen
	FXToolBar* bar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED, 0,0,0,0, 3,3,1,1, 0,0);
	FXMenuBar* snapBar = new FXMenuBar(bar, LAYOUT_LEFT | LAYOUT_CENTER_Y, 0,0,0,0, 0,0,0,0, 0,0);
	actionPane = new FXMenuPane(this);
	new FXMenuTitle(snapBar, "&Vorgang", NULL, actionPane);
	FXMenuPane* ansicht = new FXMenuPane(this);
	new FXMenuTitle(snapBar, "&Ansicht", NULL, ansicht);
	new FXMenuCommand(ansicht, "&Große Symbole", NULL, this, ID_VIEW_BIG);
	new FXMenuCommand(ansicht, "&Kleine Symbole", NULL, this, ID_VIEW_SMALL);
	new FXMenuCommand(ansicht, "&Liste", NULL, this, ID_VIEW_LIST);
	new FXMenuCommand(ansicht, "&Details", NULL, this, ID_VIEW_DETAILS);
	new FXMenuSeparator(ansicht);
	new FXMenuCommand(ansicht, "&Konsolenstruktur ein/aus", NULL, this, ID_TOGGLETREE);
	new FXMenuCommand(ansicht, "A&ktualisieren", NULL, this, ID_REFRESH);
	new FXVerticalSeparator(bar, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0,0,0,0, 6,6,2,2);
	auto gif = [&](const unsigned char* d) { return new FXGIFIcon(getApp(), d); };
	auto tb = [&](const char* tip, FXIcon* ic, FXSelector sel) {
		new FXButton(bar, tip, ic, this, sel, BUTTON_TOOLBAR | FRAME_RAISED | LAYOUT_CENTER_Y, 0,0,0,0, 3,3,3,3);
	};
	tb("\tZurück", gif(resico_mmc_back), ID_BACK);
	tb("\tVorwärts", gif(resico_mmc_forward), ID_FORWARD);
	new FXVerticalSeparator(bar, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0,0,0,0, 4,4,2,2);
	tb("\tEine Ebene nach oben", gif(resico_mmc_up), ID_UP);
	tb("\tKonsolenstruktur ein/aus", gif(resico_mmc_contree), ID_TOGGLETREE);
	new FXVerticalSeparator(bar, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0,0,0,0, 4,4,2,2);
	tb("\tEigenschaften", gif(resico_mmc_properties), ID_PROPERTIES);
	tb("\tAktualisieren", gif(resico_mmc_refresh), ID_REFRESH);
	tb("\tListe exportieren", gif(resico_mmc_export), ID_EXPORT);
	new FXVerticalSeparator(bar, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0,0,0,0, 4,4,2,2);
	tb("\tHilfe", gif(resico_mmc_help), ID_HELP);
	new FXToolTip(getApp());

	// Statusleiste mit drei Feldern wie in der MMC
	FXHorizontalFrame* sb = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X, 0,0,0,0, 0,0,2,0, 2,0);
	status1 = new FXLabel(sb, " ", NULL, FRAME_SUNKEN | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 2,2,1,1);
	status2 = new FXLabel(sb, "", NULL, FRAME_SUNKEN | LAYOUT_FIX_WIDTH | JUSTIFY_LEFT, 0,0,220,0, 2,2,1,1);
	new FXLabel(sb, "", NULL, FRAME_SUNKEN | LAYOUT_FIX_WIDTH, 0,0,80,0, 2,2,1,1);

	FXSplitter* splitter = new FXSplitter(this, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
	// Links: Reiter "Struktur" mit dem Baum
	treePane = new FXVerticalFrame(splitter, LAYOUT_FILL_Y | LAYOUT_FIX_WIDTH, 0,0,310,0, 0,0,0,0, 0,0);
	FXTabBook* tabs = new FXTabBook(treePane, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	new FXTabItem(tabs, "Struktur", NULL);
	FXPacker* treeframe = new FXPacker(tabs, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	tree = new FXTreeList(treeframe, this, ID_TREE,
	                      LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
	// Rechts: Titel des Knotens über der Liste
	FXVerticalFrame* right = new FXVerticalFrame(splitter, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,2);
	listTitle = new FXLabel(right, " ", NULL, FRAME_RAISED | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,3,3);
	FXPacker* listframe = new FXPacker(right, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new FXIconList(listframe, this, ID_LIST, ICONLIST_DETAILED | ICONLIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
}

void ExAdminWindow::create() {
	FXMainWindow::create();
	for (auto& i : icons) i.second->create();
	reload();
	show(PLACEMENT_SCREEN);
}

const imcore::VirtualServer* ExAdminWindow::imServer(const std::string& domain) {
	for (auto& v : imServers) if (v.domain == domain) return &v;
	return nullptr;
}

void ExAdminWindow::reload() {
	NodeRef sel = current();
	getApp()->beginWaitCursor();
	imServers = imcore::listServers(rootRunner, paths);
	getApp()->endWaitCursor();
	buildTree();
	if (!select(sel)) select(NodeRef());
}

// Baum wie im Original (Bildschirmfoto des deutschen Exchange 2000):
// Texte aus exadmin.dll.
void ExAdminWindow::buildTree() {
	std::vector<NodeRef> expanded;
	for (auto& n : nodes) if (n.first->isExpanded()) expanded.push_back(n.second);
	tree->clearItems();
	nodes.clear();
	auto add = [&](FXTreeItem* parent, const FXString& text, const char* icon, NodeKind k, const std::string& key = "") {
		FXTreeItem* it = tree->appendItem(parent, text, ico(icon), ico(icon));
		nodes[it] = NodeRef{ k, key };
		return it;
	};
	FXTreeItem* root = add(NULL, FXString(org.c_str()) + " (Exchange)", "root", NK_ROOT);

	FXTreeItem* global = add(root, "Globale Einstellungen", "global", NK_GLOBAL);
	add(global, "Internet-Nachrichtenformate", "msgformat", NK_MSGFORMAT);
	add(global, "Nachrichtenübermittlung", "msgdelivery", NK_MSGDELIVERY);
	add(global, "Einstellungen von Instant Messaging", "imsettings", NK_IMSETTINGS);

	FXTreeItem* recip = add(root, "Empfänger", "recipients", NK_RECIPIENTS);
	add(recip, "Empfängerrichtlinien", "recippolicy", NK_RECIPPOLICY);
	add(recip, "Alle Adresslisten", "addrlist", NK_ADDRLISTS);
	add(recip, "Alle Globalen Adresslisten", "addrlist", NK_GALS);
	add(recip, "Offlineadresslisten", "folder", NK_OALS);
	add(recip, "Empfängeraktualisierungsdienste", "folder", NK_RUS);
	add(recip, "Detailvorlagen", "template", NK_DETAILTPL);
	add(recip, "Adressvorlagen", "template", NK_ADDRTPL);

	FXTreeItem* servers = add(root, "Server", "servers", NK_SERVERS);
	FXTreeItem* srv = add(servers, server.c_str(), "server", NK_SERVER);
	FXTreeItem* protos = add(srv, "Protokolle", "protocols", NK_PROTOCOLS);
	for (auto& p : PROTOS) {
		FXTreeItem* pf = add(protos, p.proto, "protofolder", NK_PROTO, p.proto);
		std::string proto = p.proto;
		const char* vi = proto == "HTTP" ? "httpvs" : proto == "IMAP4" ? "imap4" : proto == "NNTP" ? "nntp" : proto == "POP3" ? "pop3" : "smtp";
		FXTreeItem* vs = add(pf, p.vsName, vi, proto == "HTTP" ? NK_HTTPVS : NK_PROTOVS, proto);
		if (proto == "HTTP") {
			add(vs, "Exadmin", "vdir", NK_VDIR, "Exadmin");
			add(vs, "Exchange", "vdir", NK_VDIR, "Exchange");
			add(vs, "public", "vdir", NK_VDIR, "public");
		}
		if (proto == "SMTP") {
			// Instant Messaging (RVP) steht im Original zwischen SMTP und X.400.
			FXTreeItem* im = add(protos, "Instant Messaging (RVP)", "imcontainer", NK_IM);
			for (auto& v : imServers)
				add(im, FXString(v.displayName.c_str()) + (v.enabled ? "" : " (Beendet)"), "imvs", NK_IMVS, v.domain);
			FXTreeItem* x400 = add(protos, "X.400", "x400", NK_X400);
			add(x400, "Warteschlangen", "queues", NK_QUEUES);
		}
	}
	FXTreeItem* sg = add(srv, "Erste Speichergruppe", "storagegroup", NK_SG);
	add(sg, FXString("Postfachspeicher (") + server.c_str() + ")", "mbxstore", NK_STORE, "mailbox");
	add(sg, FXString("Informationsspeicher für Öffentliche Ordner (") + server.c_str() + ")", "pubstore", NK_STORE, "public");

	add(root, "Connectors", "connectors", NK_CONNECTORS);
	FXTreeItem* tools = add(root, "Extras", "tools", NK_TOOLS);
	add(tools, "Standortreplikationsdienste", "srs", NK_SRS);
	add(tools, "Nachrichtenstatus", "msgstatus", NK_MSGSTATUS);
	add(tools, "Überwachung und Status", "folder", NK_MONITOR);
	FXTreeItem* folders = add(root, "Ordner", "folders", NK_FOLDERS);
	add(folders, "Öffentliche Ordner", "publicfolders", NK_PUBFOLDERS);

	// Wie im Original: nur der Stamm ist aufgeklappt; beim Neuaufbau
	// (Aktualisieren) bleibt aufgeklappt, was der Benutzer aufgeklappt hat.
	tree->expandTree(root);
	for (auto& n : nodes)
		if (std::find(expanded.begin(), expanded.end(), n.second) != expanded.end()) tree->expandTree(n.first);
}

NodeRef ExAdminWindow::current() {
	auto it = nodes.find(tree->getCurrentItem());
	return it == nodes.end() ? NodeRef() : it->second;
}

NodeRef ExAdminWindow::target() {
	int idx = list->getCurrentItem();
	if (idx >= 0 && list->isItemSelected(idx) && idx < (int)listRefs.size() && !listRefs[idx].key.empty() &&
	    listRefs[idx].kind == NK_IMVS)
		return listRefs[idx];
	return current();
}

FXTreeItem* ExAdminWindow::findItem(const NodeRef& r) {
	for (auto& n : nodes) if (n.second == r) return n.first;
	return nullptr;
}

bool ExAdminWindow::select(const NodeRef& r) {
	FXTreeItem* it = findItem(r);
	if (!it) return false;
	for (FXTreeItem* p = it->getParent(); p; p = p->getParent()) tree->expandTree(p);
	tree->setCurrentItem(it);
	tree->selectItem(it);
	tree->makeItemVisible(it);
	showFor(it);
	return true;
}

void ExAdminWindow::showFor(FXTreeItem* item) {
	while (list->getNumHeaders() > 0) list->removeHeader(0);
	list->clearItems();
	listRefs.clear();
	shownAccounts.clear();
	if (!item) return;
	NodeRef r = nodes.count(item) ? nodes[item] : NodeRef();
	listTitle->setText(FXString(" ") + item->getText());
	if (!navigating) {
		if (historyPos < 0 || !(history[historyPos] == r)) {
			history.resize(historyPos + 1);
			history.push_back(r);
			historyPos = (int)history.size() - 1;
		}
	}
	// Vorgang-Menü passend zum Knoten
	while (actionPane->numChildren() > 0) delete actionPane->getFirst();
	tempPanes.clear();
	fillActions(actionPane, r, false);
	actionPane->create();

	if (r.kind == NK_IM) {
		list->appendHeader("Name", NULL, 360);
		for (auto& v : imServers) {
			FXString name = FXString(v.displayName.c_str()) + (v.enabled ? "" : " (Beendet)");
			if (!v.managed) name += " -- nicht von ice2k verwaltet";
			list->appendItem(name, ico("imvs"), ico("imvs"));
			listRefs.push_back(NodeRef{ NK_IMVS, v.domain });
		}
		setStatus(FXStringVal((FXint)imServers.size()) + " virtuelle(r) Server",
		          FXString(" Prosody: ") + serviceStateText("prosody"));
		return;
	}
	if (r.kind == NK_IMVS) {
		const imcore::VirtualServer* v = imServer(r.key);
		list->appendHeader("Benutzerkonto", NULL, 200);
		list->appendHeader("Instant Messaging-Adresse", NULL, 300);
		if (!v) return;
		if (!v->home) {
			setStatus(FXString(v->domain.c_str()) + " ist kein Stammserver und führt keine Benutzerkonten (nur Gastzugänge).",
			          FXString(" Prosody: ") + serviceStateText("prosody"));
			return;
		}
		getApp()->beginWaitCursor();
		shownAccounts = imcore::listAccounts(rootRunner, paths, v->domain);
		getApp()->endWaitCursor();
		for (auto& a : shownAccounts)
			list->appendItem(FXString(a.user.c_str()) + "\t" + a.jid.c_str(), ico("user"), ico("user"));
		setStatus(FXString(v->domain.c_str()) + ", Anschluss " + FXStringVal(imcore::CLIENT_PORT) +
		          (v->enabled ? "" : " -- beendet") + ",  " + FXStringVal((FXint)shownAccounts.size()) + " Benutzerkonto/-konten",
		          FXString(" Prosody: ") + serviceStateText("prosody"));
		return;
	}
	if (r.kind == NK_PROTOVS || r.kind == NK_HTTPVS) {
		const ProtoBackend* b = backendFor(r.key);
		list->appendHeader("Name", NULL, 200);
		list->appendHeader("Wert", NULL, 380);
		if (b) {
			list->appendItem(FXString("Dienst\t") + b->product, ico("server"), ico("server"));
			list->appendItem(FXString("Systemdienst\t") + b->unit + ".service", ico("server"), ico("server"));
			list->appendItem(FXString("Status\t") + serviceStateText(b->unit), ico("server"), ico("server"));
			list->appendItem(FXString("Paket\t") + b->pkg, ico("server"), ico("server"));
			setStatus(FXString("Die Verwaltung von ") + b->product + " folgt in einer späteren Version.");
		}
		return;
	}
	// Container: Unterknoten als Liste, wie in der MMC.
	list->appendHeader("Name", NULL, 360);
	int n = 0;
	for (FXTreeItem* c = item->getFirst(); c; c = c->getNext(), n++) {
		list->appendItem(c->getText(), (FXIcon*)c->getClosedIcon(), (FXIcon*)c->getClosedIcon());
		listRefs.push_back(nodes[c]);
	}
	if (n > 0) setStatus(FXStringVal(n) + " Objekt(e)");
	else setStatus("Dieser Bereich wird von ice2k noch nicht verwaltet.");
}

void ExAdminWindow::fillActions(FXMenuPane* pane, const NodeRef& r, bool accountSelected) {
	auto viewMenu = [&]() {
		tempPanes.emplace_back(new FXMenuPane(this));
		FXMenuPane* v = tempPanes.back().get();
		new FXMenuCommand(v, "&Große Symbole", NULL, this, ID_VIEW_BIG);
		new FXMenuCommand(v, "&Kleine Symbole", NULL, this, ID_VIEW_SMALL);
		new FXMenuCommand(v, "&Liste", NULL, this, ID_VIEW_LIST);
		new FXMenuCommand(v, "&Details", NULL, this, ID_VIEW_DETAILS);
		new FXMenuCascade(pane, "&Ansicht", NULL, v);
		FXMenuCommand* nw = new FXMenuCommand(pane, "&Neues Fenster", NULL, NULL, 0);
		nw->disable();
	};
	auto tail = [&](bool props) {
		new FXMenuSeparator(pane);
		new FXMenuCommand(pane, "A&ktualisieren", NULL, this, ID_REFRESH);
		new FXMenuCommand(pane, "Liste &exportieren...", NULL, this, ID_EXPORT);
		new FXMenuSeparator(pane);
		FXMenuCommand* p = new FXMenuCommand(pane, "&Eigenschaften", NULL, this, ID_PROPERTIES);
		if (!props) p->disable();
		new FXMenuSeparator(pane);
		new FXMenuCommand(pane, "&Hilfedatei anzeigen", NULL, this, ID_HELP);
	};
	if (accountSelected) {
		new FXMenuCommand(pane, "&Kennwort festlegen...", NULL, this, ID_SET_PASSWORD);
		new FXMenuSeparator(pane);
		new FXMenuCommand(pane, "&Löschen", NULL, this, ID_DEL_ACCOUNT);
		new FXMenuSeparator(pane);
		new FXMenuCommand(pane, "A&ktualisieren", NULL, this, ID_REFRESH);
		return;
	}
	if (r.kind == NK_IM) {
		tempPanes.emplace_back(new FXMenuPane(this));
		FXMenuPane* neu = tempPanes.back().get();
		new FXMenuCommand(neu, "&Virtueller Instant Messaging-Server...", NULL, this, ID_NEW_IMVS);
		new FXMenuCascade(pane, "&Neu", NULL, neu);
		new FXMenuSeparator(pane);
		viewMenu();
		tail(false);
		return;
	}
	if (r.kind == NK_IMVS) {
		const imcore::VirtualServer* v = imServer(r.key);
		bool managed = v && v->managed;
		FXMenuCommand* s1 = new FXMenuCommand(pane, "&Starten", NULL, this, ID_START);
		FXMenuCommand* s2 = new FXMenuCommand(pane, "&Beenden", NULL, this, ID_STOP);
		if (!managed || v->enabled) s1->disable();
		if (!managed || !v->enabled) s2->disable();
		new FXMenuSeparator(pane);
		FXMenuCommand* na = new FXMenuCommand(pane, "Neues Benutzer&konto...", NULL, this, ID_NEW_ACCOUNT);
		if (!v || !v->home) na->disable();
		new FXMenuSeparator(pane);
		viewMenu();
		new FXMenuSeparator(pane);
		FXMenuCommand* del = new FXMenuCommand(pane, "&Löschen", NULL, this, ID_DELETE);
		if (!managed) del->disable();
		tail(managed);
		return;
	}
	viewMenu();
	tail(false);
}

void ExAdminWindow::popup(FXint x, FXint y, const NodeRef& r, bool accountSelected) {
	FXMenuPane menu(this);
	fillActions(&menu, r, accountSelected);
	menu.create();
	for (auto& p : tempPanes) p->create();
	menu.popup(NULL, x, y);
	getApp()->runModalWhileShown(&menu);
	// Das Vorgang-Menü wieder zum Baumknoten passend aufbauen
	while (actionPane->numChildren() > 0) delete actionPane->getFirst();
	tempPanes.clear();
	fillActions(actionPane, current(), false);
	actionPane->create();
}

long ExAdminWindow::onActionMenu(FXObject*, FXSelector, void*) { return 1; }

long ExAdminWindow::onTree(FXObject*, FXSelector, void*) { showFor(tree->getCurrentItem()); return 1; }

long ExAdminWindow::onTreeRight(FXObject*, FXSelector, void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	FXTreeItem* it = tree->getItemAt(ev->win_x, ev->win_y);
	if (it && it != tree->getCurrentItem()) {
		tree->setCurrentItem(it);
		tree->selectItem(it);
		showFor(it);
	}
	list->killSelection();
	popup(ev->root_x, ev->root_y, current(), false);
	return 1;
}

long ExAdminWindow::onListRight(FXObject*, FXSelector, void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	FXint idx = list->getItemAt(ev->win_x, ev->win_y);
	list->killSelection();
	NodeRef r = current();
	bool account = false;
	if (idx >= 0) {
		list->setCurrentItem(idx);
		list->selectItem(idx);
		if (r.kind == NK_IMVS && idx < (int)shownAccounts.size()) account = true;
		else if (idx < (int)listRefs.size()) r = listRefs[idx];
	}
	popup(ev->root_x, ev->root_y, r, account);
	return 1;
}

long ExAdminWindow::onListDouble(FXObject*, FXSelector, void* ptr) {
	FXint idx = (FXint)(FXival)ptr;
	if (current().kind == NK_IMVS && idx >= 0 && idx < (int)shownAccounts.size()) return onSetPassword(NULL, 0, NULL);
	if (idx >= 0 && idx < (int)listRefs.size()) select(listRefs[idx]);
	return 1;
}

long ExAdminWindow::onBack(FXObject*, FXSelector, void*) {
	if (historyPos <= 0) return 1;
	navigating = true;
	select(history[--historyPos]);
	navigating = false;
	return 1;
}

long ExAdminWindow::onForward(FXObject*, FXSelector, void*) {
	if (historyPos + 1 >= (int)history.size()) return 1;
	navigating = true;
	select(history[++historyPos]);
	navigating = false;
	return 1;
}

long ExAdminWindow::onUp(FXObject*, FXSelector, void*) {
	FXTreeItem* it = tree->getCurrentItem();
	if (it && it->getParent()) select(nodes[it->getParent()]);
	return 1;
}

long ExAdminWindow::onToggleTree(FXObject*, FXSelector, void*) {
	if (treePane->shown()) treePane->hide(); else treePane->show();
	treePane->getParent()->recalc();
	return 1;
}

long ExAdminWindow::onView(FXObject*, FXSelector sel, void*) {
	FXuint style = list->getListStyle() & ~(ICONLIST_DETAILED | ICONLIST_MINI_ICONS | ICONLIST_BIG_ICONS);
	switch (FXSELID(sel)) {
	case ID_VIEW_BIG: style |= ICONLIST_BIG_ICONS; break;
	case ID_VIEW_SMALL: style |= ICONLIST_MINI_ICONS; break;
	case ID_VIEW_LIST: style |= ICONLIST_MINI_ICONS | ICONLIST_COLUMNS; break;
	default: style |= ICONLIST_DETAILED; break;
	}
	if (FXSELID(sel) != ID_VIEW_LIST) style &= ~ICONLIST_COLUMNS;
	list->setListStyle(style);
	return 1;
}

long ExAdminWindow::onRefresh(FXObject*, FXSelector, void*) { reload(); return 1; }

// "Liste exportieren": Tabulatorgetrennt wie im Original (MMC).
long ExAdminWindow::onExport(FXObject*, FXSelector, void*) {
	FXString file = FXFileDialog::getSaveFilename(this, "Liste exportieren", "liste.txt", "Text (Tabulator getrennt) (*.txt)\nAlle Dateien (*)");
	if (file.empty()) return 1;
	std::ofstream out(file.text(), std::ios::binary);
	if (!out) { ice2kui::error(this, MBOX_OK, CAPTION, "Die Datei konnte nicht geschrieben werden:\n%s", file.text()); return 1; }
	for (int h = 0; h < list->getNumHeaders(); h++) out << (h ? "\t" : "") << list->getHeaderText(h).text();
	out << "\n";
	for (int i = 0; i < list->getNumItems(); i++) out << list->getItemText(i).text() << "\n";
	return 1;
}

long ExAdminWindow::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Info über Exchange System-Manager",
		"Exchange System-Manager (ice2k)\n\n"
		"Nachbau des Exchange 2000 System-Managers. Dahinter stehen freie Dienste:\n"
		"    Instant Messaging (RVP):  Prosody (XMPP)\n"
		"    SMTP:  Postfix        POP3/IMAP4:  Dovecot\n"
		"    HTTP:  SOGo           NNTP:  INN2\n\n"
		"Bisher eingerichtet werden können die virtuellen Instant Messaging-Server.");
	return 1;
}

long ExAdminWindow::onQuit(FXObject*, FXSelector, void*) { getApp()->exit(0); return 1; }

bool ExAdminWindow::requireRoot() {
	if (g_haveRoot) return true;
	ice2kui::error(this, MBOX_OK, CAPTION, "Ohne Root-Rechte kann nichts geändert werden.");
	return false;
}

// Prosody muss installiert sein und laufen; einmal pro Sitzung nachfragen.
bool ExAdminWindow::ensureProsody() {
	svcprompt::Service s;
	s.caption = CAPTION;
	s.what = "Der Instant Messaging-Dienst (Prosody)";
	s.unit = "prosody";
	s.pkgs = { "prosody" };
	s.missingHint = "Ohne ihn gibt es keine virtuellen Instant Messaging-Server.";
	svcprobe::UnitState st = svcprobe::unitState(svcprobe::localRunner(), "prosody");
	if (st.installed() && (st.running() || prosodyAsked)) return true;
	prosodyAsked = true;
	svcprompt::Outcome o = svcprompt::ensure(this, s, rootRunner, g_haveRoot,
		[this](const char* t) { setStatus(t); });
	return o == svcprompt::Running || o == svcprompt::Started || o == svcprompt::Installed ||
	       o == svcprompt::InstalledOnly || o == svcprompt::NotRunning || o == svcprompt::Unknown;
}

long ExAdminWindow::onNewImvs(FXObject*, FXSelector, void*) {
	if (!requireRoot() || !ensureProsody()) return 1;
	std::vector<std::string> domains;
	for (auto& v : imServers) domains.push_back(v.domain);
	ImServerWizard wiz(this, domains, [this](const imcore::VirtualServer& vs, std::string& error) {
		return imcore::saveServer(rootRunner, paths, vs, error);
	});
	wiz.execute(PLACEMENT_OWNER);
	if (wiz.wasCreated()) {
		reload();
		select(NodeRef{ NK_IMVS, wiz.result().domain });
	}
	return 1;
}

long ExAdminWindow::onStartStop(FXObject*, FXSelector sel, void*) {
	NodeRef r = target();
	const imcore::VirtualServer* v = imServer(r.key);
	if (r.kind != NK_IMVS || !v || !v->managed || !requireRoot()) return 1;
	imcore::VirtualServer vs = *v;
	vs.enabled = FXSELID(sel) == ID_START;
	if (vs.enabled && !ensureProsody()) return 1;
	std::string error;
	getApp()->beginWaitCursor();
	bool ok = imcore::saveServer(rootRunner, paths, vs, error);
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	reload();
	return 1;
}

long ExAdminWindow::onDelete(FXObject*, FXSelector, void*) {
	NodeRef r = target();
	const imcore::VirtualServer* v = imServer(r.key);
	if (r.kind != NK_IMVS || !v || !v->managed || !requireRoot()) return 1;
	imcore::VirtualServer vs = *v;
	if (ice2kui::question(this, MBOX_YES_NO, CAPTION,
		"Möchten Sie den virtuellen Server \"%s\" wirklich löschen?", vs.displayName.c_str()) != MBOX_CLICKED_YES) return 1;
	bool data = false;
	if (vs.home) {
		FXuint a = ice2kui::question(this, MBOX_YES_NO, CAPTION,
			"Sollen auch die Benutzerkonten und gespeicherten Daten von \"%s\" gelöscht werden?\n\n"
			"Mit \"Nein\" bleiben sie erhalten und sind wieder da, wenn ein virtueller Server\n"
			"mit demselben Domänennamen angelegt wird.", vs.domain.c_str());
		data = a == MBOX_CLICKED_YES;
	}
	std::string error;
	if (!imcore::deleteServer(rootRunner, paths, vs, data, error)) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	if (current().kind == NK_IMVS) select(NodeRef{ NK_IM, "" });
	reload();
	return 1;
}

long ExAdminWindow::onProperties(FXObject*, FXSelector, void*) {
	NodeRef r = target();
	if (r.kind != NK_IMVS) {
		if (current().kind == NK_IMVS && list->getCurrentItem() >= 0 && list->getCurrentItem() < (int)shownAccounts.size())
			return onSetPassword(NULL, 0, NULL);
		return 1;
	}
	const imcore::VirtualServer* v = imServer(r.key);
	if (!v) return 1;
	if (!v->managed) {
		ice2kui::information(this, MBOX_OK, CAPTION,
			"Der virtuelle Server \"%s\" steht in\n%s\nund wurde nicht mit ice2k angelegt. Er wird hier nur angezeigt.",
			v->domain.c_str(), v->file.c_str());
		return 1;
	}
	ImServerProps dlg(this, *v);
	if (!dlg.execute(PLACEMENT_OWNER) || !requireRoot()) return 1;
	std::string error, source;
	getApp()->beginWaitCursor();
	bool ok = imcore::saveServer(rootRunner, paths, dlg.result(), error);
	if (ok && dlg.renew()) ok = imcore::ensureCertificate(rootRunner, paths, v->domain, true, source, error);
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	else if (dlg.renew()) {
		std::string out;
		rootRunner({ "systemctl", "reload", "prosody" }, out);
		ice2kui::information(this, MBOX_OK, CAPTION, "Das Zertifikat für %s wurde neu ausgestellt (%s).", v->domain.c_str(), source.c_str());
	}
	reload();
	return 1;
}

long ExAdminWindow::onNewAccount(FXObject*, FXSelector, void*) {
	NodeRef r = target();
	const imcore::VirtualServer* v = imServer(r.key);
	if (r.kind != NK_IMVS || !v || !v->home || !requireRoot()) return 1;
	std::string domain = v->domain;
	AccountDialog dlg(this, domain, "");
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	std::string error;
	getApp()->beginWaitCursor();
	bool ok = imcore::addAccount(rootRunner, dlg.user(), domain, dlg.password(), error);
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, "Neues Benutzerkonto", "%s", error.c_str());
	select(NodeRef{ NK_IMVS, domain });
	return 1;
}

long ExAdminWindow::onSetPassword(FXObject*, FXSelector, void*) {
	NodeRef r = current();
	int idx = list->getCurrentItem();
	if (r.kind != NK_IMVS || idx < 0 || idx >= (int)shownAccounts.size() || !requireRoot()) return 1;
	imcore::Account a = shownAccounts[idx];
	AccountDialog dlg(this, r.key, a.user);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	std::string error;
	if (!imcore::setPassword(rootRunner, a.user, r.key, dlg.password(), error))
		ice2kui::error(this, MBOX_OK, "Kennwort festlegen", "%s", error.c_str());
	else
		ice2kui::information(this, MBOX_OK, "Kennwort festlegen", "Das Kennwort für %s wurde geändert.", a.jid.c_str());
	return 1;
}

long ExAdminWindow::onDelAccount(FXObject*, FXSelector, void*) {
	NodeRef r = current();
	int idx = list->getCurrentItem();
	if (r.kind != NK_IMVS || idx < 0 || idx >= (int)shownAccounts.size() || !requireRoot()) return 1;
	imcore::Account a = shownAccounts[idx];
	if (ice2kui::question(this, MBOX_YES_NO, CAPTION, "Möchten Sie das Benutzerkonto \"%s\" wirklich löschen?", a.jid.c_str()) != MBOX_CLICKED_YES)
		return 1;
	std::string error;
	if (!imcore::deleteAccount(rootRunner, a.user, r.key, error)) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	select(r);
	return 1;
}

int main(int argc, char* argv[]) {
	FXApp application("ExAdmin", "Ice2KProj");
	app = &application;
	application.init(argc, argv);
	std::string probeOut;
	g_haveRoot = (runAsRootCaptured({ "true" }, probeOut) == 0);
	ExAdminWindow* win = new ExAdminWindow(&application);
	application.create();
	if (!g_haveRoot)
		ice2kui::warning(win, MBOX_OK, "Keine Root-Rechte",
			"Es wurden keine Root-Rechte erlangt.\n\nDie Anzeige funktioniert, Änderungen sind nicht möglich.");
	return application.run();
}
