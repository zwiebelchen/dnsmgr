// remoteapp.cpp -- "RemoteApp-Manager" für ice2k
//
// Richtet die RemoteApp-Dienste aus zwiebelchen/weston-mirror und
// zwiebelchen/weston-rail-web ein und verwaltet die veröffentlichten
// Programme. RemoteApp gibt es seit Windows Server 2008 ("TS RemoteApp-
// Manager"); unter 2000 und 2003 ist es ein Zusatz und heißt auch so.

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "railcore.h"
#include "../common/edition/edition.h"
#include "../dnsmgr/dnscore.h"
#include "../common/mmc/mmc.h"
#include "../common/svcprobe/svcprobe.h"
#include "../common/ui/msgbox.h"
#include "../common/ui/dlg.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <strings.h>
#include <dirent.h>
#include <fcntl.h>
#include <grp.h>
#include <fstream>
#include <memory>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

static const FXuint BUTTON = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK;
static const char* const APPS = "/etc/weston-rail/apps.conf";
static const char* const DROPIN = "/etc/systemd/system/weston-rail-broker.service.d/zz-ice2k.conf";
static bool g_haveRoot = false;

static FXString programTitle() {
	const auto v = ice2kedition::tools();
	return v >= ice2kedition::Srv08R2 ? "RemoteApp-Manager" : v >= ice2kedition::Srv08 ? "TS RemoteApp-Manager" : "RemoteApp-Manager (Zusatz)";
}

static pid_t start(std::vector<std::string> args, bool root, int& in, int& out) {
	if (root) args.insert(args.begin(), "i2ksudo");
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back(&a[0]);
	argv.push_back(NULL);
	int o[2], i[2];
	if (pipe(o) != 0 || pipe(i) != 0) return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(i[0], STDIN_FILENO);
		dup2(o[1], STDOUT_FILENO);
		dup2(o[1], STDERR_FILENO);
		for (int fd : { o[0], o[1], i[0], i[1] }) close(fd);
		execvp(argv[0], argv.data());
		_exit(127);
	}
	close(o[1]);
	close(i[0]);
	fcntl(o[0], F_SETFD, FD_CLOEXEC);
	fcntl(i[1], F_SETFD, FD_CLOEXEC);
	in = i[1];
	out = o[0];
	return pid;
}

