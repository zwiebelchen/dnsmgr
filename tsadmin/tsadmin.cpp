// tsadmin.cpp -- "Terminaldiensteverwaltung" für ice2k
//
// Nachbau von tsadmin.exe aus Windows 2000: links Server und Sitzungen,
// rechts Register mit Benutzern, Sitzungen und Prozessen. Kein MMC-Snap-In,
// deshalb ohne den Rahmen aus common/mmc -- nur dessen Liste ist dabei.
// Texte und Symbole aus der deutschen tsadmin.exe (SP4).
//
// Zweite Aufgabe: "tsadmin --message TITEL TEXT" zeigt eine Nachricht an.
// So ruft sich das Programm in der Sitzung des Empfängers selbst auf.

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include <fxkeys.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "tscore.h"
#include "../common/edition/edition.h"
#include "../common/mmc/mmc.h"
#include "../common/svcprobe/svcprobe.h"
#include "../common/ui/msgbox.h"
#include "../common/remote/connect.h"

#include <cstring>
#include <ctime>
#include <map>
#include <memory>
#include <set>
#include <pwd.h>
#include <sys/wait.h>
#include <unistd.h>

static bool g_haveRoot = false;

static int run(ts::Args args, std::string& out, bool root = true) {
	if (root) args.insert(args.begin(), "i2ksudo");
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back(&a[0]);
	argv.push_back(NULL);
	int fd[2];
	if (pipe(fd) != 0) return -1;
	pid_t pid = fork();
	if (pid == 0) {
		dup2(fd[1], STDOUT_FILENO);
		dup2(fd[1], STDERR_FILENO);
		close(fd[0]);
		close(fd[1]);
		remote::execvp(argv[0], argv.data());
		_exit(127);
	}
	close(fd[1]);
	char buf[8192];
	ssize_t n;
	while (pid > 0 && (n = read(fd[0], buf, sizeof(buf))) > 0) out.append(buf, n);
	close(fd[0]);
	int status = 0;
	if (pid < 0 || waitpid(pid, &status, 0) < 0 || !WIFEXITED(status)) return -1;
	return WEXITSTATUS(status);
}

static std::string firstLine(const std::string& t) { return t.substr(0, t.find('\n')); }

static FXString programTitle() {
	return ice2kedition::tools() >= ice2kedition::Srv08R2 ? "Remotedesktopdienste-Manager" : "Terminaldiensteverwaltung";
}

// ---------------------------------------------------------------------
// Dialoge
// ---------------------------------------------------------------------
static const FXuint BUTTON = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK;

class MessageDialog : public FXDialogBox {
	FXTextField* title;
	FXText* text;
public:
	MessageDialog(FXWindow* owner, const FXString& defaultTitle)
		: FXDialogBox(owner, "Nachricht senden", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,400,250, 12,12,12,12, 0,6) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,6,0, 6,0);
		new FXButton(b, "OK", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "Abbrechen", NULL, this, ID_CANCEL, BUTTON, 0,0,0,0, 14,14,3,3);
		new FXLabel(this, "Nachrichten&titel:", NULL, JUSTIFY_LEFT);
		title = new FXTextField(this, 40, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
		title->setText(defaultTitle);
		new FXLabel(this, "&Nachricht:", NULL, JUSTIFY_LEFT);
		FXPacker* p = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		text = new FXText(p, NULL, 0, TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	}
	virtual void create() { FXDialogBox::create(); text->setFocus(); }
	FXString getTitle() const { return title->getText(); }
	FXString getText() const { return FXString(text->getText()).trim(); }
};

struct Options {
	bool autoProcesses = true, autoSessions = true, confirm = true, save = true;
	FXint processSeconds = 5, sessionSeconds = 10;
	void read(FXRegistry& r) {
		autoProcesses = r.readIntEntry("Optionen", "ProzesseAutomatisch", 1);
		autoSessions = r.readIntEntry("Optionen", "SitzungenAutomatisch", 1);
		confirm = r.readIntEntry("Optionen", "Bestaetigen", 1);
		save = r.readIntEntry("Optionen", "Speichern", 1);
		processSeconds = FXCLAMP(1, r.readIntEntry("Optionen", "ProzessSekunden", 5), 9999);
		sessionSeconds = FXCLAMP(1, r.readIntEntry("Optionen", "SitzungSekunden", 10), 9999);
	}
	void write(FXRegistry& r) const {
		r.writeIntEntry("Optionen", "ProzesseAutomatisch", autoProcesses);
		r.writeIntEntry("Optionen", "SitzungenAutomatisch", autoSessions);
		r.writeIntEntry("Optionen", "Bestaetigen", confirm);
		r.writeIntEntry("Optionen", "Speichern", save);
		r.writeIntEntry("Optionen", "ProzessSekunden", processSeconds);
		r.writeIntEntry("Optionen", "SitzungSekunden", sessionSeconds);
	}
};

