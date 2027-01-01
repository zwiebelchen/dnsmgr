// exadmin.cpp
//
// "Exchange System-Manager" fuer ice2k -- Nachbau des Snap-Ins aus
// Exchange 2000 Server. Baum, Beschriftungen und Symbole wie im deutschen
// Original (exadmin.dll); die DLL selbst liegt nicht im Repository.
//
// Dahinter stehen freie Dienste statt Exchange:
//   Instant Messaging (RVP)  -> Prosody (XMPP), siehe imcore.h
//   SMTP                     -> Postfix        (excore.h)
//   POP3, IMAP4              -> Dovecot        (excore.h)
//   HTTP (Outlook Web Access)-> Apache, SOGo, Weboberfläche (owacore.h)
//   NNTP                     -> INN2           (folgt)
// Eingerichtet wird Exchange mit dem Installations-Assistenten (exsetup.cpp).
// Zweige, die noch kein Backend haben, zeigen den Zustand des passenden
// Dienstes an.

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXPNGImage.h>
#include <FXGIFIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "../common/ui/msgbox.h"
#include "../common/svcprobe/svcprobe.h"
#include "../common/svcprobe/svcprompt.h"
#include "imcore.h"
#include "excore.h"
#include "owacore.h"

#include <set>
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <set>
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

// Active Directory dieses Servers (Samba als Domänencontroller)?
static exch::AdInfo readAd() {
	std::ifstream in("/etc/samba/smb.conf");
	std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	return exch::detectAd(text);
}