static int run(const std::vector<std::string>& args, std::string& out, bool root, const std::string& input = "") {
	int in, o;
	const pid_t pid = start(args, root, in, o);
	if (pid < 0) return -1;
	for (size_t sent = 0; sent < input.size();) {
		ssize_t n = write(in, input.data() + sent, input.size() - sent);
		if (n < 0 && errno == EINTR) continue;
		if (n <= 0) { out = strerror(errno); break; }
		sent += (size_t)n;
	}
	close(in);
	char buf[4096];
	ssize_t n;
	while ((n = read(o, buf, sizeof(buf))) > 0) out.append(buf, n);
	close(o);
	int status = 0;
	waitpid(pid, &status, 0);
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static std::string slurp(const std::string& f) { std::ifstream in(f); std::stringstream s; s << in.rdbuf(); return s.str(); }

// ---------------------------------------------------------------------
// Fenster mit der laufenden Ausgabe der Einrichtung
// ---------------------------------------------------------------------
class SetupLog : public FXDialogBox {
	FXText* text;
	FXButton* done;
	FXLabel* state;
	FXProgressBar* bar;
	pid_t pid = 0;
	int fd = -1;
	int step = 0;
	std::string rest;
	enum { ID_OUTPUT = FXDialogBox::ID_LAST, ID_TICK };
public:
	bool ok = false;
	SetupLog(FXWindow* owner, const FXString& title, const std::string& script)
		: FXDialogBox(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_RESIZE, 0,0,640,400, 10,10,10,10, 0,6) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT, 0,0,0,0, 0,0,2,0);
		done = new FXButton(b, "&Schließen", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT, 0,0,0,0, 16,16,3,3);
		done->disable();
		state = new FXLabel(this, "Die Programme werden aus den Quellen gebaut. Das dauert einige Minuten.", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
		bar = new FXProgressBar(this, NULL, 0, PROGRESSBAR_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		bar->setTotal(100);
		FXPacker* p = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		text = new FXText(p, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		int in;
		pid = start({ "bash", "-c", script }, true, in, fd);
		if (pid > 0) { ::close(in); fcntl(fd, F_SETFL, O_NONBLOCK); getApp()->addInput(fd, INPUT_READ, this, ID_OUTPUT); }
		getApp()->addTimeout(this, ID_TICK, 400);
	}
	virtual ~SetupLog() { getApp()->removeTimeout(this, ID_TICK); if (fd >= 0) { getApp()->removeInput(fd, INPUT_READ); ::close(fd); } }
	void output() {
		char buf[8192];
		ssize_t n;
		while ((n = read(fd, buf, sizeof(buf))) > 0) rest.append(buf, n);
		const bool end = n == 0 || (errno != EAGAIN && errno != EINTR);
		// nur ganze Zeilen, ohne Steuerzeichen der Fortschrittsanzeigen
		size_t cut = end ? rest.size() : rest.rfind('\n') == std::string::npos ? 0 : rest.rfind('\n') + 1;
		std::string add;
		for (size_t i = 0; i < cut; i++) {
			const unsigned char c = rest[i];
			if (c == 27) { while (i < cut && !isalpha((unsigned char)rest[i])) i++; continue; }
			if (c == '\r') { add += '\n'; continue; }
			if (c >= 32 || c == '\n' || c == '\t') add += (char)c;
		}
		// Ninja meldet "[12/345] ..."
		for (size_t p = add.find('['); p != std::string::npos; p = add.find('[', p + 1)) { int a, b; char x; if (sscanf(add.c_str() + p, "[%d/%d%c", &a, &b, &x) == 3 && x == ']' && b > 0) { step = 100 * a / b; bar->setProgress(step); } }
		rest.erase(0, cut);
		if (!add.empty()) {
			text->appendText(add.c_str(), (FXint)add.size());
			if (text->getLength() > 400000) text->removeText(0, text->nextLine(200000));
			text->makePositionVisible(text->getLength());
		}
		if (!end) return;
		getApp()->removeInput(fd, INPUT_READ);
		::close(fd);
		fd = -1;
		int status = 0;
		waitpid(pid, &status, 0);
		ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
		getApp()->removeTimeout(this, ID_TICK);
		bar->setProgress(ok ? 100 : 0);
		state->setText(ok ? "Die Einrichtung ist abgeschlossen." : "Die Einrichtung ist fehlgeschlagen. Die Ursache steht am Ende der Ausgabe.");
		done->enable();
		done->setFocus();
	}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (sel == FXSEL(SEL_IO_READ, ID_OUTPUT)) { output(); return 1; }
		if (sel == FXSEL(SEL_TIMEOUT, ID_TICK)) { if (!step) bar->setProgress((bar->getProgress() + 3) % 100); getApp()->addTimeout(this, ID_TICK, 400); return 1; }
		// Mittendrin schließen ließe einen halben Bau als root zurück.
		if (fd >= 0 && (sel == FXSEL(SEL_COMMAND, ID_CANCEL) || sel == FXSEL(SEL_COMMAND, ID_ACCEPT) || FXSELTYPE(sel) == SEL_CLOSE)) return 1;
		return FXDialogBox::handle(s, sel, p);
	}
};

// ---------------------------------------------------------------------
// Programm bearbeiten
// ---------------------------------------------------------------------
class AppDialog : public FXDialogBox {
	FXTextField *title, *name, *command, *icon, *group, *groups;
	FXCheckButton *arguments, *restrictGroups;
	enum { ID_BROWSE = FXDialogBox::ID_LAST, ID_TITLEFIELD };
	bool fresh;
public:
	rail::App app;
	AppDialog(FXWindow* owner, const rail::App& a, const rail::AppsFile& file) : FXDialogBox(owner, a.name.empty() ? "RemoteApp-Programm hinzufügen" : FXString("Eigenschaften von ") + a.name.c_str(), DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 12,12,12,12, 0,8), fresh(a.name.empty()), app(a) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,4,0, 6,0);
		new FXButton(b, "OK", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "Abbrechen", NULL, this, ID_CANCEL, BUTTON, 0,0,0,0, 14,14,3,3);
		FXMatrix* m = new FXMatrix(this, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 10,6);
		auto field = [&](const char* l, const std::string& v, FXComposite* p, FXSelector sel = 0) {
			if (l) new FXLabel(m, l, NULL, LAYOUT_CENTER_Y | JUSTIFY_LEFT);
			FXTextField* f = new FXTextField(p ? p : m, 42, sel ? this : NULL, sel, FRAME_SUNKEN | FRAME_THICK | LAYOUT_CENTER_Y);
			f->setText(v.c_str());
			return f;
		};
		title = field("&Anzeigename:", a.title, NULL, ID_TITLEFIELD);
		name = field("A&lias:", a.name, NULL);
		new FXLabel(m, "&Befehl:", NULL, LAYOUT_CENTER_Y | JUSTIFY_LEFT);
		FXHorizontalFrame* h = new FXHorizontalFrame(m, 0, 0,0,0,0, 0,0,0,0, 6,0);
		command = field(NULL, a.command, h);
		new FXButton(h, "&Durchsuchen...", NULL, this, ID_BROWSE, BUTTON, 0,0,0,0, 10,10,2,2);
		icon = field("&Symbol (Name oder Datei):", a.icon, NULL);
		group = field("Anwendungsgruppe (Alias):", a.group, NULL);
		std::string available;
		for (const auto& g : file.groups) available += (available.empty() ? "" : ", ") + g.name;
		new FXLabel(m, "Vorhandene Gruppen:", NULL, JUSTIFY_LEFT);
		new FXLabel(m, available.empty() ? "(keine)" : available.c_str(), NULL, JUSTIFY_LEFT);
		restrictGroups = new FXCheckButton(m, "Zusätzliche Gruppenprüfung");
		restrictGroups->setCheck(a.restrictGroups);
		groups = field(NULL, a.allowedGroups, NULL);
		new FXLabel(this, "Zusätzliche NSS-Gruppen: Komma-Liste, * = alle, leer = niemand.\n"
			"Ohne zusätzliche Prüfung erbt die App die Rechte ihrer Anwendungsgruppe.", NULL, JUSTIFY_LEFT);
		arguments = new FXCheckButton(this, "Befehlszeilen&argumente des Clients zulassen");
		arguments->setCheck(a.clientArguments);
		new FXLabel(this, "Der Client startet das Programm über den Alias (||alias). Ohne Symbol nimmt der\nArbeitsbereich das aus dem Startmenüeintrag.", NULL, JUSTIFY_LEFT);
	}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (sel == FXSEL(SEL_CHANGED, ID_TITLEFIELD)) { if (fresh) name->setText(rail::makeName(title->getText().text()).c_str()); return 1; }
		if (sel == FXSEL(SEL_COMMAND, ID_BROWSE)) {
			const FXString f = FXFileDialog::getOpenFilename(this, "Programm wählen", "/usr/bin/");
			if (!f.empty()) command->setText(f);
			return 1;
		}
		if (sel == FXSEL(SEL_COMMAND, ID_ACCEPT)) {
			app.title = FXString(title->getText()).trim().text();
			app.name = FXString(name->getText()).trim().text();
			app.command = FXString(command->getText()).trim().text();
			app.icon = FXString(icon->getText()).trim().text();
			app.clientArguments = arguments->getCheck();
			app.group = FXString(group->getText()).trim().text();
			app.restrictGroups = restrictGroups->getCheck();
			app.allowedGroups = app.restrictGroups ? FXString(groups->getText()).trim().text() : "";
			const std::string e = rail::checkApp(app);
			if (!e.empty()) { ice2kui::error(this, MBOX_OK, programTitle().text(), "%s", e.c_str()); return 1; }
		}
		return FXDialogBox::handle(s, sel, p);
	}
};