class OptionsDialog : public FXDialogBox {
	FXint modeP, modeS;
	FXDataTarget tP, tS;
	FXSpinner *secP, *secS;
	FXCheckButton *confirm, *save;
	FXSpinner* group(const char* title, FXDataTarget& t, FXint seconds) {
		FXGroupBox* g = new FXGroupBox(this, title, GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8, 0,3);
		new FXRadioButton(g, "Manuell (Taste F5)", &t, FXDataTarget::ID_OPTION + 0);
		FXHorizontalFrame* r = new FXHorizontalFrame(g, 0, 0,0,0,0, 0,0,0,0, 6,0);
		new FXRadioButton(r, "Automatisch alle", &t, FXDataTarget::ID_OPTION + 1, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		FXSpinner* s = new FXSpinner(r, 5, NULL, 0, SPIN_NORMAL | FRAME_SUNKEN | FRAME_THICK);
		s->setRange(1, 9999);
		s->setValue(seconds);
		new FXLabel(r, "Sekunden", NULL, LAYOUT_CENTER_Y);
		return s;
	}
public:
	OptionsDialog(FXWindow* owner, const Options& o)
		: FXDialogBox(owner, "Optionen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 12,12,12,12, 0,8), modeP(o.autoProcesses), modeS(o.autoSessions), tP(modeP), tS(modeS) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,4,0, 6,0);
		new FXButton(b, "OK", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "Abbrechen", NULL, this, ID_CANCEL, BUTTON, 0,0,0,0, 14,14,3,3);
		secP = group("Liste der Prozesse aktualisieren", tP, o.processSeconds);
		secS = group("Sitzungen und Benutzer aktualisieren", tS, o.sessionSeconds);
		confirm = new FXCheckButton(this, "Aktionen &bestätigen");
		save = new FXCheckButton(this, "Einstellungen beim Beenden &speichern");
		confirm->setCheck(o.confirm);
		save->setCheck(o.save);
	}
	Options result() const {
		Options o;
		o.autoProcesses = modeP;
		o.autoSessions = modeS;
		o.processSeconds = secP->getValue();
		o.sessionSeconds = secS->getValue();
		o.confirm = confirm->getCheck();
		o.save = save->getCheck();
		return o;
	}
};

// Zähler der Verbindung, einmal je Sekunde nachgeführt.
class StatusDialog : public FXDialogBox {
	std::function<bool(ts::Session&)> read;
	FXLabel* value[2][3];
	FXLabel *state, *rtt;
	unsigned long long base[2][2] = { { 0, 0 }, { 0, 0 } };
	enum { ID_TICK = FXDialogBox::ID_LAST, ID_RESETCOUNTERS };
	static FXString number(unsigned long long n) {
		std::string s = std::to_string(n);
		for (int i = (int)s.size() - 3; i > 0; i -= 3) s.insert(i, ".");
		return s.c_str();
	}
	bool refresh(bool reset = false) {
		ts::Session s;
		if (!read(s)) { state->setText("Die Sitzung ist nicht mehr vorhanden."); return false; }
		unsigned long long now[2][2] = { { s.received, s.packetsIn }, { s.sent, s.packetsOut } };
		for (int d = 0; d < 2; d++) for (int i = 0; i < 2; i++) {
			if (reset || now[d][i] < base[d][i]) base[d][i] = now[d][i];
			value[d][i]->setText(number(now[d][i] - base[d][i]));
		}
		for (int d = 0; d < 2; d++) {
			const unsigned long long n = now[d][1] - base[d][1];
			value[d][2]->setText(n ? number((now[d][0] - base[d][0]) / n) : FXString("-"));
		}
		state->setText(FXString("Status:   ") + ts::stateName(s.state) + (s.client.empty() ? FXString("") : FXString(",  Client ") + s.client.c_str()));
		rtt->setText(s.rtt >= 0 ? FXStringFormat("Laufzeit zum Client und zurück:   %.1f ms", s.rtt).substitute('.', ',') : FXString(" "));
		return true;
	}
public:
	StatusDialog(FXWindow* owner, const ts::Session& s, std::function<bool(ts::Session&)> read_)
		: FXDialogBox(owner, FXStringFormat("Status der Anmeldekennung %d (%s)", s.id, s.user.c_str()), DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,430,0, 12,12,12,12, 0,8), read(read_) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_CENTER_X | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,4,0, 6,0);
		new FXButton(b, "&Schließen", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "&Zähler zurücksetzen", NULL, this, ID_RESETCOUNTERS, BUTTON, 0,0,0,0, 14,14,3,3);
		state = new FXLabel(this, " ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
		FXGroupBox* g = new FXGroupBox(this, "E/A-Status", GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 12,12,8,10);
		FXMatrix* m = new FXMatrix(g, 3, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 24,5);
		new FXLabel(m, " ");
		new FXLabel(m, "Eingehend", NULL, LAYOUT_RIGHT);
		new FXLabel(m, "Ausgehend", NULL, LAYOUT_RIGHT);
		const char* names[] = { "Bytes", "Pakete", "Bytes/Paket" };
		for (int i = 0; i < 3; i++) {
			new FXLabel(m, names[i], NULL, JUSTIFY_LEFT);
			for (int d = 0; d < 2; d++) value[d][i] = new FXLabel(m, "0", NULL, JUSTIFY_RIGHT | LAYOUT_FIX_WIDTH | LAYOUT_RIGHT, 0,0,90,0);
		}
		rtt = new FXLabel(this, " ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X);
		refresh();
	}
	virtual ~StatusDialog() { getApp()->removeTimeout(this, ID_TICK); }
	virtual void create() { FXDialogBox::create(); getApp()->addTimeout(this, ID_TICK, 1000); }
	virtual long handle(FXObject* o, FXSelector sel, void* p) {
		if (sel == FXSEL(SEL_TIMEOUT, ID_TICK)) { if (refresh()) getApp()->addTimeout(this, ID_TICK, 1000); return 1; }
		if (sel == FXSEL(SEL_COMMAND, ID_RESETCOUNTERS)) { refresh(true); return 1; }
		return FXDialogBox::handle(o, sel, p);
	}
};

static bool launch(FXWindow* owner, const char* program) {
	std::string out;
	if (run({ "sh", "-c", "command -v \"$1\"", "sh", program }, out, false) != 0) {
		ice2kui::error(owner, MBOX_OK, programTitle().text(), "Das Programm \"%s\" wurde nicht gefunden.\n\nInstallieren Sie das Paket ice2k-%s.", program, program);
		return false;
	}
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		if (fork() == 0) { remote::exportEnv(); execlp(program, program, (char*)NULL); _exit(127); }
		_exit(0);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
	return true;
}

// Welche Terminaldienste gibt es hier? Fehlt einer oder steht er, zeigt
// das Programm beim Start diesen Hinweis (an der Stelle des Originals, das
// dort über die Grenzen in einer Konsolensitzung aufklärt).
struct Host { const char *unit, *name, *what, *program; };
static const Host HOSTS[] = {
	{ "xrdp", "Terminaldienste (xrdp)", "ganzer Desktop", "termsvc" },
	{ "weston-rail-broker", "RemoteApp (weston-rail)", "einzelne Programme", "remoteapp" },
};

class HostDialog : public FXDialogBox {
	FXCheckButton* never;
	enum { ID_SETUP = FXDialogBox::ID_LAST, ID_SETUP_LAST = ID_SETUP + 1 };
public:
	static bool complete() {
		for (auto& h : HOSTS) { const svcprobe::UnitState s = svcprobe::unitState(svcprobe::localRunner(), h.unit); if (s.known && !s.running()) return false; }
		return true;
	}
	HostDialog(FXWindow* owner, FXIcon* ic, bool suppressed) : FXDialogBox(owner, programTitle(), DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 14,14,14,12, 0,10) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_CENTER_X, 0,0,0,0, 0,0,4,0);
		new FXButton(b, "OK", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 26,26,3,3);
		FXHorizontalFrame* h = new FXHorizontalFrame(this, 0, 0,0,0,0, 0,0,0,0, 12,0);
		new FXLabel(h, "", ic, LAYOUT_TOP);
		new FXLabel(h, "Benutzer können sich auf zwei Wegen anmelden: mit einem ganzen Desktop oder mit\neinzelnen Programmen (RemoteApp). Hier sehen Sie, was auf diesem Server eingerichtet ist.", NULL, JUSTIFY_LEFT);
		FXMatrix* m = new FXMatrix(this, 4, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 28,0,0,0, 16,8);
		for (int i = 0; i < 2; i++) {
			const svcprobe::UnitState s = svcprobe::unitState(svcprobe::localRunner(), HOSTS[i].unit);
			new FXLabel(m, HOSTS[i].name, NULL, LAYOUT_CENTER_Y | JUSTIFY_LEFT);
			new FXLabel(m, HOSTS[i].what, NULL, LAYOUT_CENTER_Y | JUSTIFY_LEFT);
			new FXLabel(m, !s.known ? "Unbekannt" : s.running() ? "Wird ausgeführt" : s.installed() ? "Beendet" : "Nicht installiert", NULL, LAYOUT_CENTER_Y | JUSTIFY_LEFT);
			new FXButton(m, s.running() ? "Verwalten..." : "Einrichten...", NULL, this, ID_SETUP + i, BUTTON | LAYOUT_FILL_COLUMN | LAYOUT_RIGHT, 0,0,0,0, 10,10,2,2);
		}
		never = new FXCheckButton(this, "&Diese Meldung nicht mehr anzeigen");
		never->setCheck(suppressed);
	}
	bool suppress() const { return never->getCheck(); }
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (FXSELTYPE(sel) == SEL_COMMAND && FXSELID(sel) >= ID_SETUP && FXSELID(sel) <= ID_SETUP_LAST) {
			if (launch(this, HOSTS[FXSELID(sel) - ID_SETUP].program)) return FXDialogBox::handle(s, FXSEL(SEL_COMMAND, ID_ACCEPT), p);
			return 1;
		}
		return FXDialogBox::handle(s, sel, p);
	}
};

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class TsAdmin : public FXMainWindow {
	FXDECLARE(TsAdmin)
	enum Tab { T_USERS, T_SESSIONS, T_PROCESSES, T_INFO, T_COUNT };
	FXTreeList* tree = NULL;
	FXTreeItem *rootItem = NULL, *serverItem = NULL;
	std::map<std::string, FXTreeItem*> sessionItems;
	FXTabBook* tabs = NULL;
	FXTabItem* tab[T_COUNT];
	mmc::List* list[T_COUNT] = { NULL, NULL, NULL, NULL };
	std::vector<int> rows[T_COUNT];     // Datensatz -> Nummer im Snapshot
	std::vector<std::string> keys[T_COUNT];
	std::vector<FXString> shown[T_COUNT];
	FXLabel* status = NULL;
	FXToolBar* toolbar = NULL;
	FXHorizontalFrame* statusbar = NULL;
	std::map<std::string, FXIcon*> icons;
	ts::Snapshot snap;
	Options options;
	FXbool systemProcesses = FALSE;
	bool fromList = false;              // Befehle gelten der Liste, sonst dem Baum
	bool busy = false;
	std::string host;

	FXIcon* icon(const char* name, const unsigned char* data) {
		FXIcon*& i = icons[name];
		if (!i) { i = new FXPNGIcon(getApp(), data, 0, IMAGE_NEAREST); i->create(); }
		return i;
	}
	FXIcon* sessionIcon(const ts::Session& s);
	int treeSession() const;            // im Baum gewählte Sitzung, sonst -1
	std::vector<int> selected() const;  // Sitzungen, denen ein Befehl gilt
	std::vector<int> selectedProcesses() const;
	bool fillTree();
	void fillLists();
	void selectTab(int t);
	bool perform(const char* question, const char* failure, std::function<ts::Args(int)> command);
	bool confirmed(const FXString& text) {
		return !options.confirm || ice2kui::question(this, MBOX_OK_CANCEL, programTitle().text(), "%s", text.text()) == MBOX_CLICKED_OK;
	}
	void startTimers();
protected:
	TsAdmin() : tab{} {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_LIST_LAST = ID_LIST + 8, ID_TABS, ID_REFRESH, ID_DISCONNECT, ID_MESSAGE, ID_RESET, ID_STATUS,
	       ID_LOGOFF, ID_KILL, ID_EXPAND, ID_COLLAPSE, ID_SYSTEM, ID_OPTIONS, ID_ABOUT, ID_HOSTS, ID_CONNECT, ID_FIRST, ID_TIMER_P, ID_TIMER_S };
	TsAdmin(FXApp* a);
	virtual void create();
	virtual ~TsAdmin() { getApp()->removeChore(this, ID_FIRST); getApp()->removeTimeout(this, ID_TIMER_P); getApp()->removeTimeout(this, ID_TIMER_S); }
	void reload();
	long onRefresh(FXObject*, FXSelector, void*) { reload(); return 1; }
	long onTree(FXObject*, FXSelector, void*);
	long onTreeRight(FXObject*, FXSelector, void*);
	long onList(FXObject*, FXSelector, void*);
	long onListRight(FXObject*, FXSelector, void*);
	long onTab(FXObject*, FXSelector, void*) { fromList = false; return 1; }
	long onCommand(FXObject*, FXSelector, void*);
	long onUpdate(FXObject*, FXSelector, void*);
	long onView(FXObject*, FXSelector, void*);
	long onSystem(FXObject*, FXSelector, void*) { systemProcesses = !systemProcesses; fillLists(); return 1; }
	long onUpdSystem(FXObject* o, FXSelector, void*) { o->handle(this, FXSEL(SEL_COMMAND, systemProcesses ? ID_CHECK : ID_UNCHECK), NULL); return 1; }
	long onOptions(FXObject*, FXSelector, void*);
	long onHosts(FXObject*, FXSelector, void*);
	long onConnect(FXObject*, FXSelector, void*) { remote::switchComputer(this); return 1; }
	long onTimer(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	virtual FXbool close(FXbool notify = FALSE) { if (options.save) options.write(getApp()->reg()); return FXMainWindow::close(notify); }
};

FXDEFMAP(TsAdmin) TsAdminMap[] = {
	FXMAPFUNC(SEL_CHANGED, TsAdmin::ID_TREE, TsAdmin::onTree),
	FXMAPFUNC(SEL_FOCUSIN, TsAdmin::ID_TREE, TsAdmin::onTree),
	FXMAPFUNC(SEL_CLICKED, TsAdmin::ID_TREE, TsAdmin::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, TsAdmin::ID_TREE, TsAdmin::onTreeRight),
	FXMAPFUNCS(SEL_CHANGED, TsAdmin::ID_LIST, TsAdmin::ID_LIST_LAST, TsAdmin::onList),
	FXMAPFUNCS(SEL_SELECTED, TsAdmin::ID_LIST, TsAdmin::ID_LIST_LAST, TsAdmin::onList),
	FXMAPFUNCS(SEL_RIGHTBUTTONPRESS, TsAdmin::ID_LIST, TsAdmin::ID_LIST_LAST, TsAdmin::onListRight),
	FXMAPFUNC(SEL_COMMAND, TsAdmin::ID_TABS, TsAdmin::onTab),
	FXMAPFUNC(SEL_COMMAND, TsAdmin::ID_REFRESH, TsAdmin::onRefresh),
	FXMAPFUNCS(SEL_COMMAND, TsAdmin::ID_DISCONNECT, TsAdmin::ID_KILL, TsAdmin::onCommand),
	FXMAPFUNCS(SEL_UPDATE, TsAdmin::ID_DISCONNECT, TsAdmin::ID_KILL, TsAdmin::onUpdate),
	FXMAPFUNCS(SEL_COMMAND, TsAdmin::ID_EXPAND, TsAdmin::ID_COLLAPSE, TsAdmin::onView),
	FXMAPFUNC(SEL_COMMAND, TsAdmin::ID_SYSTEM, TsAdmin::onSystem),
	FXMAPFUNC(SEL_UPDATE, TsAdmin::ID_SYSTEM, TsAdmin::onUpdSystem),
	FXMAPFUNC(SEL_COMMAND, TsAdmin::ID_OPTIONS, TsAdmin::onOptions),
	FXMAPFUNC(SEL_COMMAND, TsAdmin::ID_HOSTS, TsAdmin::onHosts),
	FXMAPFUNC(SEL_COMMAND, TsAdmin::ID_CONNECT, TsAdmin::onConnect),
	FXMAPFUNC(SEL_CHORE, TsAdmin::ID_FIRST, TsAdmin::onHosts),
	FXMAPFUNC(SEL_COMMAND, TsAdmin::ID_ABOUT, TsAdmin::onAbout),
	FXMAPFUNCS(SEL_TIMEOUT, TsAdmin::ID_TIMER_P, TsAdmin::ID_TIMER_S, TsAdmin::onTimer),
};
FXIMPLEMENT(TsAdmin, FXMainWindow, TsAdminMap, ARRAYNUMBER(TsAdminMap))

TsAdmin::TsAdmin(FXApp* a) : FXMainWindow(a, programTitle(), NULL, NULL, DECOR_ALL, 0,0, 860,520) {
	setMiniIcon(new FXPNGIcon(a, resico_ts_app, 0, IMAGE_NEAREST));
	setIcon(new FXGIFIcon(a, resico_tsadmin_32));
	options.read(a->reg());
	char h[256] = "";
	snprintf(h, sizeof(h), "%s", remote::hostname().c_str());
	host = h;
	for (char& c : host) c = toupper(c);
	if (remote::active()) setTitle(getTitle() + " auf " + remote::name().c_str());

	FXMenuBar* menubar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	FXMenuPane* m = mmc::newMenuPane(this);
	new FXMenuTitle(menubar, "&Funktionen", NULL, m);
	new FXMenuCommand(m, "&Verbindung mit anderem Computer herstellen...", NULL, this, ID_CONNECT);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "&Trennen", icon("disconnect", resico_tb_disconnect), this, ID_DISCONNECT);
	new FXMenuCommand(m, "Na&chricht senden...", icon("message", resico_tb_message), this, ID_MESSAGE);
	new FXMenuCommand(m, "&Zurücksetzen", icon("reset", resico_tb_reset), this, ID_RESET);
	new FXMenuCommand(m, "&Status...", icon("status", resico_tb_status), this, ID_STATUS);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "&Abmelden", icon("logoff", resico_tb_logoff), this, ID_LOGOFF);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "&Prozess beenden\tEntf", icon("kill", resico_tb_kill), this, ID_KILL);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "&Beenden", NULL, this, ID_CLOSE);
	getAccelTable()->addAccel(KEY_Delete, this, FXSEL(SEL_COMMAND, ID_KILL));

	toolbar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED, 0,0,0,0, 4,4,2,2, 0,0);
	statusbar = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X, 0,0,0,0, 0,1,2,0);
	status = new FXLabel(statusbar, " ", NULL, FRAME_SUNKEN | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,1,1);

	m = mmc::newMenuPane(this);
	new FXMenuTitle(menubar, "&Ansicht", NULL, m);
	new FXMenuCheck(m, "&Symbolleiste", toolbar, FXWindow::ID_TOGGLESHOWN);
	new FXMenuCheck(m, "Status&leiste", statusbar, FXWindow::ID_TOGGLESHOWN);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "Aktualisie&ren\tF5", icon("refresh", resico_tb_refresh), this, ID_REFRESH);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "Alle einblen&den", NULL, this, ID_EXPAND);
	new FXMenuCommand(m, "Alle ausbl&enden", NULL, this, ID_COLLAPSE);
	new FXMenuSeparator(m);
	new FXMenuCheck(m, "S&ystemprozesse anzeigen", this, ID_SYSTEM);
	m = mmc::newMenuPane(this);
	new FXMenuTitle(menubar, "&Extras", NULL, m);
	new FXMenuCommand(m, "&Optionen...", NULL, this, ID_OPTIONS);
	new FXMenuCommand(m, "&Terminaldienste einrichten...", NULL, this, ID_HOSTS);
	m = mmc::newMenuPane(this);
	new FXMenuTitle(menubar, "&?", NULL, m);
	new FXMenuCommand(m, "Inf&o...", NULL, this, ID_ABOUT);
	getAccelTable()->addAccel(KEY_F5, this, FXSEL(SEL_COMMAND, ID_REFRESH));

	new FXToolTip(a);
	auto button = [&](const char* tip, const char* key, const unsigned char* data, FXSelector sel) {
		new FXButton(toolbar, tip, icon(key, data), this, sel, BUTTON_TOOLBAR | FRAME_RAISED, 0,0,0,0, 3,3,3,3);
	};
	auto gap = [&]() { new FXVerticalSeparator(toolbar, SEPARATOR_GROOVE | LAYOUT_FILL_Y | LAYOUT_FIX_WIDTH, 0,0,8,0); };
	button("\tTrennen", "disconnect", resico_tb_disconnect, ID_DISCONNECT);
	button("\tNachricht senden", "message", resico_tb_message, ID_MESSAGE);
	button("\tZurücksetzen", "reset", resico_tb_reset, ID_RESET);
	button("\tStatus", "status", resico_tb_status, ID_STATUS);
	button("\tAbmelden", "logoff", resico_tb_logoff, ID_LOGOFF);
	gap();
	button("\tProzess beenden", "kill", resico_tb_kill, ID_KILL);
	gap();
	button("\tAktualisieren", "refresh", resico_tb_refresh, ID_REFRESH);

	FXSplitter* split = new FXSplitter(this, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
	FXPacker* left = new FXPacker(split, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,230,0, 0,0,0,0);
	tree = new FXTreeList(left, this, ID_TREE, LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);

	tabs = new FXTabBook(split, this, ID_TABS, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 2,2,2,2);
	typedef std::vector<std::pair<const char*, int> > Columns;
	const struct { const char* name; Columns columns; } spec[T_COUNT] = {
		{ " Benutzer ", { { "Benutzer", 120 }, { "Sitzung", 110 }, { "ID", 50 }, { "Status", 80 }, { "Leerlaufzeit", 80 }, { "Anmeldezeit", 120 } } },
		{ " Sitzungen ", { { "Sitzung", 110 }, { "Benutzer", 110 }, { "ID", 50 }, { "Status", 80 }, { "Typ", 110 }, { "Clientname", 110 }, { "Leerlaufzeit", 75 }, { "Anmeldezeit", 120 }, { "Kommentar", 110 } } },
		{ " Prozesse ", { { "Benutzer", 110 }, { "Sitzung", 110 }, { "ID", 50 }, { "PID", 60 }, { "Image", 130 }, { "Befehlszeile", 300 } } },
		{ " Info ", { { "Eigenschaft", 170 }, { "Wert", 320 } } } };
	for (int i = 0; i < T_COUNT; i++) {
		tab[i] = new FXTabItem(tabs, spec[i].name);
		FXPacker* f = new FXPacker(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8);
		FXPacker* s = new FXPacker(f, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		list[i] = new mmc::List(s, this, ID_LIST + i, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		if (i != T_INFO) list[i]->setMultiSelect(true);
		for (auto& c : spec[i].columns) list[i]->appendHeader(c.first, NULL, c.second);
	}
	const bool srv03 = ice2kedition::tools() >= ice2kedition::Srv03;
	rootItem = tree->appendItem(0, srv03 ? "Dieser Computer" : "Alle aufgelisteten Server",
		srv03 ? icon("console", resico_ts_console) : icon("all", resico_ts_all), srv03 ? icon("console", resico_ts_console) : icon("all", resico_ts_all));
	serverItem = tree->appendItem(rootItem, host.c_str(), icon("servercur", resico_ts_servercur), icon("servercur", resico_ts_servercur));
	tree->expandTree(rootItem);
	tree->expandTree(serverItem);
}

void TsAdmin::create() {
	FXMainWindow::create();
	reload();
	tree->setCurrentItem(serverItem);
	tree->selectItem(serverItem);
	onTree(tree, 0, NULL);
	startTimers();
	show(PLACEMENT_SCREEN);
	if (!getApp()->reg().readIntEntry("Optionen", "HinweisAus", 0)) getApp()->addChore(this, ID_FIRST);
}

void TsAdmin::startTimers() {
	getApp()->removeTimeout(this, ID_TIMER_P);
	getApp()->removeTimeout(this, ID_TIMER_S);
	if (options.autoProcesses) getApp()->addTimeout(this, ID_TIMER_P, options.processSeconds * 1000);
	if (options.autoSessions) getApp()->addTimeout(this, ID_TIMER_S, options.sessionSeconds * 1000);
}

// Prozesse nur nachladen, wenn sie zu sehen sind. Während ein Dialog offen
// ist, bleibt alles stehen: Der Befehl arbeitet mit den gewählten Nummern.
long TsAdmin::onTimer(FXObject*, FXSelector sel, void*) {
	const bool processes = FXSELID(sel) == ID_TIMER_P;
	if (!getApp()->getModalWindow() && !getApp()->getPopupWindow() && (!processes || tabs->getCurrent() == T_PROCESSES)) reload();
	if (processes ? options.autoProcesses : options.autoSessions)
		getApp()->addTimeout(this, FXSELID(sel), (processes ? options.processSeconds : options.sessionSeconds) * 1000);
	return 1;
}

FXIcon* TsAdmin::sessionIcon(const ts::Session& s) {
	if (s.kind == ts::CONSOLE) return icon("console", resico_ts_console);
	if (s.kind == ts::LISTENER) return icon("listener", resico_ts_listener);
	if (s.state == ts::DISCONNECTED) return icon("user", resico_ts_user);
	return icon("userconn", resico_ts_userconn);
}

static FXString sessionLabel(const ts::Session& s) {
	const FXString name = s.name.empty() ? FXString(ts::stateName(s.state)) : FXString(s.name.c_str());
	return s.user.empty() ? name : name + " (" + s.user.c_str() + ")";
}

void TsAdmin::reload() {
	if (busy) return;
	busy = true;
	std::string text;
	run({ "sh", "-c", ts::COLLECT_SCRIPT }, text, g_haveRoot);
	snap = ts::build(text, time(NULL));
	const bool gone = fillTree();
	fillLists();
	busy = false;
	if (gone) onTree(tree, 0, NULL);
}

// true, wenn die gewählte Sitzung verschwunden ist.
bool TsAdmin::fillTree() {
	bool gone = false;
	std::set<std::string> present;
	for (auto& s : snap.sessions) {
		present.insert(s.key());
		FXTreeItem*& item = sessionItems[s.key()];
		if (!item) item = tree->appendItem(serverItem, sessionLabel(s), sessionIcon(s), sessionIcon(s));
		else if (item->getText() != sessionLabel(s) || item->getOpenIcon() != sessionIcon(s)) {
			tree->setItemText(item, sessionLabel(s));
			tree->setItemOpenIcon(item, sessionIcon(s));
			tree->setItemClosedIcon(item, sessionIcon(s));
		}
	}
	for (auto it = sessionItems.begin(); it != sessionItems.end(); ) {
		if (present.count(it->first)) { ++it; continue; }
		if (tree->getCurrentItem() == it->second) { tree->setCurrentItem(serverItem); tree->selectItem(serverItem); gone = true; }
		tree->removeItem(it->second);
		it = sessionItems.erase(it);
	}
	return gone;
}

int TsAdmin::treeSession() const {
	for (size_t i = 0; i < snap.sessions.size(); i++) {
		auto it = sessionItems.find(snap.sessions[i].key());
		if (it != sessionItems.end() && it->second == tree->getCurrentItem()) return (int)i;
	}
	return -1;
}

// Listen neu füllen; Auswahl und Rollstand bleiben, Schlüssel ist die
// Sitzung bzw. die PID.
void TsAdmin::fillLists() {
	const int only = treeSession();
	auto fill = [&](int t, std::vector<int> records, std::function<std::string(int)> key, std::function<FXString(int)> text, std::function<FXIcon*(int)> ic) {
		mmc::List* l = list[t];
		std::vector<FXString> lines;
		std::set<std::string> marked;
		for (int r : l->selectedRows()) if (r < (int)keys[t].size()) marked.insert(keys[t][r]);
		const FXint x = l->getXPosition(), y = l->getYPosition();
		std::vector<std::string> k;
		for (int r : records) { k.push_back(key(r)); lines.push_back(text(r)); }
		rows[t] = records;
		if (k == keys[t] && lines == shown[t]) return;   // unverändert: nicht flackern
		keys[t] = k;
		shown[t] = lines;
		l->clearItems();
		for (size_t i = 0; i < records.size(); i++) l->appendItem(lines[i], ic(records[i]), ic(records[i]));
		l->deselect();
		l->layout();
		for (size_t i = 0; i < k.size(); i++) if (marked.count(k[i])) l->markRow((int)i);
		l->setPosition(x, y);
	};
	auto session = [&](int i) -> const ts::Session& { return snap.sessions[i]; };
	std::vector<int> users, sessions, processes;
	for (size_t i = 0; i < snap.sessions.size(); i++) {
		sessions.push_back((int)i);
		if (!snap.sessions[i].user.empty()) users.push_back((int)i);
	}
	for (size_t i = 0; i < snap.processes.size(); i++) {
		const int s = snap.processes[i].session;
		if (only >= 0 ? s == only : (s >= 0 || systemProcesses)) processes.push_back((int)i);
	}
	auto idle = [](const ts::Session& s) { return FXString(ts::idleText(s.idle).c_str()); };
	fill(T_USERS, users, [&](int i) { return session(i).key(); }, [&](int i) {
		const ts::Session& s = session(i);
		return FXString(s.user.c_str()) + "\t" + s.name.c_str() + "\t" + FXStringVal(s.id) + "\t" + ts::stateName(s.state) + "\t" + idle(s) + "\t" + ts::dateText(s.logon).c_str();
	}, [&](int i) { return session(i).state == ts::DISCONNECTED ? icon("user", resico_ts_user) : icon("userconn", resico_ts_userconn); });
	fill(T_SESSIONS, sessions, [&](int i) { return session(i).key(); }, [&](int i) {
		const ts::Session& s = session(i);
		return FXString(s.name.c_str()) + "\t" + s.user.c_str() + "\t" + FXStringVal(s.id) + "\t" + ts::stateName(s.state) + "\t" + ts::typeName(s.kind) + "\t" +
		       s.client.c_str() + "\t" + idle(s) + "\t" + ts::dateText(s.logon).c_str() + "\t" + s.comment.c_str();
	}, [&](int i) { return sessionIcon(session(i)); });
	fill(T_PROCESSES, processes, [&](int i) { return std::to_string(snap.processes[i].pid); }, [&](int i) {
		const ts::Process& p = snap.processes[i];
		const ts::Session* s = p.session >= 0 ? &session(p.session) : NULL;
		FXString args = p.args.c_str();
		args.substitute('\t', ' ');
		return FXString(p.user.c_str()) + "\t" + (s ? s->name.c_str() : "") + "\t" + (s ? FXStringVal(s->id) : FXString("")) + "\t" + FXStringVal(p.pid) + "\t" + p.name.c_str() + "\t" + args;
	}, [&](int) { return icon("proc", resico_ts_proc); });

	std::vector<std::pair<const char*, FXString> > info;
	if (only >= 0) {
		const ts::Session& s = session(only);
		info = { { "Benutzer", s.user.c_str() }, { "Sitzung", s.name.c_str() }, { "ID", FXStringVal(s.id) }, { "Status", ts::stateName(s.state) }, { "Typ", ts::typeName(s.kind) },
		         { "TCP/IP-Adresse", s.client.c_str() }, { "Anmeldezeit", ts::dateText(s.logon).c_str() }, { "Prozesse", FXStringVal((FXint)processes.size()) }, { "Kommentar", s.comment.c_str() } };
		if (s.kind == ts::RDP) info.insert(info.begin() + 5, { "Anzeige", FXString(":") + FXStringVal(s.id) });
		if (!s.logind.empty()) info.push_back({ "logind-Sitzung", s.logind.c_str() });
	}
	std::vector<int> n;
	for (size_t i = 0; i < info.size(); i++) if (!info[i].second.empty()) n.push_back((int)i);
	fill(T_INFO, n, [&](int i) { return std::string(info[i].first); }, [&](int i) { return FXString(info[i].first) + "\t" + info[i].second; }, [](int) { return (FXIcon*)NULL; });

	int active = 0;
	for (int i : users) if (session(i).state == ts::ACTIVE) active++;
	status->setText(FXStringFormat("%d Benutzer angemeldet, %d verbunden", (int)users.size(), active) + (g_haveRoot ? "" : "  --  ohne Root-Rechte: Verbindungen unbekannt"));
}

void TsAdmin::selectTab(int t) { tabs->setCurrent(t); tabs->recalc(); }

long TsAdmin::onTree(FXObject*, FXSelector sel, void*) {
	fromList = false;
	if (busy || FXSELTYPE(sel) == SEL_FOCUSIN) return 0;
	const bool session = treeSession() >= 0;
	const bool was = !tab[T_USERS]->shown();
	// Server: Benutzer, Sitzungen, Prozesse. Sitzung: Prozesse, Info.
	for (int t : { T_USERS, T_SESSIONS }) { if (session) tab[t]->hide(); else tab[t]->show(); }
	if (session) tab[T_INFO]->show(); else tab[T_INFO]->hide();
	const int cur = tabs->getCurrent();
	if (session && cur != T_PROCESSES && cur != T_INFO) selectTab(T_PROCESSES);
	else if (!session && (was || cur == T_INFO)) selectTab(T_USERS);
	tabs->recalc();
	fillLists();
	return 1;
}

long TsAdmin::onList(FXObject*, FXSelector, void*) { if (!busy) fromList = true; return 1; }

std::vector<int> TsAdmin::selected() const {
	std::vector<int> v;
	const int t = tabs->getCurrent();
	if (treeSession() >= 0) v.push_back(treeSession());
	else if (fromList && (t == T_USERS || t == T_SESSIONS))
		for (int r : list[t]->selectedRows()) if (r < (int)rows[t].size()) v.push_back(rows[t][r]);
	return v;
}

std::vector<int> TsAdmin::selectedProcesses() const {
	std::vector<int> v;
	if (tabs->getCurrent() != T_PROCESSES) return v;
	for (int r : list[T_PROCESSES]->selectedRows()) if (r < (int)rows[T_PROCESSES].size()) v.push_back(rows[T_PROCESSES][r]);
	return v;
}

long TsAdmin::onUpdate(FXObject* o, FXSelector sel, void*) {
	bool on = false;
	const FXuint id = FXSELID(sel);
	if (id == ID_KILL) on = !selectedProcesses().empty();
	else for (int i : selected()) {
		const ts::Session& s = snap.sessions[i];
		if (id == ID_DISCONNECT ? s.canDisconnect() : id == ID_MESSAGE ? s.canMessage() : id == ID_STATUS ? s.state == ts::ACTIVE && s.sent > 0 : s.canEnd()) on = true;
	}
	o->handle(this, FXSEL(SEL_COMMAND, on && g_haveRoot ? ID_ENABLE : ID_DISABLE), NULL);
	return 1;
}

bool TsAdmin::perform(const char* question, const char* failure, std::function<ts::Args(int)> command) {
	const std::vector<int> which = selected();
	std::vector<std::pair<int, ts::Args> > todo;
	for (int i : which) { ts::Args a = command(i); if (!a.empty()) todo.push_back({ i, a }); }
	if (todo.empty()) return false;
	if (question && !confirmed(question)) return false;
	getApp()->beginWaitCursor();
	FXString failed;
	for (auto& t : todo) {
		std::string out;
		if (run(t.second, out) != 0) failed += FXStringFormat(failure, snap.sessions[t.first].id) + (out.empty() ? FXString("") : FXString("\n") + firstLine(out).c_str()) + "\n";
	}
	usleep(700000);   // bis Verbindung und Prozesse wirklich weg sind
	getApp()->endWaitCursor();
	if (!failed.empty()) ice2kui::error(this, MBOX_OK, programTitle().text(), "%s", failed.text());
	reload();
	return failed.empty();
}

long TsAdmin::onCommand(FXObject*, FXSelector sel, void*) {
	if (!g_haveRoot) return 1;
	switch (FXSELID(sel)) {
	case ID_DISCONNECT:
		perform("Jede ausgewählte Sitzung wird getrennt.", "Sitzung (Kennung %d): Trennen fehlgeschlagen.", [this](int i) { return ts::disconnectCommand(snap.sessions[i]); });
		break;
	case ID_RESET:
		perform("Die ausgewählten Sitzungen werden zurückgesetzt.\n\nNicht gespeicherte Daten der Benutzer gehen verloren.", "Sitzung (Kennung %d): Zurücksetzen fehlgeschlagen.", [this](int i) { return ts::resetCommand(snap, i); });
		break;
	case ID_LOGOFF:
		perform("Die angegebenen Benutzer werden abgemeldet.", "Das Abmelden des Benutzers von Sitzung (Kennung %d) ist fehlgeschlagen.", [this](int i) { return ts::logoffCommand(snap.sessions[i]); });
		break;
	case ID_MESSAGE: {
		char user[64] = "", self[1024] = "";
		if (struct passwd* p = getpwuid(getuid())) snprintf(user, sizeof(user), "%s", p->pw_name);
		if (remote::active()) snprintf(self, sizeof(self), "tsadmin");   // das Programm dort
		else if (readlink("/proc/self/exe", self, sizeof(self) - 1) <= 0) break;
		MessageDialog dlg(this, FXString("Nachricht von ") + user + " - " + ts::dateText(time(NULL)).c_str());
		if (!dlg.execute(PLACEMENT_OWNER) || dlg.getText().empty()) break;
		if (perform(NULL, "Sitzung (Kennung %d): Nachricht fehlgeschlagen.", [&](int i) { return ts::messageCommand(snap, i, self, dlg.getTitle().text(), dlg.getText().text()); }))
			status->setText("Nachricht gesendet.");
		break;
	}
	case ID_STATUS:
		for (int i : selected()) {
			if (snap.sessions[i].state != ts::ACTIVE || !snap.sessions[i].sent) continue;
			const ts::Session s = snap.sessions[i];
			StatusDialog(this, s, [s](ts::Session& now) {
				std::string text;
				run({ "sh", "-c", ts::COLLECT_SCRIPT }, text, g_haveRoot);
				for (auto& x : ts::build(text, time(NULL)).sessions) if (x.key() == s.key()) { now = x; return true; }
				return false;
			}).execute(PLACEMENT_OWNER);
			break;
		}
		break;
	case ID_KILL: {
		const std::vector<int> which = selectedProcesses();
		if (which.empty() || !confirmed("Die ausgewählten Prozesse werden abgebrochen.")) break;
		FXString failed;
		getApp()->beginWaitCursor();
		for (int i : which) {
			std::string out;
			if (run(ts::killCommand(snap.processes[i].pid), out) != 0) failed += FXString("Prozess ") + snap.processes[i].name.c_str() + " kann nicht abgebrochen werden.\n";
		}
		getApp()->endWaitCursor();
		if (!failed.empty()) ice2kui::error(this, MBOX_OK, programTitle().text(), "%s", failed.text());
		reload();
		break;
	}
	}
	return 1;
}

// Kontextmenüs 180 (Sitzung) und 181 (Prozess) des Originals.
static void popup(TsAdmin* w, const FXEvent* e, bool process) {
	std::unique_ptr<FXMenuPane> own(mmc::newMenuPane(w));
	FXMenuPane& pane = *own;
	if (process) new FXMenuCommand(&pane, "&Prozess beenden", NULL, w, TsAdmin::ID_KILL);
	else {
		new FXMenuCommand(&pane, "&Trennen", NULL, w, TsAdmin::ID_DISCONNECT);
		new FXMenuCommand(&pane, "&Nachricht senden...", NULL, w, TsAdmin::ID_MESSAGE);
		new FXMenuCommand(&pane, "&Zurücksetzen", NULL, w, TsAdmin::ID_RESET);
		new FXMenuCommand(&pane, "&Status...", NULL, w, TsAdmin::ID_STATUS);
		new FXMenuSeparator(&pane);
		new FXMenuCommand(&pane, "Ab&melden", NULL, w, TsAdmin::ID_LOGOFF);
	}
	pane.create();
	pane.popup(NULL, e->root_x, e->root_y);
	pane.grabKeyboard();
	w->getApp()->runModalWhileShown(&pane);
}

long TsAdmin::onTreeRight(FXObject*, FXSelector, void* ptr) {
	FXEvent* e = (FXEvent*)ptr;
	FXTreeItem* item = tree->getItemAt(e->win_x, e->win_y);
	if (!item) return 1;
	if (item != tree->getCurrentItem()) {
		tree->setCurrentItem(item);
		tree->selectItem(item);
		onTree(tree, 0, NULL);
	}
	if (treeSession() >= 0) popup(this, e, false);
	return 1;
}

long TsAdmin::onListRight(FXObject*, FXSelector sel, void* ptr) {
	FXEvent* e = (FXEvent*)ptr;
	const int t = FXSELID(sel) - ID_LIST;
	if (t == T_INFO) return 1;
	const int row = list[t]->rowAt(e->win_x, e->win_y);
	if (row < 0) return 1;
	bool already = false;
	for (int r : list[t]->selectedRows()) if (r == row) already = true;
	if (!already) { list[t]->deselect(); list[t]->selectRow(row); }
	fromList = true;
	popup(this, e, t == T_PROCESSES);
	return 1;
}

long TsAdmin::onView(FXObject*, FXSelector sel, void*) {
	if (FXSELID(sel) == ID_EXPAND) { tree->expandTree(rootItem); tree->expandTree(serverItem); }
	else tree->collapseTree(rootItem);
	return 1;
}

long TsAdmin::onOptions(FXObject*, FXSelector, void*) {
	OptionsDialog dlg(this, options);
	if (dlg.execute(PLACEMENT_OWNER)) { options = dlg.result(); startTimers(); }
	return 1;
}

long TsAdmin::onHosts(FXObject*, FXSelector sel, void*) {
	if (FXSELTYPE(sel) == SEL_CHORE && HostDialog::complete()) return 1;
	HostDialog dlg(this, ice2kui::boxIcon(getApp(), 3), getApp()->reg().readIntEntry("Optionen", "HinweisAus", 0));
	dlg.execute(PLACEMENT_OWNER);
	getApp()->reg().writeIntEntry("Optionen", "HinweisAus", dlg.suppress());
	getApp()->reg().write();
	return 1;
}

long TsAdmin::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Info", "%s (ice2k)\n\n"
		"Zeigt die Sitzungen und Prozesse dieses Servers:\n"
		"RDP (xrdp), RemoteApp (weston-rail), Konsole und SSH.", programTitle().text());
	return 1;
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp application("TsAdmin", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	if (argc == 4 && strcmp(argv[1], "--message") == 0) {
		application.init(argc, argv);
		FXDialogBox dlg(&application, argv[2], DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 16,16,14,12, 0,12);
		FXHorizontalFrame* h = new FXHorizontalFrame(&dlg, 0, 0,0,0,0, 0,0,0,0, 14,0);
		new FXLabel(h, "", ice2kui::boxIcon(&application, 3), LAYOUT_CENTER_Y);
		new FXLabel(h, FXString(argv[3]).substitute("&", "&&", TRUE), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y);
		new FXButton(&dlg, "OK", NULL, &dlg, FXDialogBox::ID_ACCEPT, BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL | LAYOUT_CENTER_X, 0,0,0,0, 26,26,3,3);
		application.create();
		dlg.execute(PLACEMENT_SCREEN);
		return 0;
	}
	application.init(argc, argv);
	std::string out;
	g_haveRoot = run({ "true" }, out) == 0;
	new TsAdmin(&application);
	application.create();
	return application.run();
}