static std::string selfPath() {
	char buf[4096];
	ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
	if (n <= 0) return "/usr/bin/exadmin";
	buf[n] = 0;
	return buf;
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
	FXCheckButton* adCheck = nullptr;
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
	ImServerWizard(FXWindow* owner, const std::vector<std::string>& existingDomains, CreateFn fn, bool dc)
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
		if (dc) {
			// ice2k: auf einem Domänencontroller wie bei Exchange die Konten
			// aus Active Directory (freigeschaltet über "Exchange-Features").
			adCheck = new FXCheckButton(b, "Benutzerkonten aus &Active Directory verwenden (Exchange-Features)", NULL, 0,
			                            CHECKBUTTON_NORMAL, 0,0,0,0, 20,0,0,0);
			adCheck->setCheck(TRUE);
		}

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
		vs.ad = vs.home && adCheck && adCheck->getCheck();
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
	FXCheckButton* adCheck = nullptr;
	FXCheckButton* msnCheck = nullptr;
	FXLabel* certLabel = nullptr;
	FXIcon* bigIcon = nullptr;
	imcore::VirtualServer vs;
	bool renewCert = false;
protected:
	ImServerProps() {}
public:
	enum { ID_OK = FXDialogBox::ID_LAST, ID_RENEW, ID_HOME, ID_MSN };
	ImServerProps(FXWindow* owner, const imcore::VirtualServer& v, bool dc)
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
		homeCheck = new FXCheckButton(g, "Das &Führen von Benutzerkonten für diesen Server zulassen.", this, ID_HOME);
		homeCheck->setCheck(vs.home);
		if (dc || vs.ad) {
			adCheck = new FXCheckButton(g, "Benutzerkonten aus &Active Directory verwenden (Exchange-Features)", NULL, 0,
			                            CHECKBUTTON_NORMAL, 0,0,0,0, 20,0,0,0);
			adCheck->setCheck(vs.ad);
		}
		msnCheck = new FXCheckButton(g, FXString("Anmeldung mit dem &MSN Messenger Service (Windows 2000) zulassen\n(Anschluss ")
		                                + FXStringVal(imcore::MSN_PORT) + ", unverschlüsselt -- nur im lokalen Netz)", this, ID_MSN);
		msnCheck->setCheck(vs.msn && vs.home);
		if (!vs.home) msnCheck->disable();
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
	long onHome(FXObject*, FXSelector, void*) {
		if (homeCheck->getCheck()) msnCheck->enable(); else { msnCheck->setCheck(false); msnCheck->disable(); }
		return 1;
	}
	long onMsn(FXObject*, FXSelector, void*) { return 1; }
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
		r.ad = r.home && adCheck && adCheck->getCheck();
		r.msn = r.home && msnCheck->getCheck();
		return r;
	}
	bool renew() const { return renewCert; }
	virtual ~ImServerProps() { delete bigIcon; }
};
FXDEFMAP(ImServerProps) ImServerPropsMap[] = {
	FXMAPFUNC(SEL_COMMAND, ImServerProps::ID_OK, ImServerProps::onOk),
	FXMAPFUNC(SEL_COMMAND, ImServerProps::ID_RENEW, ImServerProps::onRenew),
	FXMAPFUNC(SEL_COMMAND, ImServerProps::ID_HOME, ImServerProps::onHome),
	FXMAPFUNC(SEL_COMMAND, ImServerProps::ID_MSN, ImServerProps::onMsn),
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
	AccountDialog(FXWindow* owner, const std::string& domain, const std::string& user, bool messenger = false)
		: FXDialogBox(owner, user.empty() ? "Neues Benutzerkonto" : messenger ? "Messenger-Kennwort festlegen" : "Kennwort festlegen",
		              DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,380,0) {
		FXVerticalFrame* main = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,8);
		new FXLabel(main, user.empty()
			? FXString("Benutzerkonto für Instant Messaging auf ") + domain.c_str() + ":"
			: messenger
			? FXString("Kennwort, mit dem sich ") + user.c_str() + "@" + domain.c_str() + "\nim MSN Messenger Service anmeldet:"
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

#include "exdialogs.h"
#include "../common/mmc/mmc.h"
#include "../common/edition/edition.h"
#include "exfilter.h"

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
enum NodeKind {
	NK_ROOT, NK_GLOBAL, NK_MSGFORMAT, NK_MSGDELIVERY, NK_IMSETTINGS,
	NK_RECIPIENTS, NK_RECIPPOLICY, NK_ADDRLISTS, NK_GALS, NK_OALS, NK_RUS, NK_DETAILTPL, NK_ADDRTPL,
	NK_SERVERS, NK_SERVER, NK_PROTOCOLS, NK_PROTO, NK_PROTOVS, NK_HTTPVS, NK_VDIR,
	NK_IM, NK_IMVS, NK_X400, NK_QUEUES, NK_SG, NK_STORE,
	NK_CONNECTORS, NK_TOOLS, NK_SRS, NK_MSGSTATUS, NK_MONITOR, NK_FOLDERS, NK_PUBFOLDERS,
	NK_SMTPQUEUE, NK_MAILBOXES, NK_ALLQUEUES
};

struct NodeRef {
	NodeKind kind = NK_ROOT;
	std::string key;
	bool operator==(const NodeRef& o) const { return kind == o.kind && key == o.key; }
};

// Protokoll -> freier Dienst
struct ProtoBackend { const char* proto; const char* vsName; const char* product; const char* unit; const char* pkg; };
static const ProtoBackend PROTOS[] = {
	{ "HTTP",  "Virtueller Exchange-Server",          "Outlook Web Access (Apache, SOGo)", "apache2", "apache2" },
	{ "IMAP4", "Virtueller Standardserver für IMAP4", "Dovecot",                   "dovecot", "dovecot-imapd" },
	{ "NNTP",  "Virtueller Standardserver für NNTP",  "INN2",                      "inn2",    "inn2" },
	{ "POP3",  "Virtueller Standardserver für POP3",  "Dovecot",                   "dovecot", "dovecot-pop3d" },
	{ "SMTP",  "Virtueller Standardserver für SMTP",  "Postfix",                   "postfix", "postfix" },
};

static const ProtoBackend* backendFor(const std::string& proto) {
	for (auto& p : PROTOS) if (proto == p.proto) return &p;
	return nullptr;
}

static FXString p_vsTitle(const std::string& proto) {
	return FXString("Virtueller Standardserver für ") + proto.c_str();
}

class ExAdminWindow : public FXMainWindow {
	FXDECLARE(ExAdminWindow)
private:
	FXTreeList* tree = nullptr;
	mmc::List* list = nullptr;
	mmc::Console* console = nullptr;
	FXLabel* listTitle = nullptr;
	FXLabel *status1 = nullptr, *status2 = nullptr;
	FXVerticalFrame* treePane = nullptr;
	std::map<std::string, FXIcon*> icons;
	std::map<FXTreeItem*, NodeRef> nodes;
	std::vector<NodeRef> listRefs;                   // Listeneintrag -> Knoten (wenn es einer ist)
	std::vector<imcore::VirtualServer> imServers;
	std::vector<imcore::Account> shownAccounts;      // Liste beim virtuellen IM-Server
	bool prosodyAsked = false;
	imcore::Paths paths;
	std::string org, server;
	// SMTP, POP3, IMAP4
	exch::AdInfo ad;
	excore::MailConfig mailCfg;
	excore::Paths mailPaths;
	bool mailReady = false;
	std::vector<exch::Policy> policies;
	std::vector<excore::QueueItem> shownQueue;
	std::vector<excore::Mailbox> shownMailboxes;
	std::vector<excore::QueueGroup> shownGroups;
	const bool ex03 = ice2kedition::exchange() >= 2003;
protected:
	ExAdminWindow() {}
public:
	enum {
		ID_TREE = FXMainWindow::ID_LAST, ID_LIST,
		ID_PROPERTIES, ID_REFRESH, ID_HELP, ID_ABOUT, ID_QUIT,
		ID_NEW_IMVS, ID_START, ID_STOP, ID_DELETE, ID_NEW_ACCOUNT, ID_SET_PASSWORD, ID_DEL_ACCOUNT, ID_SET_MSN_PASSWORD,
		ID_MAIL_SETUP, ID_MAIL_START, ID_MAIL_STOP, ID_QUEUE_FLUSH, ID_QUEUE_RETRY, ID_QUEUE_DELETE,
		ID_POLICY_NEW, ID_POLICY_APPLY, ID_POLICY_UP, ID_POLICY_DOWN, ID_POLICY_DELETE, ID_RUS_NOW,
		ID_SETUP_POLL, ID_QUEUE_FIND, ID_OUTBOUND
	};
	ExAdminWindow(FXApp* a);
	virtual void create();
	long onTree(FXObject*, FXSelector, void*);
	long onTreeRight(FXObject*, FXSelector, void*);
	long onListRight(FXObject*, FXSelector, void*);
	long onListDouble(FXObject*, FXSelector, void*);
	long onProperties(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	long onQuit(FXObject*, FXSelector, void*);
	long onNewImvs(FXObject*, FXSelector, void*);
	long onStartStop(FXObject*, FXSelector, void*);
	long onDelete(FXObject*, FXSelector, void*);
	long onNewAccount(FXObject*, FXSelector, void*);
	long onSetPassword(FXObject*, FXSelector, void*);
	long onDelAccount(FXObject*, FXSelector, void*);
	long onSetMsnPassword(FXObject*, FXSelector, void*);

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
	void listMenu(FXMenuPane* pane);
	bool ensureProsody();
	bool prepareAd(imcore::VirtualServer& vs);
	long onMailSetup(FXObject*, FXSelector, void*);
	long onSetupPoll(FXObject*, FXSelector, void*);
	pid_t setupPid = 0;
	void launchSetup();
	void offerSetup();
	long onMailStartStop(FXObject*, FXSelector, void*);
	long onQueue(FXObject*, FXSelector, void*);
	long onPolicyNew(FXObject*, FXSelector, void*);
	long onPolicyApply(FXObject*, FXSelector, void*);
	long onPolicyMove(FXObject*, FXSelector, void*);
	long onPolicyDelete(FXObject*, FXSelector, void*);
	long onRusNow(FXObject*, FXSelector, void*);
	void policyProperties(int idx);
	void mailProperties(const std::string& proto);
	void httpProperties();
	void deliveryProperties();
	void storeProperties();
	long onQueueFind(FXObject*, FXSelector, void*);
	long onOutbound(FXObject*, FXSelector, void*);
	std::vector<std::string> localDomains() const { return exch::acceptedDomains(policies); }
	bool mailProtoRunning(const std::string& proto);
	int selectedIndex() { return list->currentRow(); }
	bool requireRoot();
	void setStatus(const FXString& a, const FXString& b = "") { status1->setText(FXString(" ") + a); status2->setText(b); }
	virtual ~ExAdminWindow() {}
};

FXDEFMAP(ExAdminWindow) ExAdminWindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, ExAdminWindow::ID_TREE, ExAdminWindow::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, ExAdminWindow::ID_TREE, ExAdminWindow::onTreeRight),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, ExAdminWindow::ID_LIST, ExAdminWindow::onListRight),
	FXMAPFUNC(SEL_DOUBLECLICKED, ExAdminWindow::ID_LIST, ExAdminWindow::onListDouble),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_PROPERTIES, ExAdminWindow::onProperties),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_REFRESH, ExAdminWindow::onRefresh),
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
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_SET_MSN_PASSWORD, ExAdminWindow::onSetMsnPassword),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_MAIL_SETUP, ExAdminWindow::onMailSetup),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_MAIL_START, ExAdminWindow::onMailStartStop),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_MAIL_STOP, ExAdminWindow::onMailStartStop),
	FXMAPFUNCS(SEL_COMMAND, ExAdminWindow::ID_QUEUE_FLUSH, ExAdminWindow::ID_QUEUE_DELETE, ExAdminWindow::onQueue),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_POLICY_NEW, ExAdminWindow::onPolicyNew),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_POLICY_APPLY, ExAdminWindow::onPolicyApply),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_POLICY_UP, ExAdminWindow::onPolicyMove),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_POLICY_DOWN, ExAdminWindow::onPolicyMove),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_POLICY_DELETE, ExAdminWindow::onPolicyDelete),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_RUS_NOW, ExAdminWindow::onRusNow),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_QUEUE_FIND, ExAdminWindow::onQueueFind),
	FXMAPFUNC(SEL_COMMAND, ExAdminWindow::ID_OUTBOUND, ExAdminWindow::onOutbound),
	FXMAPFUNC(SEL_TIMEOUT, ExAdminWindow::ID_SETUP_POLL, ExAdminWindow::onSetupPoll),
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
	console = new mmc::Console(this, ID_REFRESH, ID_HELP);
	console->treeMenu = [this](FXMenuPane* m) { fillActions(m, current(), false); };
	console->listMenu = [this](FXMenuPane* m) { listMenu(m); };
	console->deleteNames = { "Nachricht löschen (kein Unzustellbarkeitsbericht)" };
	console->fillWindowMenu(fenster);
	FXMenuPane* hilfe = new FXMenuPane(this);
	new FXMenuTitle(consoleBar, "&?", NULL, hilfe);
	new FXMenuCommand(hilfe, "&Hilfethemen", NULL, this, ID_HELP);
	new FXMenuSeparator(hilfe);
	new FXMenuCommand(hilfe, "&Info über Exchange System-Manager...", NULL, this, ID_ABOUT);

	// Zweite Zeile: Vorgang, Ansicht und die Schaltflächen
	FXToolBar* bar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED, 0,0,0,0, 3,3,1,1, 0,0);
	FXMenuBar* snapBar = new FXMenuBar(bar, LAYOUT_LEFT | LAYOUT_CENTER_Y, 0,0,0,0, 0,0,0,0, 0,0);
	new FXMenuTitle(snapBar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(snapBar, "&Ansicht", NULL, console->viewPane());
	new FXVerticalSeparator(bar, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0,0,0,0, 6,6,2,2);
	console->toolbar(bar);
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
	list = new mmc::List(listframe, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	console->attach(tree, treePane, list);
	console->part("&Statusleiste", sb);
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
	ad = readAd();
	mailReady = ad.isDC && excore::isSetUp(rootRunner, mailPaths);
	excore::loadConfig(rootRunner, mailCfg);
	policies = excore::loadPolicies(rootRunner);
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
	// Exchange 2003 zeigt alle Warteschlangen an einer Stelle, direkt am Server
	if (ex03) add(srv, "Warteschlangen", "queues", NK_ALLQUEUES);
	FXTreeItem* protos = add(srv, "Protokolle", "protocols", NK_PROTOCOLS);
	for (auto& p : PROTOS) {
		FXTreeItem* pf = add(protos, p.proto, "protofolder", NK_PROTO, p.proto);
		std::string proto = p.proto;
		const char* vi = proto == "HTTP" ? "httpvs" : proto == "IMAP4" ? "imap4" : proto == "NNTP" ? "nntp" : proto == "POP3" ? "pop3" : "smtp";
		FXTreeItem* vs = add(pf, p.vsName, vi, proto == "HTTP" ? NK_HTTPVS : NK_PROTOVS, proto);
		if (proto == "SMTP" && !ex03) add(vs, "Warteschlangen", "queues", NK_SMTPQUEUE, "SMTP");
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
	FXTreeItem* mbx = add(sg, FXString("Postfachspeicher (") + server.c_str() + ")", "mbxstore", NK_STORE, "mailbox");
	add(mbx, "Postfächer", "folder", NK_MAILBOXES);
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
	int idx = list->currentRow();
	if (idx >= 0 && idx < (int)listRefs.size() && !listRefs[idx].key.empty() &&
	    (listRefs[idx].kind == NK_IMVS || listRefs[idx].kind == NK_PROTOVS || listRefs[idx].kind == NK_HTTPVS))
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
		if (v && v->msn) list->appendHeader("MSN Messenger", NULL, 160);
		if (!v) return;
		if (!v->home) {
			setStatus(FXString(v->domain.c_str()) + " ist kein Stammserver und führt keine Benutzerkonten (nur Gastzugänge).",
			          FXString(" Prosody: ") + serviceStateText("prosody"));
			return;
		}
		if (v->ad) {
			// Konten aus Active Directory: wer "XMPP:<konto>@<domäne>" hat
			getApp()->beginWaitCursor();
			for (auto& rec : exch::ldapiSearch(rootRunner, ad.baseDN.empty() ? v->adBase : ad.baseDN,
			                                   "(proxyAddresses=XMPP:*@" + v->domain + ")", { "sAMAccountName", "proxyAddresses" })) {
				imcore::Account a;
				a.user = exch::first(rec, "sAMAccountName");
				a.jid = exch::imAddress(exch::all(rec, "proxyAddresses"));
				if (!a.user.empty()) list->appendItem(FXString(a.user.c_str()) + "\t" + a.jid.c_str(), ico("user"), ico("user"));
			}
			getApp()->endWaitCursor();
			setStatus(FXString("Konten aus Active Directory -- freischalten unter \"Active Directory-Benutzer und -Computer\", ") +
			          "Eigenschaften, Reiter \"Exchange-Features\"", FXString(" Prosody: ") + serviceStateText("prosody"));
			return;
		}
		getApp()->beginWaitCursor();
		shownAccounts = imcore::listAccounts(rootRunner, paths, v->domain);
		std::set<std::string> msn;
		if (v->msn) for (auto& j : imcore::msnAccounts(rootRunner, paths)) msn.insert(j);
		getApp()->endWaitCursor();
		for (auto& a : shownAccounts)
			list->appendItem(FXString(a.user.c_str()) + "\t" + a.jid.c_str() +
			                 (v->msn ? (msn.count(lowerStr(a.jid)) ? "\tKennwort festgelegt" : "\t(kein Messenger-Kennwort)") : ""),
			                 ico("user"), ico("user"));
		setStatus(FXString(v->domain.c_str()) + ", Anschluss " + FXStringVal(imcore::CLIENT_PORT) +
		          (v->enabled ? "" : " -- beendet") + ",  " + FXStringVal((FXint)shownAccounts.size()) + " Benutzerkonto/-konten",
		          FXString(" Prosody: ") + serviceStateText("prosody"));
		return;
	}
	if (r.kind == NK_PROTOVS && r.key != "NNTP") {
		const ProtoBackend* b = backendFor(r.key);
		list->appendHeader("Name", NULL, 200);
		list->appendHeader("Wert", NULL, 380);
		FXIcon* ic = ico(r.key == "SMTP" ? "smtp" : r.key == "POP3" ? "pop3" : "imap4");
		if (!ad.isDC) {
			list->appendItem("Status\tNicht verfügbar: Dieser Server ist kein Domänencontroller", ic, ic);
			list->appendItem("Hinweis\tExchange setzt Active Directory voraus (dcpromo)", ic, ic);
			setStatus("Exchange setzt Active Directory voraus.");
			return;
		}
		if (!mailReady) {
			list->appendItem("Status\tNicht eingerichtet", ic, ic);
			list->appendItem("Einrichten\tRechtsklick -> Exchange-Dienste einrichten...", ic, ic);
			setStatus("SMTP, POP3 und IMAP4 sind noch nicht eingerichtet.");
			return;
		}
		bool running = mailProtoRunning(r.key);
		list->appendItem(FXString("Status\t") + (running ? "Wird ausgeführt" : "Beendet"), ic, ic);
		list->appendItem(FXString("Dienst\t") + b->product + " (" + b->unit + ".service)", ic, ic);
		list->appendItem(FXString("E-Mail-Domäne\t") + mailCfg.mailDomain.c_str(), ic, ic);
		list->appendItem(FXString("Anmeldung\tActive Directory (") + ad.netbios.c_str() + ")", ic, ic);
		if (r.key == "SMTP") list->appendItem("Anschlüsse\t25, 587 (Übermittlung mit Anmeldung)", ic, ic);
		else if (r.key == "POP3") list->appendItem("Anschlüsse\t110, 995 (SSL)", ic, ic);
		else list->appendItem("Anschlüsse\t143, 993 (SSL)", ic, ic);
		setStatus(FXString(" ") + p_vsTitle(r.key) + (running ? " wird ausgeführt" : " ist beendet"));
		return;
	}
	if (r.kind == NK_SMTPQUEUE) {
		list->appendHeader("Warteschlange", NULL, 90);
		list->appendHeader("Nachrichten-ID", NULL, 110);
		list->appendHeader("Absender", NULL, 170);
		list->appendHeader("Empfänger", NULL, 170);
		list->appendHeader("Größe (KB)", NULL, 70);
		list->appendHeader("Eingang", NULL, 120);
		list->appendHeader("Status", NULL, 300);
		if (!mailReady) { setStatus("SMTP ist noch nicht eingerichtet."); return; }
		shownQueue = excore::listQueue(rootRunner);
		for (auto& qi : shownQueue) {
			char when[32] = "";
			time_t t = (time_t)qi.arrival;
			struct tm lt; localtime_r(&t, &lt);
			strftime(when, sizeof(when), "%d.%m.%Y %H:%M", &lt);
			FXString qn = qi.queue == "deferred" ? "Wiederholung" : qi.queue == "active" ? "Aktiv" :
			              qi.queue == "hold" ? "Fixiert" : qi.queue == "incoming" ? "Eingang" : qi.queue.c_str();
			list->appendItem(qn + "\t" + qi.id.c_str() + "\t" + (qi.sender.empty() ? "<>" : qi.sender.c_str()) + "\t" +
			                 qi.recipients.c_str() + "\t" + FXStringVal((FXint)((qi.size + 1023) / 1024)) + "\t" + when + "\t" +
			                 qi.reason.c_str(), ico("queues"), ico("queues"));
		}
		setStatus(shownQueue.empty() ? FXString("Keine Nachrichten in den Warteschlangen.")
		                             : FXStringVal((FXint)shownQueue.size()) + " Nachricht(en) in den Warteschlangen");
		return;
	}
	if (r.kind == NK_ALLQUEUES) {
		list->appendHeader("Name", NULL, 280);
		list->appendHeader("Protokoll", NULL, 70);
		list->appendHeader("Status", NULL, 100);
		list->appendHeader("Anzahl der Nachrichten", NULL, 140);
		list->appendHeader("Gesamtgröße (KB)", NULL, 110);
		list->appendHeader("Älteste Nachricht", NULL, 120);
		list->appendHeader("Weitere Informationen", NULL, 320);
		shownGroups.clear();
		if (!mailReady) { setStatus("SMTP ist noch nicht eingerichtet."); return; }
		getApp()->beginWaitCursor();
		shownGroups = excore::groupQueue(excore::listQueue(rootRunner), localDomains());
		const bool off = excore::outboundDisabled(rootRunner);
		getApp()->endWaitCursor();
		for (auto& g : shownGroups) {
			char when[32] = "";
			time_t t = (time_t)g.oldest;
			struct tm lt; localtime_r(&t, &lt);
			strftime(when, sizeof(when), "%d.%m.%Y %H:%M", &lt);
			list->appendItem(FXString(g.name.c_str()) + "\tSMTP\t" + g.state.c_str() + "\t" + FXStringVal(g.count) + "\t" +
			                 FXStringVal((FXint)((g.size + 1023) / 1024)) + "\t" + when + "\t" + g.reason.c_str(), ico("queues"), ico("queues"));
		}
		setStatus(FXString(off ? "Ausgehende E-Mail ist deaktiviert.  " : "") +
		          (shownGroups.empty() ? FXString("Keine Nachrichten in den Warteschlangen.") : FXStringVal((FXint)shownGroups.size()) + " Warteschlange(n)"));
		return;
	}
	if (r.kind == NK_RECIPPOLICY) {
		list->appendHeader("Name", NULL, 260);
		list->appendHeader("Priorität", NULL, 100);
		list->appendHeader("Filter", NULL, 200);
		list->appendHeader("Hauptadresse (SMTP)", NULL, 220);
		for (size_t i = 0; i < policies.size(); i++) {
			const exch::Policy& pl = policies[i];
			std::string prim;
			for (auto& a : pl.addresses) if (a.type == "SMTP" && a.primary) prim = a.address;
			list->appendItem(FXString(pl.name.c_str()) + "\t" + (pl.isDefault() ? FXString("Niedrigste") : FXStringVal((FXint)i + 1)) +
			                 "\t" + (pl.group.empty() ? FXString("Alle Postfächer") : FXString("Gruppe ") + pl.group.c_str()) +
			                 "\t" + prim.c_str(), ico("recippolicy"), ico("recippolicy"));
		}
		setStatus(mailReady ? FXStringVal((FXint)policies.size()) + " Empfängerrichtlinie(n)"
		                    : FXString("Noch nicht eingerichtet: Server -> Protokolle -> SMTP, Rechtsklick -> Exchange-Dienste einrichten..."));
		return;
	}
	if (r.kind == NK_RUS) {
		list->appendHeader("Name", NULL, 280);
		list->appendHeader("Domäne", NULL, 140);
		list->appendHeader("Server", NULL, 140);
		list->appendHeader("Zeitplan", NULL, 120);
		if (mailReady)
			list->appendItem(FXString("Empfängeraktualisierungsdienst (") + ad.netbios.c_str() + ")\t" + ad.netbios.c_str() + "\t" +
			                 server.c_str() + "\tAlle 5 Minuten", ico("folder"), ico("folder"));
		setStatus(mailReady ? FXString("Rechtsklick: Jetzt aktualisieren") : FXString("Noch nicht eingerichtet."));
		return;
	}
	if (r.kind == NK_MAILBOXES) {
		list->appendHeader("Postfach", NULL, 200);
		list->appendHeader("Anmeldename", NULL, 120);
		list->appendHeader("Größe (KB)", NULL, 80);
		list->appendHeader("E-Mail-Adresse", NULL, 240);
		if (!mailReady) { setStatus("Noch nicht eingerichtet."); return; }
		getApp()->beginWaitCursor();
		shownMailboxes = excore::listMailboxes(rootRunner, ad, mailPaths);
		getApp()->endWaitCursor();
		for (auto& m : shownMailboxes)
			list->appendItem(FXString(m.display.c_str()) + (m.disabled ? " (deaktiviert)" : "") + "\t" + m.sam.c_str() + "\t" +
			                 (m.sizeKB < 0 ? FXString("0") : FXStringVal((FXint)m.sizeKB)) + "\t" + m.primary.c_str(),
			                 ico("user"), ico("user"));
		setStatus(FXStringVal((FXint)shownMailboxes.size()) + " Postfach/Postfächer");
		return;
	}
	if (r.kind == NK_HTTPVS) {
		list->appendHeader("Name", NULL, 200);
		list->appendHeader("Wert", NULL, 420);
		FXIcon* ic = ico("httpvs");
		getApp()->beginWaitCursor();
		bool ready = owacore::isSetUp(rootRunner);
		owacore::Frontend fe = owacore::currentFrontend(rootRunner);
		getApp()->endWaitCursor();
		if (!ready) {
			list->appendItem("Status\tNicht eingerichtet", ic, ic);
			list->appendItem("Einrichten\tRechtsklick -> Exchange-Dienste einrichten... (Komponente Outlook Web Access)", ic, ic);
			setStatus("Outlook Web Access ist noch nicht eingerichtet.");
			return;
		}
		list->appendItem(FXString("Weboberfläche\t") + owacore::frontendTitle(fe), ic, ic);
		list->appendItem(FXString("Adresse\thttp://") + fqdn().c_str() + (fe == owacore::FE_SOGO ? "/SOGo" : "/exchange"), ic, ic);
		list->appendItem(FXString("Webserver (apache2)\t") + serviceStateText("apache2"), ic, ic);
		list->appendItem(FXString("Groupware (sogo)\t") + serviceStateText("sogo"), ic, ic);
		if (fe == owacore::FE_OWA)
			list->appendItem(FXString("Outlook Web Access (ice2k-owa)\t") + serviceStateText("ice2k-owa"), ic, ic);
		list->appendItem("Kalender und Kontakte\tCalDAV/CardDAV: /SOGo/dav", ic, ic);
		list->appendItem("Mobilgeräte, Outlook\tActiveSync: /Microsoft-Server-ActiveSync", ic, ic);
		setStatus("Weboberfläche wechseln: Rechtsklick -> Eigenschaften");
		return;
	}
	if (r.kind == NK_PROTOVS) {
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
	if (r.kind == NK_MSGDELIVERY) {
		list->appendHeader("Filter", NULL, 200);
		list->appendHeader("Einträge", NULL, 100);
		list->appendHeader("Vom virtuellen SMTP-Server angewendet", NULL, 240);
		if (!mailReady) { setStatus("SMTP ist noch nicht eingerichtet."); return; }
		excore::FilterConfig c = excore::loadFilter(rootRunner);
		auto add = [&](const char* n, size_t cnt, bool on) { list->appendItem(FXString(n) + "\t" + FXStringVal((FXint)cnt) + "\t" + (on ? "Ja" : "Nein"), ico("msgdelivery"), ico("msgdelivery")); };
		add("Absenderfilterung", c.senders.size() + c.blankSender, c.useSender);
		add("Verbindungsfilterung", c.blocklists.size() + c.accept.size() + c.deny.size(), c.useConnection);
		add("Empfängerfilterung", c.recipients.size(), c.useRecipient);
		add("Intelligente Nachrichtenfilterung", 1, spamcore::load(rootRunner).on);
		setStatus("Bearbeiten: Rechtsklick -> Eigenschaften");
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
	// Ansicht, Aktualisieren, Liste exportieren und Hilfe ergänzt der Rahmen.
	auto tail = [&](bool props) {
		if (props) new FXMenuCommand(pane, "&Eigenschaften", NULL, this, ID_PROPERTIES);
	};
	bool setUpMail = mailReady;
	if (accountSelected && r.kind == NK_RECIPPOLICY) {
		int i = selectedIndex();
		bool def = i >= 0 && i < (int)policies.size() && policies[i].isDefault();
		new FXMenuCommand(pane, "Diese Richtlinie jetzt an&wenden", NULL, this, ID_POLICY_APPLY);
		new FXMenuSeparator(pane);
		FXMenuCommand* up = new FXMenuCommand(pane, "Priorität &erhöhen", NULL, this, ID_POLICY_UP);
		FXMenuCommand* dn = new FXMenuCommand(pane, "Priorität &verringern", NULL, this, ID_POLICY_DOWN);
		if (def || i <= 0) up->disable();
		if (def || i + 2 >= (int)policies.size()) dn->disable();
		new FXMenuSeparator(pane);
		FXMenuCommand* del = new FXMenuCommand(pane, "&Löschen", NULL, this, ID_POLICY_DELETE);
		if (def) del->disable();
		tail(true);
		return;
	}
	if (r.kind == NK_ALLQUEUES) {
		FXMenuCommand* a = new FXMenuCommand(pane, "Nachrichten &suchen...", NULL, this, ID_QUEUE_FIND);
		FXMenuCommand* b = new FXMenuCommand(pane, "Verbindung er&zwingen", NULL, this, ID_QUEUE_FLUSH);
		const bool off = setUpMail && excore::outboundDisabled(rootRunner);
		FXMenuCommand* c = new FXMenuCommand(pane, off ? "Ausgehende E-Mail a&ktivieren" : "Ausgehende E-Mail &deaktivieren", NULL, this, ID_OUTBOUND);
		if (!setUpMail) for (FXMenuCommand* m : { a, b, c }) m->disable();
		return;
	}
	if (r.kind == NK_MSGDELIVERY || (r.kind == NK_STORE && r.key == "mailbox")) {
		tail(true);
		return;
	}
	if (accountSelected && r.kind == NK_SMTPQUEUE) {
		new FXMenuCommand(pane, "&Erneut senden", NULL, this, ID_QUEUE_RETRY);
		new FXMenuCommand(pane, "Nachricht &löschen (kein Unzustellbarkeitsbericht)", NULL, this, ID_QUEUE_DELETE);
		new FXMenuSeparator(pane);
		new FXMenuCommand(pane, "&Alle Nachrichten erneut senden", NULL, this, ID_QUEUE_FLUSH);
		return;
	}
	if (accountSelected && r.kind == NK_RUS) {
		new FXMenuCommand(pane, "&Jetzt aktualisieren", NULL, this, ID_RUS_NOW);
		tail(false);
		return;
	}
	if (r.kind == NK_SERVER || r.kind == NK_PROTOCOLS ||
	    (r.kind == NK_PROTOVS && r.key != "NNTP" && !setUpMail)) {
		FXMenuCommand* su = new FXMenuCommand(pane, "&Exchange-Dienste einrichten...", NULL, this, ID_MAIL_SETUP);
		if (setUpMail) su->disable();
		new FXMenuSeparator(pane);
		tail(false);
		return;
	}
	if (r.kind == NK_HTTPVS) {
		if (!owacore::isSetUp(rootRunner)) {
			new FXMenuCommand(pane, "&Exchange-Dienste einrichten...", NULL, this, ID_MAIL_SETUP);
			new FXMenuSeparator(pane);
			tail(false);
		} else {
			tail(true);
		}
		return;
	}
	if (r.kind == NK_PROTOVS && r.key != "NNTP") {
		bool running = mailProtoRunning(r.key);
		FXMenuCommand* s1 = new FXMenuCommand(pane, "&Starten", NULL, this, ID_MAIL_START);
		FXMenuCommand* s2 = new FXMenuCommand(pane, "&Beenden", NULL, this, ID_MAIL_STOP);
		if (running) s1->disable(); else s2->disable();
		new FXMenuSeparator(pane);
		tail(true);
		return;
	}
	if (r.kind == NK_SMTPQUEUE) {
		FXMenuCommand* f = new FXMenuCommand(pane, "&Alle Nachrichten erneut senden", NULL, this, ID_QUEUE_FLUSH);
		if (!setUpMail) f->disable();
		new FXMenuSeparator(pane);
		tail(false);
		return;
	}
	if (r.kind == NK_RECIPPOLICY) {
		FXMenuPane* neu = console->submenu(pane, "&Neu");
		FXMenuCommand* np = new FXMenuCommand(neu, "&Empfängerrichtlinie...", NULL, this, ID_POLICY_NEW);
		if (!setUpMail) np->disable();
		new FXMenuSeparator(pane);
		tail(false);
		return;
	}
	if (r.kind == NK_RUS) {
		FXMenuCommand* u = new FXMenuCommand(pane, "&Jetzt aktualisieren", NULL, this, ID_RUS_NOW);
		if (!setUpMail) u->disable();
		new FXMenuSeparator(pane);
		tail(false);
		return;
	}
	if (accountSelected) {
		new FXMenuCommand(pane, "&Kennwort festlegen...", NULL, this, ID_SET_PASSWORD);
		const imcore::VirtualServer* msv = imServer(current().key);
		if (msv && msv->msn) new FXMenuCommand(pane, "&Messenger-Kennwort festlegen...", NULL, this, ID_SET_MSN_PASSWORD);
		new FXMenuSeparator(pane);
		new FXMenuCommand(pane, "&Löschen", NULL, this, ID_DEL_ACCOUNT);
		return;
	}
	if (r.kind == NK_IM) {
		FXMenuPane* neu = console->submenu(pane, "&Neu");
		new FXMenuCommand(neu, "&Virtueller Instant Messaging-Server...", NULL, this, ID_NEW_IMVS);
		new FXMenuSeparator(pane);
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
		if (!v || !v->home || v->ad) na->disable();
		new FXMenuSeparator(pane);
		new FXMenuSeparator(pane);
		FXMenuCommand* del = new FXMenuCommand(pane, "&Löschen", NULL, this, ID_DELETE);
		if (!managed) del->disable();
		tail(managed);
		return;
	}
	tail(false);
}

void ExAdminWindow::listMenu(FXMenuPane* pane) {
	NodeRef r = current();
	const int idx = list->currentRow();
	bool account = false;
	if (r.kind == NK_IMVS && idx < (int)shownAccounts.size()) account = true;
	else if (r.kind == NK_RECIPPOLICY || r.kind == NK_SMTPQUEUE || r.kind == NK_RUS) account = true;
	else if (idx < (int)listRefs.size()) r = listRefs[idx];
	fillActions(pane, r, account);
}

long ExAdminWindow::onTree(FXObject*, FXSelector, void*) { showFor(tree->getCurrentItem()); return 1; }

long ExAdminWindow::onTreeRight(FXObject*, FXSelector, void* ptr) { return console->treeRightClick(ptr); }
long ExAdminWindow::onListRight(FXObject*, FXSelector, void* ptr) { return console->listRightClick(ptr); }

long ExAdminWindow::onListDouble(FXObject*, FXSelector, void*) {
	int idx = list->currentRow();
	if (current().kind == NK_IMVS && idx >= 0 && idx < (int)shownAccounts.size()) return onSetPassword(NULL, 0, NULL);
	if (current().kind == NK_RECIPPOLICY && idx >= 0 && idx < (int)policies.size()) { policyProperties(idx); return 1; }
	if (current().kind == NK_ALLQUEUES && idx >= 0) return onQueueFind(NULL, 0, NULL);
	if (idx >= 0 && idx < (int)listRefs.size()) select(listRefs[idx]);
	return 1;
}

long ExAdminWindow::onRefresh(FXObject*, FXSelector, void*) { reload(); return 1; }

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
	ImServerWizard wiz(this, domains, [this](const imcore::VirtualServer& v, std::string& error) {
		imcore::VirtualServer vs = v;
		if (!prepareAd(vs)) { error = "Die Anmeldung über Active Directory konnte nicht vorbereitet werden."; return false; }
		return imcore::saveServer(rootRunner, paths, vs, error);
	}, ad.isDC);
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
	if (!prepareAd(vs)) return 1;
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
	if (r.kind == NK_RECIPPOLICY) {
		int i = selectedIndex();
		if (i >= 0 && i < (int)policies.size()) policyProperties(i);
		return 1;
	}
	if (r.kind == NK_PROTOVS && r.key != "NNTP") { mailProperties(r.key); return 1; }
	if (r.kind == NK_HTTPVS) { httpProperties(); return 1; }
	if (r.kind == NK_MSGDELIVERY) { deliveryProperties(); return 1; }
	if (r.kind == NK_STORE && r.key == "mailbox") { storeProperties(); return 1; }
	if (r.kind != NK_IMVS) {
		if (current().kind == NK_IMVS && list->currentRow() >= 0 && list->currentRow() < (int)shownAccounts.size())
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
	ImServerProps dlg(this, *v, ad.isDC);
	if (!dlg.execute(PLACEMENT_OWNER) || !requireRoot()) return 1;
	imcore::VirtualServer nvs = dlg.result();
	if (!prepareAd(nvs)) return 1;
	std::string error, source;
	getApp()->beginWaitCursor();
	bool ok = imcore::saveServer(rootRunner, paths, nvs, error);
	if (ok && dlg.renew()) ok = imcore::ensureCertificate(rootRunner, paths, v->domain, true, source, error);
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	else if (dlg.result().msn && !v->msn)
		ice2kui::information(this, MBOX_OK, CAPTION,
			"MSN Messenger-Clients können sich jetzt an %s anmelden (Anschluss %d).\n\n"
			"Der MSN Messenger Service meldet sich mit einem eigenen Messenger-Kennwort an.\n"
			"Legen Sie es je Benutzerkonto fest: Rechtsklick auf das Konto ->\n"
			"\"Messenger-Kennwort festlegen...\". Neue Konten und neue Kennwörter\n"
			"übernehmen es automatisch.\n\n"
			"Der Client verbindet sich fest mit messenger.hotmail.com. Legen Sie dafür\n"
			"in der DNS-Verwaltung eine Zone \"messenger.hotmail.com\" mit einem\n"
			"A-Eintrag auf diesen Server an.", v->domain.c_str(), imcore::MSN_PORT);
	if (ok && dlg.renew()) {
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
	// MSN Messenger: gleiches Kennwort auch als Messenger-Kennwort
	if (ok && v->msn && !v->ad) ok = imcore::setMsnPassword(rootRunner, paths, dlg.user() + "@" + domain, dlg.password(), error);
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, "Neues Benutzerkonto", "%s", error.c_str());
	select(NodeRef{ NK_IMVS, domain });
	return 1;
}

long ExAdminWindow::onSetPassword(FXObject*, FXSelector, void*) {
	NodeRef r = current();
	int idx = list->currentRow();
	if (r.kind != NK_IMVS || idx < 0 || idx >= (int)shownAccounts.size() || !requireRoot()) return 1;
	imcore::Account a = shownAccounts[idx];
	AccountDialog dlg(this, r.key, a.user);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	std::string error;
	const imcore::VirtualServer* v = imServer(r.key);
	bool ok = imcore::setPassword(rootRunner, a.user, r.key, dlg.password(), error);
	if (ok && v && v->msn && !v->ad) ok = imcore::setMsnPassword(rootRunner, paths, a.jid, dlg.password(), error);
	if (!ok)
		ice2kui::error(this, MBOX_OK, "Kennwort festlegen", "%s", error.c_str());
	else
		ice2kui::information(this, MBOX_OK, "Kennwort festlegen", "Das Kennwort für %s wurde geändert.", a.jid.c_str());
	return 1;
}

long ExAdminWindow::onDelAccount(FXObject*, FXSelector, void*) {
	NodeRef r = current();
	int idx = list->currentRow();
	if (r.kind != NK_IMVS || idx < 0 || idx >= (int)shownAccounts.size() || !requireRoot()) return 1;
	imcore::Account a = shownAccounts[idx];
	if (ice2kui::question(this, MBOX_YES_NO, CAPTION, "Möchten Sie das Benutzerkonto \"%s\" wirklich löschen?", a.jid.c_str()) != MBOX_CLICKED_YES)
		return 1;
	std::string error;
	if (!imcore::deleteAccount(rootRunner, a.user, r.key, error)) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	else imcore::removeMsnPasswords(rootRunner, paths, a.jid, error);
	select(r);
	return 1;
}

// Nur das Kennwort für den MSN Messenger Service (mod_msnp). Bei Konten aus
// Active Directory der einzige Weg, denn das AD-Kennwort kennt der Server
// nicht im Klartext.
long ExAdminWindow::onSetMsnPassword(FXObject*, FXSelector, void*) {
	NodeRef r = current();
	int idx = list->currentRow();
	if (r.kind != NK_IMVS || idx < 0 || idx >= (int)shownAccounts.size() || !requireRoot()) return 1;
	imcore::Account a = shownAccounts[idx];
	AccountDialog dlg(this, r.key, a.user, true);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	std::string error;
	if (!imcore::setMsnPassword(rootRunner, paths, a.jid, dlg.password(), error))
		ice2kui::error(this, MBOX_OK, "Messenger-Kennwort festlegen", "%s", error.c_str());
	select(r);
	return 1;
}

// ---------------------------------------------------------------------
// Instant Messaging mit Konten aus Active Directory
// ---------------------------------------------------------------------
bool ExAdminWindow::prepareAd(imcore::VirtualServer& vs) {
	if (!vs.ad) return true;
	if (!ad.isDC) {
		ice2kui::error(this, MBOX_OK, CAPTION, "Konten aus Active Directory gibt es nur auf einem Domänencontroller.");
		return false;
	}
	if (!svcprompt::ensurePackages(this, CAPTION, "die Anmeldung über Active Directory", { "lua-ldap", "ldap-utils" },
	                               rootRunner, g_haveRoot, [this](const char* t) { setStatus(t); }))
		return false;
	std::string user, pass, error;
	getApp()->beginWaitCursor();
	bool ok = excore::ensureServiceAccount(rootRunner, ad, user, pass, error);
	getApp()->endWaitCursor();
	if (!ok) { ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str()); return false; }
	vs.adBase = ad.baseDN;
	vs.adBindUser = user;
	vs.adBindPassword = pass;
	return true;
}

// ---------------------------------------------------------------------
// SMTP, POP3, IMAP4
// ---------------------------------------------------------------------
bool ExAdminWindow::mailProtoRunning(const std::string& proto) {
	if (proto == "SMTP") return svcprobe::unitState(svcprobe::localRunner(), "postfix").running();
	bool on = proto == "POP3" ? mailCfg.pop3 : mailCfg.imap;
	return on && svcprobe::unitState(svcprobe::localRunner(), "dovecot").running();
}

// Eingerichtet wird Exchange wie im Original mit dem Installations-
// Assistenten (exsetup); der System-Manager startet ihn nur und liest
// danach alles neu ein.
void ExAdminWindow::launchSetup() {
	if (setupPid > 0) return;                 // läuft schon
	std::string self = selfPath(), exe = "exsetup";
	std::string dir = self.substr(0, self.rfind('/'));
	if (access((dir + "/exsetup").c_str(), X_OK) == 0) exe = dir + "/exsetup";
	pid_t pid = fork();
	if (pid == 0) {
		execlp(exe.c_str(), exe.c_str(), (char*)NULL);
		_exit(127);
	}
	if (pid < 0) { ice2kui::error(this, MBOX_OK, CAPTION, "Der Installations-Assistent (exsetup) konnte nicht gestartet werden."); return; }
	setupPid = pid;
	setStatus(ex03 ? "Der Microsoft Exchange 2003-Installations-Assistent läuft..." : "Der Microsoft Exchange 2000-Installations-Assistent läuft...");
	getApp()->addTimeout(this, ID_SETUP_POLL, 500);
}

long ExAdminWindow::onSetupPoll(FXObject*, FXSelector, void*) {
	int st = 0;
	pid_t r = waitpid(setupPid, &st, WNOHANG);
	if (r == 0) { getApp()->addTimeout(this, ID_SETUP_POLL, 500); return 1; }
	setupPid = 0;
	if (r > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 127)
		ice2kui::error(this, MBOX_OK, CAPTION, "Der Installations-Assistent (exsetup) wurde nicht gefunden.");
	org = organisationName();
	setStatus("");
	reload();
	return 1;
}

long ExAdminWindow::onMailSetup(FXObject*, FXSelector, void*) {
	launchSetup();
	return 1;
}

// Beim Start: Ist Exchange auf diesem Domänencontroller noch nicht
// installiert, den Assistenten anbieten.
void ExAdminWindow::offerSetup() {
	if (!g_haveRoot || !ad.isDC || mailReady) return;
	std::ifstream in(exch::confFile());
	std::string line;
	while (std::getline(in, line)) if (line.compare(0, 13, "organisation=") == 0) return;
	if (ice2kui::question(this, MBOX_YES_NO, CAPTION,
	        "Microsoft Exchange %d ist auf diesem Server noch nicht installiert.\n\n"
	        "Möchten Sie den Installations-Assistenten jetzt starten?", ex03 ? 2003 : 2000) == MBOX_CLICKED_YES)
		launchSetup();
}

// Eigenschaften des virtuellen Exchange-Servers (HTTP): Weboberfläche wählen
void ExAdminWindow::httpProperties() {
	if (!owacore::isSetUp(rootRunner)) { onMailSetup(NULL, 0, NULL); return; }
	owacore::Frontend cur = owacore::currentFrontend(rootRunner);
	FXDialogBox dlg(this, "Eigenschaften von Virtueller Exchange-Server", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,440,0);
	FXVerticalFrame* main = new FXVerticalFrame(&dlg, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8, 0,6);
	FXTabBook* tabs = new FXTabBook(main, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXVerticalFrame* pg = exTab(tabs, "Allgemein");
	exPageHead(pg, ico("httpvs"), "Virtueller Exchange-Server");
	new FXLabel(pg, "Weboberfläche unter /exchange (Outlook Web Access):", NULL, JUSTIFY_LEFT);
	FXDataTarget target;
	FXint choice = cur;
	target.connect(choice);
	for (int i = 0; i < owacore::FE_COUNT; i++) {
		owacore::Frontend fe = (owacore::Frontend)i;
		FXRadioButton* rb = new FXRadioButton(pg, FXString(owacore::frontendTitle(fe)) + (owacore::frontendAvailable(fe) ? "" : " -- folgt"),
		                                      &target, FXDataTarget::ID_OPTION + i, RADIOBUTTON_NORMAL, 0,0,0,0, 20,0,0,0);
		if (!owacore::frontendAvailable(fe)) rb->disable();
	}
	new FXHorizontalSeparator(pg, SEPARATOR_GROOVE | LAYOUT_FILL_X);
	new FXLabel(pg, FXString("Adresse: http://") + fqdn().c_str() + "/exchange\n"
	                "(bei der SOGo-Weboberfläche weitergeleitet nach /SOGo)\n\n"
	                "Mail, Kalender und Kontakte liegen unabhängig davon in\n"
	                "Dovecot und SOGo; der Wechsel ändert keine Daten.", NULL, JUSTIFY_LEFT);
	const bool forms = owacore::formsLogon(rootRunner);
	FXCheckButton* formsBox = nullptr;
	if (ice2kedition::exchange() >= 2003) {
		pg = exTab(tabs, "Einstellungen");
		formsBox = new FXCheckButton(pg, "&Formularbasierte Authentifizierung aktivieren");
		formsBox->setCheck(forms);
		new FXLabel(pg, "Mit: Anmeldeseite von Outlook Web Access, die Sitzung endet nach einiger Zeit von selbst.\n"
		                "Ohne: Anmeldefenster des Browsers, die Sitzung endet erst mit dem Browser.\n\n"
		                "Gilt für Outlook Web Access, nicht für SOGo.", NULL, JUSTIFY_LEFT);
	}
	exOkCancel(&dlg, main, FXDialogBox::ID_ACCEPT);
	if (!dlg.execute(PLACEMENT_OWNER)) return;
	const bool newForms = formsBox ? formsBox->getCheck() : forms;
	if ((choice == cur && newForms == forms) || !requireRoot()) return;
	std::string error;
	getApp()->beginWaitCursor();
	if (newForms != forms && !owacore::setFormsLogon(rootRunner, newForms, error)) {
		getApp()->endWaitCursor();
		ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
		return;
	}
	if (choice == cur) { getApp()->endWaitCursor(); return; }
	bool ok = owacore::setFrontend(rootRunner, (owacore::Frontend)choice, error);
	if (ok && choice == owacore::FE_OWA) {
		std::string out;
		rootRunner({ "systemctl", "enable", "--now", "ice2k-owa" }, out);
	}
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	reload();
}

// Globale Einstellungen -> Nachrichtenübermittlung -> Eigenschaften
void ExAdminWindow::deliveryProperties() {
	if (!mailReady) { onMailSetup(NULL, 0, NULL); return; }
	MsgDeliveryDialog dlg(this, excore::loadFilter(rootRunner), spamcore::load(rootRunner), excore::postconfGet(rootRunner, { "message_size_limit", "smtpd_recipient_limit" }));
	if (!dlg.execute(PLACEMENT_OWNER) || !requireRoot()) return;
	std::string error;
	getApp()->beginWaitCursor();
	bool ok = excore::saveFilter(rootRunner, dlg.cfg, error, mailPaths) && excore::postconfSet(rootRunner, dlg.limits, error, mailPaths) && spamcore::save(rootRunner, dlg.spam, error);
	getApp()->endWaitCursor();
	if (!ok) { ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str()); return; }
	const excore::FilterConfig& c = dlg.cfg;
	if ((!c.useSender && (!c.senders.empty() || c.blankSender)) || (!c.useRecipient && !c.recipients.empty()) ||
	    (!c.useConnection && !(c.blocklists.empty() && c.deny.empty())))
		ice2kui::information(this, MBOX_OK, CAPTION,
			"Die Filter sind gespeichert, wirken aber erst, wenn der virtuelle SMTP-Server sie anwendet:\n\n"
			"Protokolle, SMTP, Virtueller Standardserver für SMTP, Eigenschaften, Allgemein, \"Erweitert...\".");
}

void ExAdminWindow::storeProperties() {
	if (!mailReady) { onMailSetup(NULL, 0, NULL); return; }
	StorePropsDialog dlg(this, ico("mbxstore"), "Postfachspeicher", mailCfg.limits);
	if (!dlg.execute(PLACEMENT_OWNER) || !requireRoot()) return;
	mailCfg.limits = dlg.limits;
	std::string error;
	excore::RusResult rr;
	getApp()->beginWaitCursor();
	const bool ok = excore::saveConfig(rootRunner, mailCfg, error) && excore::runRus(rootRunner, ad, rr, error, mailPaths);
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	reload();
}

long ExAdminWindow::onQueueFind(FXObject*, FXSelector, void*) {
	if (!mailReady) return 1;
	int i = selectedIndex();
	QueueMessagesDialog dlg(this, i >= 0 && i < (int)shownGroups.size() ? shownGroups[i].name : "", localDomains());
	dlg.execute(PLACEMENT_OWNER);
	select(current());
	return 1;
}

long ExAdminWindow::onOutbound(FXObject*, FXSelector, void*) {
	if (!mailReady || !requireRoot()) return 1;
	const bool off = excore::outboundDisabled(rootRunner);
	if (!off && ice2kui::question(this, MBOX_YES_NO, CAPTION,
	        "Möchten Sie die ausgehende E-Mail deaktivieren?\n\nNachrichten an andere Server bleiben in der Warteschlange, bis Sie sie wieder aktivieren.\n"
	        "Zustellung an eigene Postfächer läuft weiter.") != MBOX_CLICKED_YES) return 1;
	std::string error;
	if (!excore::setOutboundDisabled(rootRunner, !off, error)) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	select(current());
	return 1;
}

long ExAdminWindow::onMailStartStop(FXObject*, FXSelector sel, void*) {
	NodeRef r = current();
	if (r.kind != NK_PROTOVS || !mailReady || !requireRoot()) return 1;
	bool start = FXSELID(sel) == ID_MAIL_START;
	std::string out, error;
	getApp()->beginWaitCursor();
	bool ok = true;
	if (r.key == "SMTP") {
		ok = rootRunner({ "systemctl", start ? "start" : "stop", "postfix" }, out) == 0;
		error = trimStr(out);
	} else {
		if (r.key == "POP3") mailCfg.pop3 = start; else mailCfg.imap = start;
		ok = excore::saveConfig(rootRunner, mailCfg, error) && excore::applyDovecot(rootRunner, mailCfg, ad, error, mailPaths);
		if (ok && start) rootRunner({ "systemctl", "start", "dovecot" }, out);
	}
	getApp()->endWaitCursor();
	if (!ok) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	reload();
	return 1;
}

void ExAdminWindow::mailProperties(const std::string& proto) {
	if (!mailReady) { onMailSetup(NULL, 0, NULL); return; }
	std::string error;
	if (proto == "SMTP") {
		auto values = excore::postconfGet(rootRunner, SmtpPropsDialog::keys());
		excore::FilterConfig filter = excore::loadFilter(rootRunner);
		const spamcore::Config spam = spamcore::load(rootRunner);
		SmtpPropsDialog dlg(this, ico("smtp"), values, &filter, spam.on, mailCfg.ownAddressOnly, localDomains());
		if (!dlg.execute(PLACEMENT_OWNER) || !requireRoot()) return;
		getApp()->beginWaitCursor();
		bool ok = excore::postconfSet(rootRunner, dlg.changes(), error, mailPaths);
		if (ok && dlg.filterChanged()) ok = excore::saveFilter(rootRunner, filter, error, mailPaths);
		if (ok && dlg.spam != spam.on) {
			spamcore::Config c = spam;
			c.on = dlg.spam;
			if (!c.on || needRspamd(this)) ok = spamcore::save(rootRunner, c, error);
		}
		if (ok && dlg.ownAddressOnly() != mailCfg.ownAddressOnly) {
			mailCfg.ownAddressOnly = dlg.ownAddressOnly();
			excore::RusResult rr;
			ok = excore::saveConfig(rootRunner, mailCfg, error) && excore::runRus(rootRunner, ad, rr, error, mailPaths);
		}
		getApp()->endWaitCursor();
		if (!ok) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	} else {
		ProtoPropsDialog dlg(this, ico(proto == "POP3" ? "pop3" : "imap4"), proto,
		                     proto == "POP3" ? mailCfg.pop3 : mailCfg.imap, mailCfg.cleartextOnlyTls, ad);
		if (!dlg.execute(PLACEMENT_OWNER) || !requireRoot()) return;
		if (proto == "POP3") mailCfg.pop3 = dlg.enabled(); else mailCfg.imap = dlg.enabled();
		mailCfg.cleartextOnlyTls = dlg.cleartextOnlyTls();
		getApp()->beginWaitCursor();
		bool ok = excore::saveConfig(rootRunner, mailCfg, error);
		if (ok && dlg.renew()) {
			std::string source, host = fqdn();
			std::vector<std::string> names = { host };
			for (auto& n : { mailCfg.mailDomain, "mail." + mailCfg.mailDomain })
				if (std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
			ok = imcore::issueCertificate(rootRunner, mailPaths.caDir, names, mailPaths.certDir + "/mail.crt",
			                              mailPaths.certDir + "/mail.key", "", source, error);
			std::string out;
			if (ok) rootRunner({ "systemctl", "reload", "postfix" }, out);
		}
		if (ok) ok = excore::applyDovecot(rootRunner, mailCfg, ad, error, mailPaths);
		getApp()->endWaitCursor();
		if (!ok) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	}
	reload();
}

long ExAdminWindow::onQueue(FXObject*, FXSelector sel, void*) {
	if (!mailReady || !requireRoot()) return 1;
	std::string error;
	bool ok = true;
	int i = selectedIndex();
	switch (FXSELID(sel)) {
	case ID_QUEUE_FLUSH: ok = excore::queueFlushAll(rootRunner, error); break;
	case ID_QUEUE_RETRY:
		if (i < 0 || i >= (int)shownQueue.size()) return 1;
		ok = excore::queueRetry(rootRunner, shownQueue[i].id, error);
		break;
	case ID_QUEUE_DELETE:
		if (i < 0 || i >= (int)shownQueue.size()) return 1;
		if (ice2kui::question(this, MBOX_YES_NO, CAPTION, "Möchten Sie die Nachricht %s wirklich löschen?\n\n"
		                      "Der Absender erhält keinen Unzustellbarkeitsbericht.", shownQueue[i].id.c_str()) != MBOX_CLICKED_YES)
			return 1;
		ok = excore::queueDelete(rootRunner, shownQueue[i].id, error);
		break;
	}
	if (!ok) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	usleep(300000);
	select(current());
	return 1;
}

void ExAdminWindow::policyProperties(int idx) {
	std::vector<std::string> others;
	for (int i = 0; i < (int)policies.size(); i++) if (i != idx) others.push_back(policies[i].name);
	PolicyDialog dlg(this, ico("recippolicy"), policies[idx], others);
	if (!dlg.execute(PLACEMENT_OWNER) || !requireRoot()) return;
	std::vector<exch::Policy> np = policies;
	np[idx] = dlg.result();
	std::string error;
	if (!excore::savePolicies(rootRunner, np, error)) { ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str()); return; }
	// Text 37200/39978 aus exadmin.dll sinngemäß: Änderungen wirken erst beim Anwenden
	if (ice2kui::question(this, MBOX_YES_NO, "Empfängerrichtlinie",
		"Die Empfängerrichtlinie wurde geändert. Die E-Mail-Adressen der betroffenen\n"
		"Postfächer werden beim nächsten Lauf des Empfängeraktualisierungsdienstes\n"
		"angepasst.\n\nSoll die Richtlinie jetzt angewendet werden?") == MBOX_CLICKED_YES) {
		policies = np;
		onRusNow(NULL, 0, NULL);
	}
	reload();
}

long ExAdminWindow::onPolicyNew(FXObject*, FXSelector, void*) {
	if (!mailReady || !requireRoot()) return 1;
	exch::Policy p;
	exch::AddressTemplate a;
	a.address = "@" + mailCfg.mailDomain;
	a.primary = true;
	p.addresses.push_back(a);
	std::vector<std::string> others;
	for (auto& x : policies) others.push_back(x.name);
	PolicyDialog dlg(this, ico("recippolicy"), p, others);
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	std::vector<exch::Policy> np = policies;
	np.insert(np.begin(), dlg.result());    // neue Richtlinien zuerst (höchste Priorität)
	std::string error;
	if (!excore::savePolicies(rootRunner, np, error)) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	reload();
	return 1;
}

long ExAdminWindow::onPolicyApply(FXObject*, FXSelector, void*) { return onRusNow(NULL, 0, NULL); }

long ExAdminWindow::onPolicyMove(FXObject*, FXSelector sel, void*) {
	int i = selectedIndex();
	if (i < 0 || i >= (int)policies.size() || policies[i].isDefault() || !requireRoot()) return 1;
	int j = FXSELID(sel) == ID_POLICY_UP ? i - 1 : i + 1;
	if (j < 0 || j >= (int)policies.size() || policies[j].isDefault()) return 1;
	std::vector<exch::Policy> np = policies;
	std::swap(np[i], np[j]);
	std::string error;
	if (!excore::savePolicies(rootRunner, np, error)) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	reload();
	list->selectRow(j);
	return 1;
}

long ExAdminWindow::onPolicyDelete(FXObject*, FXSelector, void*) {
	int i = selectedIndex();
	if (i < 0 || i >= (int)policies.size() || policies[i].isDefault() || !requireRoot()) return 1;
	// Text 37200 aus exadmin.dll, gekürzt
	if (ice2kui::question(this, MBOX_YES_NO, "Empfängerrichtlinie",
		"Möchten Sie die Empfängerrichtlinie \"%s\" wirklich löschen?\n\n"
		"Das Löschen einer Empfängerrichtlinie führt nicht zur Neuauswertung von\n"
		"Proxyadressen der Empfänger, denen unter dieser Richtlinie bereits zuvor\n"
		"Proxyadressen zugewiesen wurden.", policies[i].name.c_str()) != MBOX_CLICKED_YES)
		return 1;
	std::vector<exch::Policy> np = policies;
	np.erase(np.begin() + i);
	std::string error;
	if (!excore::savePolicies(rootRunner, np, error)) ice2kui::error(this, MBOX_OK, CAPTION, "%s", error.c_str());
	reload();
	return 1;
}

long ExAdminWindow::onRusNow(FXObject*, FXSelector, void*) {
	if (!mailReady || !requireRoot()) return 1;
	excore::RusResult rr;
	std::string error;
	getApp()->beginWaitCursor();
	bool ok = excore::runRus(rootRunner, ad, rr, error, mailPaths);
	getApp()->endWaitCursor();
	if (!ok) { ice2kui::error(this, MBOX_OK, "Empfängeraktualisierungsdienst", "%s", error.c_str()); return 1; }
	std::string detail;
	for (auto& l : rr.log) detail += "    " + l + "\n";
	ice2kui::information(this, MBOX_OK, "Empfängeraktualisierungsdienst",
		"Aktualisierung abgeschlossen.\n\n"
		"Benutzer im Active Directory: %d\nDavon mit Postfach: %d\nAdressen ergänzt bei: %d Benutzer(n)\n%s%s",
		rr.users, rr.mailboxes, rr.updated, detail.c_str(),
		rr.tablesChanged ? "\nDie Empfängertabellen für Postfix und Dovecot wurden neu geschrieben." : "");
	reload();
	return 1;
}

// "exadmin --rus": Empfängeraktualisierungsdienst ohne Oberfläche (Timer, als root)
static int runRusCli() {
	exch::AdInfo ad = readAd();
	excore::RusResult rr;
	std::string error;
	if (!excore::isSetUp(runCaptured)) { fprintf(stderr, "Exchange-Dienste sind nicht eingerichtet.\n"); return 1; }
	if (!excore::runRus(runCaptured, ad, rr, error)) { fprintf(stderr, "%s\n", error.c_str()); return 1; }
	for (auto& l : rr.log) printf("%s\n", l.c_str());
	printf("Empfängeraktualisierungsdienst: %d Benutzer, %d Postfach/Postfächer, %d aktualisiert%s\n",
	       rr.users, rr.mailboxes, rr.updated, rr.tablesChanged ? ", Tabellen neu geschrieben" : "");
	return 0;
}

int main(int argc, char* argv[]) {
	if (argc > 1 && std::string(argv[1]) == "--rus") return runRusCli();
	FXApp application("ExAdmin", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	app = &application;
	application.init(argc, argv);
	std::string probeOut;
	g_haveRoot = (runAsRootCaptured({ "true" }, probeOut) == 0);
	ExAdminWindow* win = new ExAdminWindow(&application);
	application.create();
	if (!g_haveRoot)
		ice2kui::warning(win, MBOX_OK, "Keine Root-Rechte",
			"Es wurden keine Root-Rechte erlangt.\n\nDie Anzeige funktioniert, Änderungen sind nicht möglich.");
	win->offerSetup();
	return application.run();
}