// Verwaltung der logischen Anwendungsgruppen, nicht der AD-Mitglieder.
class AccessDialog : public FXDialogBox {
	FXCheckButton *webRestricted, *rdpRestricted, *appRestricted;
	FXTextField *webGroups, *rdpGroups;
	FXLabel *rdpNote;
	enum { ID_RDPSWITCH = FXDialogBox::ID_LAST };
	void showRdp() {
		const bool on = rdpRestricted->getCheck();
		if (on) rdpGroups->enable(); else rdpGroups->disable();
		rdpNote->setText(on
			? "Nur Mitglieder dieser Gruppen dürfen sich per RDP anmelden. Das gilt auch für Administratoren.\nLaufende Sitzungen bleiben bestehen. Web Access hat seine eigene Regel (oben)."
			: "Hinweis: Zurzeit darf sich jedes gültige Konto per RDP anmelden, auch ohne zugewiesene\nProgramme. Windows verlangt dafür die Gruppe \"Remotedesktopbenutzer\".");
	}
	FXText *groupList;
public:
	rail::AppsFile policy;
	AccessDialog(FXWindow* owner, const rail::AppsFile& file)
		: FXDialogBox(owner, "Gruppen und Rechte", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE | DECOR_RESIZE,
			0,0,600,540,12,12,12,12,0,8), policy(file) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,4,0, 6,0);
		new FXButton(b, "OK", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "Abbrechen", NULL, this, ID_CANCEL, BUTTON, 0,0,0,0, 14,14,3,3);
		FXVerticalFrame* f = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,6);
		webRestricted = new FXCheckButton(f, "Web Access auf folgende NSS-/AD-Gruppen beschränken");
		webRestricted->setCheck(file.restrictWeb);
		webGroups = new FXTextField(f, 50, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		webGroups->setText(file.webGroups.c_str());
		rdpRestricted = new FXCheckButton(f, "RDP-Anmeldung am Sitzungshost auf folgende NSS-/AD-Gruppen beschränken", this, ID_RDPSWITCH);
		rdpRestricted->setCheck(file.restrictRdp);
		rdpGroups = new FXTextField(f, 50, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		rdpGroups->setText(file.rdpGroups.c_str());
		rdpNote = new FXLabel(f, " \n ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
		showRdp();
		appRestricted = new FXCheckButton(f, "Anwendungsrechte erzwingen (nicht zugewiesene Apps sperren)");
		bool implicit = !file.groups.empty();
		for (const auto& a : file.apps) implicit = implicit || !a.group.empty() || a.restrictGroups;
		appRestricted->setCheck(file.requireAppGroups || implicit);
		new FXLabel(f, "Anwendungsgruppen: eine Zeile je Gruppe, Format Alias=AD-Gruppe1, AD-Gruppe2", NULL, JUSTIFY_LEFT);
		groupList = new FXText(f, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		std::string entries;
		for (const auto& g : file.groups) entries += g.name + "=" + g.allowedGroups + "\n";
		groupList->setText(entries.c_str());
		new FXLabel(f, "* = alle authentifizierten Konten, leer = niemand.\n"
			"AD-Gruppen müssen auf dem Server mit getent group NAME verfügbar sein.\n"
			"Weisen Sie Programme in ihren Eigenschaften einer Anwendungsgruppe zu.", NULL, JUSTIFY_LEFT);
	}
	long handle(FXObject* sender, FXSelector sel, void* data) override {
		if (sel == FXSEL(SEL_COMMAND, ID_RDPSWITCH)) {
			// Vorschlag wie bei Windows, wenn es die Gruppe hier gibt
			if (rdpRestricted->getCheck() && rdpGroups->getText().empty())
				for (const char* g : { "Remotedesktopbenutzer", "Remote Desktop Users", "BUILTIN\\Remote Desktop Users" })
					if (getgrnam(g)) { rdpGroups->setText(g); break; }
			showRdp();
			if (rdpRestricted->getCheck()) rdpGroups->setFocus();
			return 1;
		}
		if (sel == FXSEL(SEL_COMMAND, ID_ACCEPT)) {
			const std::string rdp = FXString(rdpGroups->getText()).trim().text();
			if (rdpRestricted->getCheck() && rdp.empty() &&
			    ice2kui::question(this, MBOX_YES_NO, programTitle().text(),
				"Für die RDP-Anmeldung ist keine Gruppe eingetragen. Dann kann sich niemand mehr per RDP anmelden.\n\nMöchten Sie fortfahren?") != MBOX_CLICKED_YES) return 1;
			std::vector<rail::AppGroup> groups;
			std::istringstream input(groupList->getText().text());
			for (std::string line; std::getline(input, line); ) {
				FXString l(line.c_str()); l.trim();
				if (l.empty()) continue;
				const size_t eq = line.find('=');
				if (eq == std::string::npos) {
					ice2kui::error(this, MBOX_OK, programTitle().text(), "Jede Gruppenzeile braucht Alias=Benutzergruppen.");
					return 1;
				}
				rail::AppGroup g{FXString(line.substr(0, eq).c_str()).trim().text(),
					FXString(line.substr(eq + 1).c_str()).trim().text()};
				if (g.name.empty() || g.name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_.") != std::string::npos) {
					ice2kui::error(this, MBOX_OK, programTitle().text(), "Ungültiger Gruppenalias: %s", g.name.c_str());
					return 1;
				}
				groups.push_back(g);
			}
			bool implicit = !groups.empty();
			for (const auto& a : policy.apps) implicit = implicit || !a.group.empty() || a.restrictGroups;
			const bool required = appRestricted->getCheck() || implicit;
			if (!required && policy.requireAppGroups &&
			    ice2kui::question(this, MBOX_YES_NO, programTitle().text(),
				"Anwendungsrechte deaktivieren? Nicht zugewiesene Programme werden wieder für alle angemeldeten Benutzer freigegeben.") != MBOX_CLICKED_YES) return 1;
			if (required && !policy.requireAppGroups &&
			    ice2kui::question(this, MBOX_YES_NO, programTitle().text(),
				"Programme ohne Anwendungsgruppe oder eigene Rechte werden gesperrt. Fortfahren?") != MBOX_CLICKED_YES) return 1;
			policy.restrictRdp = rdpRestricted->getCheck();
			policy.rdpGroups = rdp;
			policy.setAccess(webRestricted->getCheck(), FXString(webGroups->getText()).trim().text(), required, groups);
		}
		return FXDialogBox::handle(sender, sel, data);
	}
};

static std::string absolute(const std::string& command) {
	std::string cmd = command.substr(0, command.find(' ')), rest = command.size() > cmd.size() ? command.substr(cmd.size()) : "";
	if (cmd.empty() || cmd[0] == '/') return command;
	for (const char* d : { "/usr/local/bin/", "/usr/bin/", "/bin/", "/usr/games/" }) if (access((d + cmd).c_str(), X_OK) == 0) return d + cmd + rest;
	return "";
}

// Auswahl aus dem Startmenü, wie der Assistent von Windows Server 2008.
class PickDialog : public FXDialogBox {
	mmc::List* list;
	std::vector<rail::App> all;
public:
	bool other = false;
	enum { ID_OTHER = FXDialogBox::ID_LAST };
	PickDialog(FXWindow* owner, FXIcon* ic, const rail::AppsFile& have) : FXDialogBox(owner, "RemoteApp-Programme hinzufügen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE | DECOR_RESIZE, 0,0,520,400, 12,12,12,12, 0,6) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,4,0, 6,0);
		new FXButton(b, "&Anderes Programm...", NULL, this, ID_OTHER, BUTTON, 0,0,0,0, 10,10,3,3);
		new FXButton(b, "Abbrechen", NULL, this, ID_CANCEL, BUTTON | LAYOUT_RIGHT, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "OK", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT | LAYOUT_RIGHT, 0,0,0,0, 14,14,3,3);
		new FXLabel(this, "Wählen Sie die Programme, die als RemoteApp verfügbar sein sollen:", NULL, JUSTIFY_LEFT);
		FXPacker* p = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		list = new mmc::List(p, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		list->setMultiSelect(true);
		list->appendHeader("Name", NULL, 210);
		list->appendHeader("Befehl", NULL, 270);
		for (const std::string dir : { "/usr/share/applications/", "/usr/local/share/applications/" }) if (DIR* d = opendir(dir.c_str())) {
			while (dirent* e = readdir(d)) {
				const std::string n = e->d_name;
				rail::App a;
				if (n.size() < 9 || n.substr(n.size() - 8) != ".desktop" || !rail::parseDesktop(slurp(dir + n), a)) continue;
				a.command = absolute(a.command);
				if (!a.command.empty() && !have.has(a.name)) all.push_back(a);
			}
			closedir(d);
		}
		std::sort(all.begin(), all.end(), [](const rail::App& x, const rail::App& y) { return strcasecmp(x.title.c_str(), y.title.c_str()) < 0; });
		for (auto& a : all) list->appendItem(FXString(a.title.c_str()) + "\t" + a.command.c_str(), ic, ic);
	}
	std::vector<rail::App> chosen() const { std::vector<rail::App> v; for (int r : list->selectedRows()) v.push_back(all[r]); return v; }
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (sel == FXSEL(SEL_COMMAND, ID_OTHER)) { other = true; return FXDialogBox::handle(s, FXSEL(SEL_COMMAND, ID_ACCEPT), p); }
		return FXDialogBox::handle(s, sel, p);
	}
};

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
struct Component { const char *name, *unit, *what, *script; int port; };
static const Component COMPONENTS[] = {
	{ "RemoteApp-Sitzungshost", "weston-rail-broker", "nimmt RDP-Verbindungen an, eine Sitzung je Benutzer", rail::INSTALL_SERVER, 0 },
	{ "RemoteApp- und Desktopverbindung", "weston-rail-feed", "Arbeitsbereich für Startmenü und \"Windows App\"", rail::INSTALL_SERVER, 443 },
	{ "Web Access", "weston-rail-web", "RemoteApps im Browser", rail::INSTALL_WEB, 8081 },
};
enum { BROKER, FEED, WEB, COMPONENT_COUNT };

class RemoteApp : public FXMainWindow {
	FXDECLARE(RemoteApp)
	mmc::List *parts = NULL, *apps = NULL;
	FXTextField* portField = NULL;
	FXLabel *portNote = NULL, *webNote = NULL, *rdpNote = NULL, *status = NULL;
	rail::WebSite web;
	bool published = false;
	FXIcon *icoProg, *icoOn, *icoOff, *icoNone;
	svcprobe::UnitState state[COMPONENT_COUNT];
	std::string brokerArgs;
	int port = 3389;
	rail::AppsFile file;
	std::string host;

	int part() const { return parts->currentRow(); }
	int current() const { const int r = apps->currentRow(); return r < (int)file.apps.size() ? r : -1; }
	bool installed(int i) const { return state[i].installed(); }
	void refresh();
	bool saveApps();
	std::string listeners() const { std::string o; run({ "ss", "-tlnpH" }, o, g_haveRoot); return o; }
	bool setPort(int p);
	bool startPart(int i);
	void publishWeb();
	bool offerDns(const std::string& name, std::string& said);
	bool fail(const char* what, const std::string& out) { ice2kui::error(this, MBOX_OK, programTitle().text(), "%s\n\n%s", what, out.substr(out.size() > 900 ? out.size() - 900 : 0).c_str()); return false; }
protected:
	RemoteApp() {}
public:
	enum { ID_PARTS = FXMainWindow::ID_LAST, ID_APPS, ID_INSTALL, ID_START, ID_STOP, ID_PORT, ID_ADD, ID_EDIT, ID_REMOVE, ID_RDP, ID_PUBLISH, ID_BROWSER, ID_TSADMIN, ID_GATEWAY, ID_ACCESS, ID_REFRESH };
	RemoteApp(FXApp* a);
	virtual void create();
	long onCommand(FXObject*, FXSelector, void*);
	long onUpdate(FXObject*, FXSelector, void*);
	long onDouble(FXObject*, FXSelector, void*) { return onCommand(NULL, FXSEL(SEL_COMMAND, ID_EDIT), NULL); }
};
FXDEFMAP(RemoteApp) RemoteAppMap[] = {
	FXMAPFUNCS(SEL_COMMAND, RemoteApp::ID_INSTALL, RemoteApp::ID_REFRESH, RemoteApp::onCommand),
	FXMAPFUNCS(SEL_UPDATE, RemoteApp::ID_INSTALL, RemoteApp::ID_REFRESH, RemoteApp::onUpdate),
	FXMAPFUNC(SEL_DOUBLECLICKED, RemoteApp::ID_APPS, RemoteApp::onDouble),
};
FXIMPLEMENT(RemoteApp, FXMainWindow, RemoteAppMap, ARRAYNUMBER(RemoteAppMap))

RemoteApp::RemoteApp(FXApp* a) : FXMainWindow(a, programTitle(), NULL, NULL, DECOR_ALL, 0,0, 720,560, 10,10,10,10, 0,8) {
	auto png = [&](const unsigned char* d) { FXIcon* i = new FXPNGIcon(a, d, 0, IMAGE_NEAREST); i->create(); return i; };
	icoProg = png(resico_ra_prog); icoOn = png(resico_ra_on); icoOff = png(resico_ra_off); icoNone = png(resico_ra_none);
	setMiniIcon(png(resico_ra_app));
	setIcon(new FXGIFIcon(a, resico_remoteapp_32));
	run({ "hostname", "-f" }, host, false);
	host = host.substr(0, host.find_first_of(" \n"));
	if (host.empty() || host == "localhost") { char h[256] = ""; gethostname(h, sizeof(h) - 1); host = h; }

	FXHorizontalFrame* bottom = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X, 0,0,0,0, 0,0,2,0, 6,0);
	new FXButton(bottom, "&Terminaldiensteverwaltung", NULL, this, ID_TSADMIN, BUTTON, 0,0,0,0, 10,10,3,3);
	new FXButton(bottom, "&Schließen", NULL, this, ID_CLOSE, BUTTON | LAYOUT_RIGHT, 0,0,0,0, 16,16,3,3);
	status = new FXLabel(bottom, " ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	if (ice2kedition::tools() < ice2kedition::Srv08)
		new FXLabel(this, "RemoteApp kam erst mit Windows Server 2008. Hier ist es ein Zusatz zu den Terminaldiensten.", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);

	FXGroupBox* g = new FXGroupBox(this, "Rollendienste", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,10, 0,6);
	FXHorizontalFrame* h = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,0);
	FXPacker* p = new FXPacker(h, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,96, 0,0,0,0);
	parts = new mmc::List(p, this, ID_PARTS, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	parts->appendHeader("Rollendienst", NULL, 205);
	parts->appendHeader("Status", NULL, 100);
	parts->appendHeader("Beschreibung", NULL, 260);
	FXVerticalFrame* v = new FXVerticalFrame(h, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,5);
	auto button = [&](FXComposite* f, const char* t, FXSelector s) { new FXButton(f, t, NULL, this, s, BUTTON, 0,0,0,0, 10,10,2,2); };
	button(v, "&Installieren...", ID_INSTALL);
	button(v, "Sta&rten", ID_START);
	button(v, "&Beenden", ID_STOP);
	h = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
	new FXLabel(h, "&Port des Sitzungshosts:", NULL, LAYOUT_CENTER_Y);
	portField = new FXTextField(h, 6, this, ID_PORT, TEXTFIELD_ENTER_ONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_CENTER_Y);
	button(h, "Ü&bernehmen", ID_PORT);
	portNote = new FXLabel(h, " ", NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
	h = new FXHorizontalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 6,0);
	button(h, "&Web Access veröffentlichen...", ID_PUBLISH);
	button(h, "Im Browser öff&nen", ID_BROWSER);
	button(h, "RD-&Gateway...", ID_GATEWAY);
	webNote = new FXLabel(h, " ", NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
	rdpNote = new FXLabel(g, " ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);

	g = new FXGroupBox(this, "RemoteApp-Programme", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,6,10, 0,6);
	h = new FXHorizontalFrame(g, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 8,0);
	p = new FXPacker(h, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	apps = new mmc::List(p, this, ID_APPS, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	apps->appendHeader("Name", NULL, 150);
	apps->appendHeader("Alias", NULL, 90);
	apps->appendHeader("Befehl", NULL, 170);
	apps->appendHeader("Gruppe", NULL, 100);
	apps->appendHeader("Argumente", NULL, 90);
	v = new FXVerticalFrame(h, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,5);
	button(v, "&Hinzufügen...", ID_ADD);
	button(v, "&Eigenschaften...", ID_EDIT);
	button(v, "Ent&fernen", ID_REMOVE);
	button(v, "RDP-&Datei erstellen...", ID_RDP);
	new FXFrame(v, LAYOUT_FIX_HEIGHT, 0,0,0,8);
	button(v, "&Gruppen und Rechte...", ID_ACCESS);
	button(v, "&Aktualisieren", ID_REFRESH);
}

void RemoteApp::create() {
	FXMainWindow::create();
	refresh();
	show(PLACEMENT_SCREEN);
}

void RemoteApp::refresh() {
	const int p = parts->currentRow(), a = apps->currentRow();
	parts->clearItems();
	for (int i = 0; i < COMPONENT_COUNT; i++) {
		state[i] = svcprobe::unitState(svcprobe::localRunner(), COMPONENTS[i].unit);
		const bool have = installed(i), on = state[i].running();
		parts->appendItem(FXString(COMPONENTS[i].name) + "\t" + (!have ? "Nicht installiert" : on ? "Wird ausgeführt" : state[i].failed() ? "Fehlgeschlagen" : "Beendet") + "\t" + COMPONENTS[i].what, !have ? icoNone : on ? icoOn : icoOff, !have ? icoNone : on ? icoOn : icoOff);
	}
	std::string env;
	run({ "systemctl", "show", "-p", "Environment", "weston-rail-broker" }, env, false);
	brokerArgs = rail::brokerArgs(env);
	port = rail::portFromArgs(brokerArgs);
	portField->setText(FXStringVal(port));
	const std::string who = rail::listener(listeners(), port);
	const bool foreign = !who.empty() && who.compare(0, 11, "weston-rail") != 0;
	portNote->setText(foreign ? FXString("Achtung: Diesen Port belegt bereits \"") + who.c_str() + "\"." : port == 3389 ? FXString("Standard; xrdp braucht dann einen anderen.") : FXString("Clients verbinden sich mit ") + host.c_str() + ":" + FXStringVal(port));
	published = rail::readWebSite(slurp(rail::WEB_SITE), web) && access("/etc/apache2/sites-enabled/ice2k-webaccess.conf", F_OK) == 0;
	webNote->setText(!installed(WEB) ? FXString("Web Access ist nicht installiert.") : published ? FXString("Adresse: ") + web.url().c_str() + (state[WEB].running() ? "" : "  (Dienst beendet)") : FXString("Web Access ist noch nicht veröffentlicht."));
	file = rail::AppsFile(slurp(APPS));
	rdpNote->setText(!file.restrictRdp ? FXString("RDP-Anmeldung: jedes gültige Konto. Einschränken unter \"Gruppen und Rechte...\"") : FXString("RDP-Anmeldung: ") + (file.rdpGroups.empty() ? "niemand" : file.rdpGroups == "*" ? "alle Konten außer root" : ("nur Mitglieder von " + file.rdpGroups).c_str()));
	apps->clearItems();
	for (auto& x : file.apps) apps->appendItem(FXString(x.title.empty() ? x.name.c_str() : x.title.c_str()) + "\t" + x.name.c_str() + "\t" + x.command.c_str() + "\t" + (x.group.empty() ? (x.restrictGroups ? "Einzelrechte" : "-") : x.group.c_str()) + "\t" + (x.clientArguments ? "Zugelassen" : "Nicht zugelassen"), icoProg, icoProg);
	parts->selectRow(p < 0 ? 0 : p);
	if (a >= 0) apps->selectRow(FXMIN(a, (int)file.apps.size() - 1));
	status->setText(g_haveRoot ? " " : "  Ohne Root-Rechte: nur Anzeige");
}

long RemoteApp::onUpdate(FXObject* o, FXSelector sel, void*) {
	bool on = g_haveRoot;
	const int p = part();
	switch (FXSELID(sel)) {
	case ID_INSTALL:
		if (FXButton* b = dynamic_cast<FXButton*>(o)) { const FXString t = p >= 0 && installed(p) ? "Neue &Version..." : "&Installieren..."; if (b->getText() != t) b->setText(t); }
		on = on && p >= 0;
		break;
	case ID_START: on = on && p >= 0 && installed(p) && !state[p].running(); break;
	case ID_STOP: on = on && p >= 0 && state[p].running(); break;
	case ID_PORT: on = on && installed(BROKER); break;
	case ID_ACCESS: case ID_ADD: on = on && installed(BROKER); break;
	case ID_EDIT: case ID_REMOVE: on = on && current() >= 0; break;
	case ID_RDP: on = current() >= 0; break;
	case ID_PUBLISH: on = on && installed(WEB); break;
	case ID_BROWSER: on = published; break;
	default: on = true;
	}
	o->handle(this, FXSEL(SEL_COMMAND, on ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

bool RemoteApp::saveApps() {
	std::string out;
	// Publish only an atomically validated file. Legacy installations can
	// still edit their unprotected list; never enable ACLs on old backends.
	const char* script =
		"set -e; mkdir -p /etc/weston-rail; "
		"tmp=$(mktemp /etc/weston-rail/apps.conf.XXXXXX); trap 'rm -f \"$tmp\"' EXIT; "
		"cat > \"$tmp\"; "
		"if [ \"$2\" = 1 ]; then "
		"  command -v weston-rail-access >/dev/null || { echo 'Bitte Sitzungshost und Web Access aktualisieren.'; exit 1; }; "
		"  weston-rail-access --ready; "
		"  if systemctl is-active --quiet weston-rail-web; then "
		"    python3 -c 'import json,sys,urllib.request; assert json.load(urllib.request.urlopen(\"http://127.0.0.1:\"+sys.argv[1]+\"/api/policy-version\", timeout=5))[\"version\"] == 1' \"$3\" || { echo 'Bitte Web Access aktualisieren und neu starten.'; exit 1; }; "
		"  fi; "
		"fi; "
		"if command -v weston-rail-access >/dev/null; then weston-rail-access --validate \"$tmp\"; fi; "
		"chmod 644 \"$tmp\"; mv \"$tmp\" \"$1\"";
	const std::string policy = file.policyConfigured() ? "1" : "0";
	std::string exec;
	run({"systemctl", "show", "-p", "ExecStart", "weston-rail-web"}, exec, false);
	if (run({"sh", "-c", script, "sh", APPS, policy, std::to_string(rail::backendPort(exec))}, out, true, file.text()) == 0) return true;
	return fail("Die Liste der RemoteApp-Programme konnte nicht gespeichert werden:", out);
}

// Port des Brokers über ein Drop-in; andere Optionen (--name, --keytab)
// bleiben. Der Arbeitsbereich nennt den Clients die neue Adresse.
bool RemoteApp::setPort(int p) {
	std::string out;
	const std::string args = rail::argsWithPort(brokerArgs, p);
	if (run({ "sh", "-c", "mkdir -p \"$(dirname \"$1\")\" && cat > \"$1\" && systemctl daemon-reload && systemctl try-restart weston-rail-broker", "sh", DROPIN }, out, true, rail::dropIn(args)) != 0)
		return fail("Der Port konnte nicht geändert werden:", out);
	const std::string address = rail::adjustAddress(file.address, host, port, p);
	brokerArgs = args;
	port = p;
	if (address.empty()) return true;
	file.setWorkspace("address", address);
	return saveApps();
}

bool RemoteApp::startPart(int i) {
	if (i == BROKER) {
		const std::string who = rail::listener(listeners(), port);
		if (!who.empty() && who.compare(0, 11, "weston-rail") != 0) {
			const int other = port == 3389 ? 3390 : port + 1;
			if (ice2kui::question(this, MBOX_YES_NO, programTitle().text(),
			        "Port %d belegt bereits \"%s\" (Terminaldienste mit ganzem Desktop).\n\n"
			        "Soll der RemoteApp-Sitzungshost stattdessen Port %d verwenden? Beide\n"
			        "laufen dann nebeneinander.", port, who.c_str(), other) != MBOX_CLICKED_YES) return false;
			if (!setPort(other)) return false;
		}
	} else {
		const std::string who = rail::listener(listeners(), COMPONENTS[i].port);
		if (!who.empty()) return fail(FXStringFormat("Port %d belegt bereits \"%s\".", COMPONENTS[i].port, who.c_str()).text(), i == FEED
			? "Der Arbeitsbereich braucht HTTPS auf Port 443. Beenden Sie den anderen Dienst oder\nlegen Sie den Arbeitsbereich mit FEED_ARGS=--port=... auf einen anderen Port." : "");
	}
	std::string out;
	getApp()->beginWaitCursor();
	const std::string unit = COMPONENTS[i].unit;
	const int rc = run({ "sh", "-c", "systemctl enable --now \"$1\" && sleep 1 && { [ \"$(systemctl is-active \"$1\")\" = active ] || { systemctl status --no-pager -n 8 \"$1\"; exit 1; }; }", "sh", unit }, out, true);
	getApp()->endWaitCursor();
	return rc == 0 || fail("Der Dienst konnte nicht gestartet werden:", out);
}

// Der Name ist noch unbekannt: Verwaltet dieser Server DNS, den Eintrag auf
// Wunsch gleich anlegen. said: was danach zu sagen ist
bool RemoteApp::offerDns(const std::string& name, std::string& said) {
	using namespace ice2kui;
	dns::Server s([](const std::vector<std::string>& a, std::string& o) { return run(a, o, true); });
	std::string out, err;
	run({ "hostname", "-I" }, out, false);
	std::string ip = out.substr(0, out.find_first_of(" \n"));
	getApp()->beginWaitCursor();
	const bool dc = s.isDc();
	std::vector<dns::Zone> zones = dc ? s.adZones(err) : std::vector<dns::Zone>();
	if (!dc || s.usesDlz()) for (auto& z : s.fileZones()) if (z.editable()) zones.push_back(z);
	const bool named = run({ "rndc", "status" }, out, true) == 0;
	getApp()->endWaitCursor();
	if (!dc && !named) { said = "Der Name " + name + " ist im DNS noch nicht bekannt. Legen Sie auf Ihrem DNS-Server\neinen Host-Eintrag (A) an, der auf diesen Server zeigt."; return false; }
	if (dc && !err.empty()) { said = "Der Name " + name + " ist im DNS noch nicht bekannt, und die Zonen im Active Directory\nließen sich nicht lesen:\n" + err; return false; }
	// Die genaueste vorhandene Zone; sonst eine nur für diesen Namen, damit der
	// Rest der Domäne nicht verdeckt wird
	const dns::Zone* best = NULL;
	for (auto& z : zones) if (!z.isReverse && (name == z.name || (name.size() > z.name.size() && name.compare(name.size() - z.name.size() - 1, std::string::npos, "." + z.name) == 0)) && (!best || z.name.size() > best->name.size())) best = &z;
	Dlg d(this, "DNS-Eintrag anlegen");
	FXTextField* f;
	d.okCancel([&] { ip = trimmed(f->getText()); return dns::validAddress(ip) || d.fail("Geben Sie eine gültige IP-Adresse ein."); });
	text(&d, fx("Der Name " + name + " ist im DNS noch nicht bekannt. Soll er auf diesem Server\nangelegt werden?\n\n" + (best ? "Der Eintrag kommt in die vorhandene Zone \"" + best->name + "\"." : "Dafür wird eine Zone angelegt, die nur diesen einen Namen enthält.") + (dc ? "\n(Active Directory)" : "")));
	FXHorizontalFrame* r = row(&d);
	label(r, "&Adresse dieses Servers im Netz:");
	f = field(r, ip, 24);
	d.focus(f);
	if (!d.execute(PLACEMENT_OWNER)) { said = "Der Name " + name + " ist im DNS noch nicht bekannt. Legen Sie in der DNS-Verwaltung\neinen Host-Eintrag (A) an, der auf diesen Server zeigt."; return false; }
	getApp()->beginWaitCursor();
	dns::Zone z = best ? *best : dns::Zone();
	bool ok = true;
	err.clear();
	if (!best) {
		ok = dc ? s.createAd(name, dns::Scope::Domain, err) : s.createPrimary(name, host, err);
		std::string e;
		if (ok) for (auto& x : dc ? s.adZones(e) : s.fileZones()) if (x.name == name) z = x;
	}
	const std::string rel = name == z.name ? "@" : name.substr(0, name.size() - z.name.size() - 1);
	ok = ok && s.addRecord(z, "", rel + "\tIN\t" + (ip.find(':') == std::string::npos ? "A" : "AAAA") + "\t" + ip, err);
	getApp()->endWaitCursor();
	if (!ok || !s.notice.empty()) { said = "Der DNS-Eintrag konnte nicht angelegt werden:\n" + (err.empty() ? s.notice : err); return false; }
	said = "Der DNS-Eintrag " + name + " (" + ip + ") ist angelegt.";
	return true;
}

// Eigene Website in Apache, die auf den Webzugang weiterreicht
void RemoteApp::publishWeb() {
	using namespace ice2kui;
	const FXString T = programTitle();
	std::string out;
	const bool ca = run({ "test", "-f", "/etc/ice2k/ca/private/ca.key", "-a", "-f", "/etc/ice2k/ca/openssl.cnf" }, out, true) == 0;
	const bool foreignCert = published && web.cert != rail::WEB_CERT;
	Dlg d(this, "Web Access veröffentlichen");
	dialogTitle() = T;
	FXTextField *name, *port_, *cert, *key;
	FXRadioButton *byCa, *own, *have;
	FXCheckButton* redirect;
	bool withdraw = false;
	rail::WebSite w;
	d.okCancel([&] {
		w = rail::WebSite();
		w.host = trimmed(name->getText());
		for (char& c : w.host) c = (char)tolower((unsigned char)c);
		if (!d.fail(rail::checkHost(w.host))) return false;
		w.port = atoi(port_->getText().text());
		if (w.port < 1 || w.port > 65535 || w.port == 80) return d.fail("Geben Sie einen Port zwischen 1 und 65535 ein, aber nicht 80. Üblich ist 443.");
		w.redirect = redirect->getCheck();
		w.cert = have->getCheck() ? trimmed(cert->getText()) : rail::WEB_CERT;
		w.key = have->getCheck() ? trimmed(key->getText()) : rail::WEB_KEY;
		if (w.key.empty()) w.key = w.cert;
		if (w.cert.empty() || w.cert[0] != '/' || w.key[0] != '/' || (w.cert + w.key).find_first_of("\"\n") != std::string::npos) return d.fail("Geben Sie Zertifikat und Schlüssel mit vollständigem Pfad an.");
		for (int p : { w.port, w.redirect ? 80 : w.port }) {
			const std::string who = rail::listener(listeners(), p);
			if (!who.empty() && who != "apache2") return d.fail("Port " + std::to_string(p) + " belegt bereits \"" + who + "\"." + (who.compare(0, 11, "weston-rail") == 0 ? "\n\nDas ist die RemoteApp- und Desktopverbindung. Beenden Sie sie, oder wählen Sie hier einen\nanderen Port, zum Beispiel 8443." : ""));
		}
		return true;
	});
	text(&d, "Web Access bekommt eine eigene Website in Apache. Der Name muss im DNS auf diesen Server\nzeigen; ein Unterordner einer vorhandenen Website geht nicht.");
	FXHorizontalFrame* r = row(&d);
	label(r, "&Name der Website:", 120);
	const size_t dot = host.find('.');
	name = field(r, published ? web.host : dot == std::string::npos ? "" : "apps" + host.substr(dot), 34);
	label(r, "&HTTPS-Port:");
	port_ = field(r, std::to_string(published ? web.port : 443), 6);
	redirect = new FXCheckButton(&d, "Aufrufe mit http:// auf https:// &umleiten");
	redirect->setCheck(!published || web.redirect);
	FXVerticalFrame* g = ice2kui::group(&d, "Zertifikat");
	byCa = new FXRadioButton(g, "Von der &Zertifizierungsstelle dieses Servers ausstellen");
	own = new FXRadioButton(g, "&Eigenes ausstellen (der Browser warnt beim ersten Mal)");
	have = new FXRadioButton(g, "&Vorhandenes verwenden (PEM):");
	FXMatrix* m = new FXMatrix(g, 3, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0, 6,4);
	auto line = [&](const char* t, const std::string& v) {
		label(m, t);
		FXTextField* f = new FXTextField(m, 44, NULL, 0, FIELD);
		f->setText(fx(v));
		d.button(m, "...", [&d, f] { const FXString n = FXFileDialog::getOpenFilename(&d, "Datei wählen", f->getText().empty() ? FXString("/etc/ssl/") : f->getText()); if (!n.empty()) f->setText(n); });
		return f;
	};
	cert = line("Zertifikat:", foreignCert ? web.cert : "");
	key = line("Privater Schlüssel:", foreignCert ? web.key : "");
	(foreignCert ? have : ca ? byCa : own)->setCheck(TRUE);
	auto sync = [&] { setOn(m, have->getCheck()); };
	d.radios({ byCa, own, have }, sync);
	sync();
	if (!ca) setOn(byCa, false);
	if (published) d.button(&d, "Veröffentlichung &zurückziehen...", [&] {
		if (ice2kui::question(&d, MBOX_YES_NO, T.text(), "Die Website %s wird aus Apache entfernt.\n\nMöchten Sie fortfahren?", web.host.c_str()) == MBOX_CLICKED_YES) { withdraw = true; d.finish(true); }
	});
	d.focus(name);
	if (!d.execute(PLACEMENT_OWNER)) return;
	getApp()->beginWaitCursor();
	if (withdraw) {
		const int rc = run({ "bash", "-c", rail::UNPUBLISH }, out, true);
		getApp()->endWaitCursor();
		if (rc != 0) fail("Apache konnte nicht neu gestartet werden:", out);
		return;
	}
	if (!state[WEB].running() && !startPart(WEB)) { getApp()->endWaitCursor(); return; }
	std::string e;
	run({ "systemctl", "show", "-p", "ExecStart", COMPONENTS[WEB].unit }, e, false);
	w.backend = rail::backendPort(e);
	status->setText("  Die Website wird eingerichtet...");
	getApp()->runWhileEvents();
	const int rc = run({ "bash", "-c", rail::PUBLISH, "bash", w.host, std::to_string(w.port), have->getCheck() ? "file" : byCa->getCheck() ? "ca" : "own", w.cert, w.key }, out, true, rail::webSite(w));
	getApp()->endWaitCursor();
	if (rc != 0 && rc != 2 && rc != 3) { fail("Web Access konnte nicht veröffentlicht werden:", out); return; }
	if (rc == 2) { fail("Web Access ist noch nicht erreichbar:", out); return; }
	std::string said;
	if (rc == 3) offerDns(w.host, said);
	ice2kui::information(this, MBOX_OK, T.text(), "Web Access ist veröffentlicht:\n\n    %s\n\nBenutzer melden sich dort mit ihrem Benutzernamen und Kennwort an.%s", w.url().c_str(),
		said.empty() ? "" : ("\n\n" + said).c_str());
}

long RemoteApp::onCommand(FXObject*, FXSelector sel, void*) {
	const int p = part(), a = current();
	std::string out;
	switch (FXSELID(sel)) {
	case ID_REFRESH: break;
	case ID_INSTALL: {
		if (p < 0) return 1;
		const bool again = installed(p);
		if (p == WEB && !installed(BROKER)) { ice2kui::error(this, MBOX_OK, programTitle().text(), "Installieren Sie zuerst den RemoteApp-Sitzungshost."); return 1; }
		if (ice2kui::question(this, MBOX_YES_NO, programTitle().text(), "%s wird aus den Quellen %s:\n\n    https://github.com/zwiebelchen/%s\n\n"
			"Dafür werden Entwicklungspakete installiert. Der Bau dauert einige Minuten%s.\n\nMöchten Sie fortfahren?",
			p == WEB ? "Web Access" : "Der RemoteApp-Sitzungshost samt Arbeitsbereich", again ? "aktualisiert" : "installiert", p == WEB ? "weston-rail-web" : "weston-mirror",
			again && state[p].running() ? "; laufende Dienste\nwerden danach neu gestartet" : "") != MBOX_CLICKED_YES) return 1;
		SetupLog log(this, again ? "Aktualisieren" : "Installieren", COMPONENTS[p].script);
		log.execute(PLACEMENT_OWNER);
		refresh();
		if (!log.ok || again || !installed(p)) return 1;
		if (ice2kui::question(this, MBOX_YES_NO, programTitle().text(), "%s ist installiert. Soll der Dienst jetzt gestartet werden?", COMPONENTS[p].name) != MBOX_CLICKED_YES || !startPart(p)) break;
		if (p == WEB) { refresh(); publishWeb(); }
		if (p == BROKER)
			ice2kui::information(this, MBOX_OK, programTitle().text(), "Der RemoteApp-Sitzungshost läuft auf Port %d.\n\n"
				"Prüfen Sie jetzt die Liste der Programme. Für die Anmeldung lokaler Benutzer mit\nmstsc (NLA) tragen Sie jeden Benutzer einmal ein:\n\n    sudo weston-rail-passwd BENUTZER", port);
		break;
	}
	case ID_START: if (p >= 0) startPart(p); break;
	case ID_STOP:
		if (p < 0 || ice2kui::question(this, MBOX_YES_NO, programTitle().text(), "Möchten Sie \"%s\" beenden?%s", COMPONENTS[p].name, p == BROKER ? "\n\nLaufende Sitzungen bleiben bestehen, neue Verbindungen sind nicht möglich." : "") != MBOX_CLICKED_YES) return 1;
		if (run({ "systemctl", "disable", "--now", COMPONENTS[p].unit }, out, true) != 0) fail("Der Dienst konnte nicht beendet werden:", out);
		break;
	case ID_PORT: {
		const int n = atoi(portField->getText().text());
		if (n < 1 || n > 65535) { ice2kui::error(this, MBOX_OK, programTitle().text(), "Geben Sie einen Port zwischen 1 und 65535 ein."); break; }
		if (n == port) break;
		const std::string who = rail::listener(listeners(), n);
		if (!who.empty()) { ice2kui::error(this, MBOX_OK, programTitle().text(), "Port %d belegt bereits \"%s\".", n, who.c_str()); break; }
		setPort(n);
		break;
	}
	case ID_ACCESS: {
		if (!g_haveRoot) return 1;
		AccessDialog d(this, file);
		if (!d.execute(PLACEMENT_OWNER)) return 1;
		file = d.policy;
		saveApps();
		break;
	}
	case ID_ADD: {
		PickDialog pick(this, icoProg, file);
		if (!pick.execute(PLACEMENT_OWNER)) return 1;
		if (pick.other) {
			AppDialog d(this, rail::App(), file);
			if (!d.execute(PLACEMENT_OWNER)) return 1;
			if (file.has(d.app.name)) { ice2kui::error(this, MBOX_OK, programTitle().text(), "Der Alias \"%s\" ist bereits vorhanden.", d.app.name.c_str()); return 1; }
			if ((!d.app.group.empty() || d.app.restrictGroups) && !file.requireAppGroups &&
			    ice2kui::question(this, MBOX_YES_NO, programTitle().text(),
				"Anwendungsrechte werden aktiv. Programme ohne Gruppe oder Einzelrechte werden gesperrt. Fortfahren?") != MBOX_CLICKED_YES) return 1;
			file.add(d.app);
			if ((!d.app.group.empty() || d.app.restrictGroups) && !file.requireAppGroups)
				file.setAccess(file.restrictWeb, file.webGroups, true, file.groups);
		} else {
			if (pick.chosen().empty()) return 1;
			for (auto& x : pick.chosen()) if (!file.has(x.name)) file.add(x);
		}
		saveApps();
		break;
	}
	case ID_EDIT: {
		if (a < 0 || !g_haveRoot) return 1;
		AppDialog d(this, file.apps[a], file);
		if (!d.execute(PLACEMENT_OWNER)) return 1;
		if (strcasecmp(d.app.name.c_str(), file.apps[a].name.c_str()) != 0 && file.has(d.app.name)) { ice2kui::error(this, MBOX_OK, programTitle().text(), "Der Alias \"%s\" ist bereits vorhanden.", d.app.name.c_str()); return 1; }
		const bool activate = !d.app.group.empty() || d.app.restrictGroups;
		if (activate && !file.requireAppGroups &&
		    ice2kui::question(this, MBOX_YES_NO, programTitle().text(),
				"Anwendungsrechte werden aktiv. Programme ohne Gruppe oder Einzelrechte werden gesperrt. Fortfahren?") != MBOX_CLICKED_YES) return 1;
		file.replace(a, d.app);
		if (activate && !file.requireAppGroups)
			file.setAccess(file.restrictWeb, file.webGroups, true, file.groups);
		saveApps();
		break;
	}
	case ID_REMOVE:
		if (a < 0 || ice2kui::question(this, MBOX_YES_NO, programTitle().text(), "Möchten Sie \"%s\" aus der Liste der RemoteApp-Programme entfernen?\n\nDas Programm selbst bleibt installiert.", file.apps[a].name.c_str()) != MBOX_CLICKED_YES) return 1;
		file.remove(a);
		saveApps();
		break;
	case ID_RDP: {
		if (a < 0) return 1;
		FXFileDialog d(this, "RDP-Datei erstellen");
		d.setPatternList("Remotedesktopdateien (*.rdp)");
		d.setFilename(FXString(file.apps[a].name.c_str()) + ".rdp");
		if (!d.execute(PLACEMENT_OWNER) || d.getFilename().empty()) return 1;
		FXString f = d.getFilename();
		if (FXPath::extension(f).empty()) f += ".rdp";
		if (FXStat::exists(f) && ice2kui::question(this, MBOX_YES_NO, programTitle().text(), "Die Datei %s ist bereits vorhanden.\nErsetzen?", f.text()) != MBOX_CLICKED_YES) return 1;
		// Nennt der Arbeitsbereich eine Adresse, gilt sie auch hier.
		std::string h = host;
		int prt = port;
		if (!file.address.empty()) { const size_t c = file.address.rfind(':'); h = file.address.substr(0, c); prt = c == std::string::npos ? 3389 : atoi(file.address.c_str() + c + 1); }
		std::ofstream o(f.text(), std::ios::binary);
		o << rail::rdpFile(file.apps[a], h, prt);
		o.close();
		if (!o) fail("Die Datei konnte nicht geschrieben werden:", f.text()); else status->setText(FXString("  Gespeichert: ") + f);
		return 1;
	}
	case ID_PUBLISH: publishWeb(); break;
	case ID_BROWSER:
		if (fork() == 0) { setsid(); execlp("xdg-open", "xdg-open", web.url().c_str(), (char*)NULL); _exit(127); }
		return 1;
	case ID_GATEWAY:
		if (fork() == 0) { setsid(); execlp("rdgateway", "rdgateway", (char*)NULL); _exit(127); }
		return 1;
	case ID_TSADMIN:
		if (fork() == 0) { setsid(); execlp("tsadmin", "tsadmin", (char*)NULL); _exit(127); }
		return 1;
	}
	refresh();
	return 1;
}

int main(int argc, char* argv[]) {
	FXApp application("RemoteApp", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	application.init(argc, argv);
	signal(SIGCHLD, SIG_DFL);
	std::string out;
	g_haveRoot = run({ "true" }, out, true) == 0;
	new RemoteApp(&application);
	application.create();
	return application.run();
}
