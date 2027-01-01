// perfmon.cpp -- "Systemmonitor" für ice2k, Nachbau von perfmon.msc aus
// Windows 2000: die Systemmonitorsteuerung (sysmon.*) und darunter
// "Leistungsprotokolle und Warnungen" (Texte aus smlogcfg.dll).
//
// Messen darf jeder. Root-Rechte braucht es erst, um Protokolle und
// Warnungen einzurichten; gefragt wird dann einmal.
//
// Ein Protokoll ist eine Datei in /etc/ice2k/perflogs, ausgeführt vom
// Dienst ice2k-perflog@KENNUNG (perflogd.cpp).

#include "../common/ui/german.h"
#include "sysmon.h"
#include "res/foxres.h"
#include "../common/edition/edition.h"
#include "../common/mmc/ask.h"
#include "../common/ui/msgbox.h"

#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <memory>
#include <sstream>
#include <sys/wait.h>
#include <unistd.h>

static const FXuint BUTTON = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK;
static const std::string CONF = "/etc/ice2k/perflogs/", STATE = "/var/lib/ice2k/perflogs/";
static const char* const UNIT = "/etc/systemd/system/ice2k-perflog@.service";
static const char* const SAMPLE_ID = "Systemuebersicht";
static const char* TITLE = "Leistungsprotokolle und Warnungen";

// input geht an die Standardeingabe des Befehls.
static int run(std::vector<std::string> args, std::string& out, bool root, const std::string& input = "") {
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
	if (pid > 0 && !input.empty() && write(i[1], input.data(), input.size()) < 0) out = strerror(errno);
	close(i[1]);
	char buf[4096];
	ssize_t n;
	while (pid > 0 && (n = read(o[0], buf, sizeof(buf))) > 0) out.append(buf, n);
	close(o[0]);
	int status = 0;
	if (pid < 0 || waitpid(pid, &status, 0) < 0 || !WIFEXITED(status)) return -1;
	return WEXITSTATUS(status);
}

static bool haveRoot(FXWindow* w) {
	static int state = -1;
	std::string out;
	if (state != 1) state = run({ "true" }, out, true) == 0;
	if (state != 1) ice2kui::error(w, MBOX_OK, TITLE, "Um Protokolle und Warnungen zu ändern, sind Root-Rechte erforderlich.");
	return state == 1;
}

// perflogd liegt neben perfmon; in Paketen unter /usr/lib/ice2k.
static std::string daemonPath() {
	char self[1024] = "";
	if (readlink("/proc/self/exe", self, sizeof(self) - 1) <= 0) return "/usr/lib/ice2k/perflogd";
	std::string dir = self;
	dir = dir.substr(0, dir.rfind('/'));
	for (const std::string& p : { dir + "/perflogd", dir + "/../lib/ice2k/perflogd" }) if (access(p.c_str(), X_OK) == 0) {
		char* r = realpath(p.c_str(), NULL);
		std::string s = r ? r : p;
		free(r);
		return s;
	}
	return "/usr/lib/ice2k/perflogd";
}

static std::string unitText() {
	return "# Von perfmon (ice2k) angelegt\n[Unit]\nDescription=Leistungsprotokoll oder Warnung %i (ice2k)\n\n"
	       "[Service]\nExecStart=" + daemonPath() + " %i\n\n[Install]\nWantedBy=multi-user.target\n";
}

// ---------------------------------------------------------------------
// Eigenschaften eines Protokolls oder einer Warnung
// ---------------------------------------------------------------------
struct Unit { const char* name; long seconds; };
static const Unit UNITS[] = { { "Sekunden", 1 }, { "Minuten", 60 }, { "Stunden", 3600 }, { "Tage", 86400 } };

class LogDialog : public FXDialogBox {
	pd::Config c;
	const std::vector<pd::Config>& logs;    // für "Leistungsdatenprotokoll starten"
	std::vector<std::string> logIds;
	FXText* comment;
	FXList* list;
	FXListBox *over = NULL, *unit, *type = NULL, *suffixFormat = NULL, *afterUnit, *logBox = NULL;
	FXTextField *limit = NULL, *interval, *current = NULL;
	FXTextField *folder = NULL, *base = NULL, *serial = NULL, *maxKB = NULL, *example = NULL;
	FXCheckButton *suffix = NULL, *restart, *runStop = NULL, *aEvent = NULL, *aLog = NULL, *aRun = NULL;
	FXTextField *startTime, *startDate, *stopTime, *stopDate, *after, *stopCommand = NULL, *program = NULL, *userText = NULL;
	FXint start, stop, sizeMode;
	FXDataTarget tStart, tStop, tSize;
	enum { ID_ADD = FXDialogBox::ID_LAST, ID_REMOVE, ID_PICK, ID_LIMIT, ID_FOLDER, ID_FILE, ID_PROGRAM, ID_STOPCOMMAND };

	// Senkrecht mittig nur in Zeilen; in Spalten verschiebt es das Feld.
	static FXuint middle(FXComposite* p) { return dynamic_cast<FXHorizontalFrame*>(p) || dynamic_cast<FXMatrix*>(p) ? (FXuint)LAYOUT_CENTER_Y : 0; }
	static FXTextField* field(FXComposite* p, const FXString& v, FXint cols, FXObject* t = NULL, FXSelector s = 0) {
		FXTextField* f = new FXTextField(p, cols, t, s, FRAME_SUNKEN | FRAME_THICK | middle(p));
		f->setText(v);
		return f;
	}
	static FXHorizontalFrame* row(FXComposite* p, FXint indent = 0) { return new FXHorizontalFrame(p, LAYOUT_FILL_X, 0,0,0,0, indent,0,0,0, 6,0); }
	static FXLabel* label(FXComposite* p, const char* t) { return new FXLabel(p, t, NULL, JUSTIFY_LEFT | middle(p)); }
	static FXGroupBox* group(FXComposite* p, const char* t) { return new FXGroupBox(p, t, GROUPBOX_TITLE_LEFT | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 10,10,6,8, 0,4); }
	FXListBox* units(FXComposite* p, long seconds, FXTextField* f) {
		FXListBox* b = new FXListBox(p, NULL, 0, LISTBOX_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_CENTER_Y);
		int best = 0;
		for (int i = 0; i < 4; i++) { b->appendItem(UNITS[i].name); if (seconds % UNITS[i].seconds == 0) best = i; }
		b->setNumVisible(4);
		b->setCurrentItem(best);
		f->setText(FXStringVal((FXint)(seconds / UNITS[best].seconds)));
		return b;
	}
	static long seconds(FXTextField* f, FXListBox* b) { return FXMAX(0, atol(f->getText().text())) * UNITS[b->getCurrentItem()].seconds; }
	static FXString stamp(long t, const char* fmt) { time_t x = t; tm b; char s[32]; localtime_r(&x, &b); strftime(s, sizeof(s), fmt, &b); return s; }
	bool when(FXTextField* t, FXTextField* d, long& out) const {
		tm b;
		memset(&b, 0, sizeof(b));
		int h, m, s = 0, day, mon, year;
		if (sscanf(t->getText().text(), "%d:%d:%d", &h, &m, &s) < 2 || sscanf(d->getText().text(), "%d.%d.%d", &day, &mon, &year) != 3 ||
		    h < 0 || h > 23 || m < 0 || m > 59 || day < 1 || day > 31 || mon < 1 || mon > 12) return false;
		b.tm_hour = h; b.tm_min = m; b.tm_sec = s; b.tm_mday = day; b.tm_mon = mon - 1; b.tm_year = year + (year < 100 ? 100 : -1900); b.tm_isdst = -1;
		out = (long)mktime(&b);
		return out > 0 && b.tm_mday == day;
	}
	FXVerticalFrame* page(FXTabBook* t, const char* name) {
		new FXTabItem(t, name);
		return new FXVerticalFrame(t, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,12,12, 0,6);
	}
	void refill(int select) {
		list->clearItems();
		for (auto& k : c.counters) list->appendItem(k.path.c_str());
		if (select >= 0 && select < list->getNumItems()) { list->setCurrentItem(select); list->selectItem(select); list->makeItemVisible(select); }
		pick();
	}
	void pick() {
		if (!limit) return;
		const FXint i = list->getCurrentItem();
		if (i < 0) { limit->setText(""); limit->disable(); over->disable(); return; }
		limit->enable();
		over->enable();
		over->setCurrentItem(c.counters[i].over ? 0 : 1);
		limit->setText(FXStringFormat("%.10g", c.counters[i].limit).substitute('.', ','));
	}
	void files() {
		if (!folder) return;
		c.folder = FXString(folder->getText()).trim().text();
		while (c.folder.size() > 1 && c.folder.back() == '/') c.folder.pop_back();
		c.base = FXString(base->getText()).trim().text();
		c.suffix = suffix->getCheck();
		c.suffixFormat = suffixFormat->getItemText(suffixFormat->getCurrentItem()).text();
		c.serial = FXMAX(0, atol(serial->getText().text()));
		c.tsv = type->getCurrentItem() == 1;
		c.maxKB = sizeMode ? FXMAX(1, atol(maxKB->getText().text())) : 0;
		example->setText(pd::fileName(c, c.serial, pd::wallClock()).c_str());
	}
	bool collect() {
		c.comment = FXString(comment->getText()).trim().text();
		c.interval = seconds(interval, unit);
		if (c.interval < 1) { ice2kui::error(this, MBOX_OK, TITLE, "Geben Sie eine ganze Zahl zwischen 1 und 999999 ein."); return false; }
		files();
		c.start = start ? pd::Config::START_AT : pd::Config::START_MANUAL;
		c.stop = (pd::Config::Stop)stop;
		long a = c.startAt, b = c.stopAt;
		if ((start && !when(startTime, startDate, a)) || (stop == pd::Config::STOP_AT && !when(stopTime, stopDate, b))) {
			ice2kui::error(this, MBOX_OK, TITLE, "Geben Sie die Uhrzeit als hh:mm:ss und das Datum als tt.mm.jjjj ein.");
			return false;
		}
		c.startAt = a;
		c.stopAt = b;
		c.stopAfter = seconds(after, afterUnit);
		c.restart = restart->getCheck();
		if (runStop) c.stopCommand = runStop->getCheck() ? FXString(stopCommand->getText()).trim().text() : "";
		if (c.alert) {
			c.toEventLog = aEvent->getCheck();
			c.startLog = aLog->getCheck();
			c.startLogId = logIds.empty() ? "" : logIds[logBox->getCurrentItem()];
			c.runProgram = aRun->getCheck();
			c.program = FXString(program->getText()).trim().text();
			c.userText = userText->getText().text();
		}
		const std::string e = pd::validate(c, (long)time(NULL));
		if (!e.empty()) { ice2kui::error(this, MBOX_OK, TITLE, "%s", e.c_str()); return false; }
		return true;
	}
public:
	LogDialog(FXWindow* owner, const pd::Config& config, const std::vector<pd::Config>& all, const std::string& currentFile)
		: FXDialogBox(owner, config.name.c_str(), DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 8,8,8,8, 0,6), c(config), logs(all),
		  start(config.start), stop(config.stop), sizeMode(config.maxKB > 0), tStart(start), tStop(stop), tSize(sizeMode, this, ID_FILE) {
		FXHorizontalFrame* b = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,2,0, 6,0);
		new FXButton(b, "OK", NULL, this, ID_ACCEPT, BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 14,14,3,3);
		new FXButton(b, "Abbrechen", NULL, this, ID_CANCEL, BUTTON, 0,0,0,0, 14,14,3,3);
		FXTabBook* t = new FXTabBook(this, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);

		FXVerticalFrame* p = page(t, "Allgemein");
		if (!c.alert) {
			label(p, "Aktueller Protokolldateiname:");
			current = new FXTextField(p, 50, NULL, 0, TEXTFIELD_READONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			current->setBackColor(getApp()->getBaseColor());
			current->setText(currentFile.empty() ? pd::fileName(c, c.serial, pd::wallClock()).c_str() : currentFile.c_str());
		}
		label(p, "&Kommentar:");
		FXPacker* f = new FXPacker(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,38, 0,0,0,0);
		comment = new FXText(f, NULL, 0, TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		comment->setText(c.comment.c_str());
		label(p, "&Leistungsindikatoren:");
		f = new FXPacker(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,110, 0,0,0,0);
		list = new FXList(f, this, ID_PICK, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		FXHorizontalFrame* h = row(p);
		if (c.alert) {
			label(h, "W&arnung bei Wert:");
			over = new FXListBox(h, this, ID_LIMIT, LISTBOX_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_CENTER_Y);
			over->appendItem("größer als");
			over->appendItem("kleiner als");
			over->setNumVisible(2);
			label(h, "Li&mit:");
			limit = field(h, "", 8, this, ID_LIMIT);
		}
		FXHorizontalFrame* right = new FXHorizontalFrame(h, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 6,0);
		new FXButton(right, "&Hinzufügen...", NULL, this, ID_ADD, BUTTON, 0,0,0,0, 10,10,2,2);
		new FXButton(right, "&Entfernen", NULL, this, ID_REMOVE, BUTTON, 0,0,0,0, 10,10,2,2);
		new FXHorizontalSeparator(p, SEPARATOR_GROOVE | LAYOUT_FILL_X);
		h = row(p);
		label(h, "Daten erfassen alle:   &Intervall:");
		interval = field(h, "", 7);
		label(h, "Ei&nheiten:");
		unit = units(h, c.interval, interval);
		refill(0);

		if (c.alert) {
			p = page(t, "Vorgang");
			label(p, "Beim Auslösen einer Warnung:");
			aEvent = new FXCheckButton(p, "&Einen Eintrag im Ereignisprotokoll der Anwendung protokollieren");
			aEvent->setCheck(c.toEventLog);
			aLog = new FXCheckButton(p, "&Leistungsdatenprotokoll starten:");
			aLog->setCheck(c.startLog);
			h = row(p, 18);
			logBox = new FXListBox(h, NULL, 0, LISTBOX_NORMAL | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH, 0,0,240,0);
			for (auto& l : logs) if (!l.alert) { logBox->appendItem(l.name.c_str()); logIds.push_back(l.id); if (l.id == c.startLogId) logBox->setCurrentItem(logBox->getNumItems() - 1); }
			logBox->setNumVisible(FXCLAMP(1, logBox->getNumItems(), 8));
			aRun = new FXCheckButton(p, "&Folgendes Programm ausführen:");
			aRun->setCheck(c.runProgram);
			h = row(p, 18);
			program = field(h, c.program.c_str(), 38);
			new FXButton(h, "&Durchsuchen...", NULL, this, ID_PROGRAM, BUTTON, 0,0,0,0, 10,10,2,2);
			label(p, "Befehlszeilenargumente: Name der Warnung, Datum/Uhrzeit, Leistungsindikator,\ngemessener Wert, Grenzwert und auf Wunsch folgende &Textmeldung:");
			userText = field(p, c.userText.c_str(), 50);
		} else {
			p = page(t, "Protokolldateien");
			FXGroupBox* g = group(p, "Protokolldateiname");
			FXMatrix* m = new FXMatrix(g, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 8,5);
			label(m, "O&rdner:");
			h = new FXHorizontalFrame(m, 0, 0,0,0,0, 0,0,0,0, 6,0);
			folder = field(h, c.folder.c_str(), 30, this, ID_FILE);
			new FXButton(h, "&Durchsuchen...", NULL, this, ID_FOLDER, BUTTON, 0,0,0,0, 10,10,2,2);
			label(m, "Datei&name:");
			base = field(m, c.base.c_str(), 30, this, ID_FILE);
			suffix = new FXCheckButton(m, "D&ateierweiterung:", this, ID_FILE, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
			suffix->setCheck(c.suffix);
			suffixFormat = new FXListBox(m, this, ID_FILE, LISTBOX_NORMAL | FRAME_SUNKEN | FRAME_THICK);
			for (const char* x : { "nnnnnn", "mmddhh", "mmddhhmm", "yyyyddd", "yyyymm", "yyyymmdd", "yyyymmddhh" }) { suffixFormat->appendItem(x); if (c.suffixFormat == x) suffixFormat->setCurrentItem(suffixFormat->getNumItems() - 1); }
			suffixFormat->setNumVisible(7);
			label(m, "Numm&erierung starten mit:");
			serial = field(m, FXStringVal((FXint)c.serial), 8, this, ID_FILE);
			label(g, "Beispiel:");
			example = new FXTextField(g, 50, NULL, 0, TEXTFIELD_READONLY | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X);
			example->setBackColor(getApp()->getBaseColor());
			h = row(p);
			label(h, "&Protokolldateityp:");
			type = new FXListBox(h, this, ID_FILE, LISTBOX_NORMAL | FRAME_SUNKEN | FRAME_THICK);
			type->appendItem("Textdatei - CSV");
			type->appendItem("Textdatei - TSV");
			type->setNumVisible(2);
			type->setCurrentItem(c.tsv);
			g = group(p, "Protokolldateigröße");
			new FXRadioButton(g, "&Unbegrenzt", &tSize, FXDataTarget::ID_OPTION + 0);
			h = row(g);
			new FXRadioButton(h, "Bes&chränkt auf:", &tSize, FXDataTarget::ID_OPTION + 1, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
			maxKB = field(h, FXStringVal((FXint)(c.maxKB > 0 ? c.maxKB : 1000)), 9, this, ID_FILE);
			label(h, "KB");
			files();
		}

		p = page(t, "Zeitplan");
		const long now = (long)time(NULL);
		FXGroupBox* g = group(p, c.alert ? "Suche starten" : "Protokollierung starten");
		new FXRadioButton(g, "Ma&nuell (über das Kontextmenü)", &tStart, FXDataTarget::ID_OPTION + 0);
		h = row(g);
		new FXRadioButton(h, "&Um:", &tStart, FXDataTarget::ID_OPTION + 1, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		startTime = field(h, stamp(c.startAt ? c.startAt : now, "%H:%M:%S"), 9);
		label(h, "am");
		startDate = field(h, stamp(c.startAt ? c.startAt : now, "%d.%m.%Y"), 11);
		g = group(p, c.alert ? "Suche beenden" : "Protokollierung beenden");
		new FXRadioButton(g, "Manuell (über das &Kontextmenü)", &tStop, FXDataTarget::ID_OPTION + pd::Config::STOP_MANUAL);
		h = row(g);
		new FXRadioButton(h, "Na&ch:", &tStop, FXDataTarget::ID_OPTION + pd::Config::STOP_AFTER, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		after = field(h, "", 7);
		label(h, "&Einheiten:");
		afterUnit = units(h, c.stopAfter, after);
		h = row(g);
		new FXRadioButton(h, "U&m:", &tStop, FXDataTarget::ID_OPTION + pd::Config::STOP_AT, RADIOBUTTON_NORMAL | LAYOUT_CENTER_Y);
		stopTime = field(h, stamp(c.stopAt ? c.stopAt : now + 86400, "%H:%M:%S"), 9);
		label(h, "am");
		stopDate = field(h, stamp(c.stopAt ? c.stopAt : now + 86400, "%d.%m.%Y"), 11);
		if (!c.alert) new FXRadioButton(g, "&Wenn die Protokolldatei voll ist", &tStop, FXDataTarget::ID_OPTION + pd::Config::STOP_FULL);
		label(g, c.alert ? "Beim Beenden der Warnungssuche:" : "Beim Schließen einer Protokolldatei:");
		restart = new FXCheckButton(g, c.alert ? "Neue &Suche starten" : "Eine neue &Protokolldatei starten");
		restart->setCheck(c.restart);
		if (!c.alert) {
			runStop = new FXCheckButton(g, "&Folgenden Befehl ausführen:");
			runStop->setCheck(!c.stopCommand.empty());
			h = row(g, 18);
			stopCommand = field(h, c.stopCommand.c_str(), 34);
			new FXButton(h, "&Durchsuchen...", NULL, this, ID_STOPCOMMAND, BUTTON, 0,0,0,0, 10,10,2,2);
		}
	}
	const pd::Config& result() const { return c; }
	virtual long handle(FXObject* s, FXSelector sel, void* ptr) {
		const FXuint t = FXSELTYPE(sel);
		if (t == SEL_COMMAND || t == SEL_CHANGED) switch (FXSELID(sel)) {
		case ID_PICK: if (t == SEL_CHANGED) pick(); return 1;
		case ID_LIMIT: {
			const FXint i = list->getCurrentItem();
			if (i < 0) return 1;
			FXString v = limit->getText();
			c.counters[i].limit = atof(v.substitute(',', '.').text());
			c.counters[i].over = over->getCurrentItem() == 0;
			return 1;
		}
		case ID_FILE: files(); return 1;
		}
		if (t == SEL_COMMAND) switch (FXSELID(sel)) {
		case ID_ADD:
			browseCounters(this, [&](const pd::Path& p) {
				for (auto& k : c.counters) if (k.path == p.key()) {
					ice2kui::information(this, MBOX_OK, TITLE, "Mindestens einer der ausgewählten Leistungsindikatoren ist bereits vorhanden\nund wird nicht hinzugefügt.");
					return;
				}
				pd::LogCounter k;
				k.path = p.key();
				c.counters.push_back(k);
				refill((int)c.counters.size() - 1);
			});
			return 1;
		case ID_REMOVE: {
			const FXint i = list->getCurrentItem();
			if (i < 0) return 1;
			c.counters.erase(c.counters.begin() + i);
			refill(FXMIN(i, (FXint)c.counters.size() - 1));
			return 1;
		}
		case ID_FOLDER: {
			const FXString d = FXFileDialog::getOpenDirectory(this, "Protokollordner wählen", FXStat::isDirectory(folder->getText()) ? folder->getText() : FXString("/var/log"));
			if (!d.empty()) { folder->setText(d); files(); }
			return 1;
		}
		case ID_PROGRAM: case ID_STOPCOMMAND: {
			FXTextField* f = FXSELID(sel) == ID_PROGRAM ? program : stopCommand;
			const FXString n = FXFileDialog::getOpenFilename(this, "Wählen Sie die auszuführende Datei", f->getText().empty() ? FXString("/usr/local/bin/") : f->getText());
			if (!n.empty()) { f->setText(n); (FXSELID(sel) == ID_PROGRAM ? aRun : runStop)->setCheck(TRUE); }
			return 1;
		}
		case ID_ACCEPT: if (!collect()) return 1; break;
		}
		return FXDialogBox::handle(s, sel, ptr);
	}
};

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class PerfMon : public FXMainWindow {
	FXDECLARE(PerfMon)
	FXTreeList* tree = NULL;
	FXTreeItem *rootItem = NULL, *monitorItem = NULL, *logsItem = NULL, *counterItem = NULL, *alertItem = NULL;
	FXSwitcher* right = NULL;
	SysMonitor* monitor = NULL;
	mmc::List* list = NULL;
	mmc::Console* console = NULL;
	FXLabel* statusbar = NULL;
	std::vector<pd::Config> configs;
	std::map<std::string, bool> running;
	std::vector<int> rows;              // Zeile -> Eintrag in configs
	FXIcon *icoRoot, *icoMonitor, *icoFolder, *icoLogs, *icoCounter, *icoAlert, *icoOn, *icoOff;

	bool alerts() const { return tree->getCurrentItem() == alertItem; }
	bool logNode() const { return tree->getCurrentItem() == counterItem || alerts(); }
	int current() const { const int r = list->currentRow(); return logNode() && r >= 0 && r < (int)rows.size() ? rows[r] : -1; }
	std::string currentFile(const std::string& id) const { std::ifstream in(STATE + id + ".file"); std::string f; std::getline(in, f); return f; }
	void load();
	void show();
	bool store(const pd::Config& c, bool start);
	bool control(const std::string& id, bool start);
protected:
	PerfMon() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_REFRESH, ID_ABOUT, ID_NEW, ID_START, ID_STOP, ID_DELETE, ID_PROPS, ID_VIEWLOG, ID_POLL };
	PerfMon(FXApp* a);
	virtual void create();
	virtual ~PerfMon() { getApp()->removeTimeout(this, ID_POLL); }
	virtual FXbool close(FXbool n = FALSE) { monitor->saveSettings(getApp()->reg()); return FXMainWindow::close(n); }
	long onTree(FXObject*, FXSelector, void*) { show(); return 1; }
	long onTreeRight(FXObject*, FXSelector, void* p) { return console->treeRightClick(p); }
	long onListRight(FXObject*, FXSelector, void* p) { return console->listRightClick(p); }
	long onListDouble(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*) { load(); show(); return 1; }
	long onPoll(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	long onNew(FXObject*, FXSelector, void*);
	long onStartStop(FXObject*, FXSelector, void*);
	long onDelete(FXObject*, FXSelector, void*);
	long onProps(FXObject*, FXSelector, void*);
	long onViewLog(FXObject*, FXSelector, void*);
	bool openLog(const FXString& f) { return monitor->openLog(f.text()); }
};
FXDEFMAP(PerfMon) PerfMonMap[] = {
	FXMAPFUNC(SEL_CHANGED, PerfMon::ID_TREE, PerfMon::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, PerfMon::ID_TREE, PerfMon::onTreeRight),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, PerfMon::ID_LIST, PerfMon::onListRight),
	FXMAPFUNC(SEL_DOUBLECLICKED, PerfMon::ID_LIST, PerfMon::onListDouble),
	FXMAPFUNC(SEL_COMMAND, PerfMon::ID_REFRESH, PerfMon::onRefresh),
	FXMAPFUNC(SEL_COMMAND, PerfMon::ID_ABOUT, PerfMon::onAbout),
	FXMAPFUNC(SEL_COMMAND, PerfMon::ID_NEW, PerfMon::onNew),
	FXMAPFUNCS(SEL_COMMAND, PerfMon::ID_START, PerfMon::ID_STOP, PerfMon::onStartStop),
	FXMAPFUNC(SEL_COMMAND, PerfMon::ID_DELETE, PerfMon::onDelete),
	FXMAPFUNC(SEL_COMMAND, PerfMon::ID_PROPS, PerfMon::onProps),
	FXMAPFUNC(SEL_COMMAND, PerfMon::ID_VIEWLOG, PerfMon::onViewLog),
	FXMAPFUNC(SEL_TIMEOUT, PerfMon::ID_POLL, PerfMon::onPoll),
};
FXIMPLEMENT(PerfMon, FXMainWindow, PerfMonMap, ARRAYNUMBER(PerfMonMap))

PerfMon::PerfMon(FXApp* a) : FXMainWindow(a, "Systemmonitor", NULL, NULL, DECOR_ALL, 0,0, 900,600) {
	auto png = [&](const unsigned char* d) { FXIcon* i = new FXPNGIcon(a, d, 0, IMAGE_NEAREST); i->create(); return i; };
	icoRoot = png(resico_folder); icoFolder = icoRoot;
	icoMonitor = png(resico_pm_app); icoLogs = png(resico_lg_root); icoCounter = png(resico_lg_logs); icoAlert = png(resico_lg_alerts);
	icoOn = png(resico_lg_on); icoOff = png(resico_lg_off);
	setMiniIcon(icoMonitor);
	setIcon(new FXGIFIcon(a, resico_perfmon_32));

	FXMenuBar* menubar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	FXMenuPane* m = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&Konsole", NULL, m);
	new FXMenuCommand(m, "&Beenden", NULL, this, ID_CLOSE);
	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->treeMenu = [this](FXMenuPane* p) {
		FXTreeItem* i = tree->getCurrentItem();
		if (i == monitorItem) monitor->fillMenu(p);
		else if (i == counterItem) new FXMenuCommand(p, "Neue &Protokolleinstellungen...", NULL, this, ID_NEW);
		else if (i == alertItem) new FXMenuCommand(p, "&Neue Warnungseinstellungen...", NULL, this, ID_NEW);
	};
	console->listMenu = [this](FXMenuPane* p) {
		const int i = current();
		if (i < 0) return;
		const pd::Config& c = configs[i];
		if (running[c.id]) new FXMenuCommand(p, "&Beenden", NULL, this, ID_STOP);
		else new FXMenuCommand(p, "&Starten", NULL, this, ID_START);
		if (!c.alert && !currentFile(c.id).empty()) new FXMenuCommand(p, "Im Systemmonitor &anzeigen", NULL, this, ID_VIEWLOG);
		new FXMenuCommand(p, "&Löschen", NULL, this, ID_DELETE);
		new FXMenuCommand(p, "&Eigenschaften", NULL, this, ID_PROPS);
	};
	console->activeList = [this]() -> mmc::List* { return right && right->getCurrent() == 1 ? list : NULL; };
	new FXMenuTitle(menubar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(menubar, "&Ansicht", NULL, console->viewPane());
	m = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&Fenster", NULL, m);
	console->fillWindowMenu(m);
	m = new FXMenuPane(this);
	new FXMenuTitle(menubar, "&?", NULL, m);
	new FXMenuCommand(m, "&Info...", NULL, this, ID_ABOUT);

	FXToolBar* toolbar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
	console->toolbar(toolbar);
	new FXToolTip(a);
	statusbar = new FXLabel(this, " ", NULL, LABEL_NORMAL | FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);
	FXSplitter* split = new FXSplitter(this, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
	FXPacker* left = new FXPacker(split, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,240,0, 0,0,0,0);
	tree = new FXTreeList(left, this, ID_TREE, LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
	right = new FXSwitcher(split, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	monitor = new SysMonitor(right);
	monitor->restoreSettings(a->reg(), ice2kedition::tools() >= ice2kedition::Srv03);
	FXPacker* f = new FXPacker(right, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(f, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	console->attach(tree, left, list);
	console->part("Standardsym&bolleiste", toolbar);
	console->part("&Statusleiste", statusbar);

	rootItem = tree->appendItem(0, "Konsolenstamm", icoFolder, icoFolder);
	monitorItem = tree->appendItem(rootItem, "Systemmonitor", icoMonitor, icoMonitor);
	logsItem = tree->appendItem(rootItem, TITLE, icoLogs, icoLogs);
	counterItem = tree->appendItem(logsItem, "Leistungsindikatorenprotokolle", icoCounter, icoCounter);
	alertItem = tree->appendItem(logsItem, "Warnungen", icoAlert, icoAlert);
	tree->expandTree(rootItem);
	tree->expandTree(logsItem);
	tree->setCurrentItem(monitorItem);
	tree->selectItem(monitorItem);
}

void PerfMon::create() {
	FXMainWindow::create();
	load();
	show();
	getApp()->addTimeout(this, ID_POLL, 3000);
	FXMainWindow::show(PLACEMENT_SCREEN);
}

void PerfMon::load() {
	configs.clear();
	if (DIR* d = opendir(CONF.c_str())) {
		while (dirent* e = readdir(d)) {
			const std::string n = e->d_name;
			if (n.size() < 6 || n.substr(n.size() - 5) != ".conf") continue;
			std::ifstream in(CONF + n);
			std::stringstream t;
			t << in.rdbuf();
			pd::Config c;
			c.id = n.substr(0, n.size() - 5);
			if (pd::parseConfig(t.str(), c)) configs.push_back(c);
		}
		closedir(d);
	}
	// Das mitgelieferte Beispiel des Originals; angelegt wird es erst, wenn
	// jemand es startet oder ändert.
	bool sample = false;
	for (auto& c : configs) if (c.id == SAMPLE_ID) sample = true;
	if (!sample) {
		pd::Config c;
		c.id = SAMPLE_ID;
		c.name = "Systemübersicht";
		c.comment = "Dieses Protokoll enthält eine Übersicht der Systemleistung.";
		c.base = "Systemuebersicht";
		c.start = pd::Config::START_MANUAL;
		for (const char* p : { "\\Prozessor(_Total)\\Prozessorzeit (%)", "\\Speicher\\Seiten/s", "\\Physikalischer Datenträger(_Total)\\Durchschnittl. Warteschlangenlänge des Datenträgers" }) { pd::LogCounter k; k.path = p; c.counters.push_back(k); }
		configs.push_back(c);
	}
	std::sort(configs.begin(), configs.end(), [](const pd::Config& a, const pd::Config& b) { return strcasecmp(a.name.c_str(), b.name.c_str()) < 0; });
	running.clear();
	std::vector<std::string> args = { "systemctl", "is-active" };
	for (auto& c : configs) args.push_back("ice2k-perflog@" + c.id + ".service");
	std::string out;
	run(args, out, false);
	std::istringstream in(out);
	std::string l;
	for (auto& c : configs) running[c.id] = std::getline(in, l) && l == "active";
}

void PerfMon::show() {
	FXTreeItem* cur = tree->getCurrentItem();
	if (cur == monitorItem) { right->setCurrent(0); statusbar->setText(" "); return; }
	right->setCurrent(1);
	list->clearItems();
	while (list->getNumHeaders()) list->removeHeader(0);
	rows.clear();
	auto simple = [&](std::initializer_list<FXTreeItem*> items) { list->appendHeader("Name", NULL, 260); for (FXTreeItem* i : items) list->appendItem(i->getText(), i->getOpenIcon(), i->getOpenIcon()); };
	if (cur == rootItem) simple({ monitorItem, logsItem });
	else if (cur == logsItem) {
		list->appendHeader("Name", NULL, 220);
		list->appendHeader("Beschreibung", NULL, 340);
		list->appendItem("Leistungsindikatorenprotokolle\tKonfiguriert Leistungsindikatorenprotokolle.", icoCounter, icoCounter);
		list->appendItem("Warnungen\tKonfiguriert Leistungswarnungen.", icoAlert, icoAlert);
	} else {
		list->appendHeader("Name", NULL, 170);
		list->appendHeader("Kommentar", NULL, 260);
		if (!alerts()) { list->appendHeader("Protokolldateityp", NULL, 110); list->appendHeader("Protokolldateiname", NULL, 300); }
		for (size_t i = 0; i < configs.size(); i++) {
			const pd::Config& c = configs[i];
			if (c.alert != alerts()) continue;
			FXString comment = c.comment.c_str();
			comment.substitute('\n', ' ');
			FXString t = FXString(c.name.c_str()) + "\t" + comment;
			if (!c.alert) {
				const std::string f = currentFile(c.id);
				t += FXString("\t") + (c.tsv ? "Textdatei - TSV" : "Textdatei - CSV") + "\t" + (f.empty() ? pd::fileName(c, c.serial, pd::wallClock()) : f).c_str();
			}
			FXIcon* ic = running[c.id] ? icoOn : icoOff;
			list->appendItem(t, ic, ic);
			rows.push_back((int)i);
		}
	}
	int on = 0;
	for (auto& r : running) on += r.second;
	statusbar->setText(on ? FXStringFormat("%d Protokoll(e) oder Warnung(en) werden ausgeführt.", on) : FXString(" "));
}

// Protokolle enden auch von selbst; die Farbe soll das zeigen.
long PerfMon::onPoll(FXObject*, FXSelector, void*) {
	if (logNode() && !getApp()->getModalWindow() && !getApp()->getPopupWindow()) {
		const auto before = running;
		const int sel = list->currentRow();
		load();
		if (running != before) { show(); if (sel >= 0) list->selectRow(sel); }
	}
	getApp()->addTimeout(this, ID_POLL, 3000);
	return 1;
}

bool PerfMon::control(const std::string& id, bool start) {
	const std::string u = "ice2k-perflog@" + id + ".service";
	std::string out;
	getApp()->beginWaitCursor();
	// Bei jedem Start neu geschrieben: Der Pfad des Dienstes kann sich geändert haben.
	const int rc = start
		? run({ "sh", "-c", "cat > \"$1\" && systemctl daemon-reload && systemctl enable \"$2\" && systemctl restart \"$2\" && sleep 0.4 && { [ \"$(systemctl is-active \"$2\")\" = active ] || { systemctl status --no-pager -n 5 \"$2\"; exit 1; }; }", "sh", UNIT, u }, out, true, unitText())
		: run({ "systemctl", "disable", "--now", u }, out, true);
	getApp()->endWaitCursor();
	if (rc != 0) ice2kui::error(this, MBOX_OK, TITLE, "%s", ((start ? "Das Protokoll oder die Warnung konnte nicht gestartet werden:\n\n" : "Das Protokoll oder die Warnung konnte nicht beendet werden:\n\n") + out).c_str());
	return rc == 0;
}

bool PerfMon::store(const pd::Config& c, bool start) {
	std::string out;
	if (run({ "sh", "-c", "mkdir -p \"$(dirname \"$1\")\" && cat > \"$1.neu\" && chmod 644 \"$1.neu\" && mv \"$1.neu\" \"$1\"", "sh", CONF + c.id + ".conf" }, out, true, pd::serialize(c)) != 0) {
		ice2kui::error(this, MBOX_OK, TITLE, "Einige Änderungen an %s wurden möglicherweise nicht übernommen.\n\n%s", c.name.c_str(), out.c_str());
		return false;
	}
	return !start || control(c.id, true);
}

long PerfMon::onNew(FXObject*, FXSelector, void*) {
	if (!haveRoot(this)) return 1;
	const bool alert = alerts();
	FXString name;
	if (!mmc::askText(this, alert ? "Neue Warnungseinstellungen" : "Neue Protokolleinstellungen", "Name:", name)) return 1;
	pd::Config c;
	c.id = pd::makeId(name.text());
	c.name = name.text();
	c.base = c.name;
	c.alert = alert;
	c.interval = alert ? 5 : 15;
	c.startAt = (long)time(NULL);
	for (char& x : c.base) if (x == '/') x = '-';
	for (auto& o : configs) if (o.id == c.id || o.name == c.name) { ice2kui::error(this, MBOX_OK, TITLE, "Der Name \"%s\" ist bereits vorhanden.", name.text()); return 1; }
	LogDialog dlg(this, c, configs, "");
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	// Wie im Original: ein Zeitplan "Um ..." gilt sofort.
	store(dlg.result(), dlg.result().start == pd::Config::START_AT);
	return onRefresh(NULL, 0, NULL);
}

long PerfMon::onProps(FXObject*, FXSelector, void*) {
	const int i = current();
	if (i < 0 || !haveRoot(this)) return 1;
	const bool was = running[configs[i].id];
	LogDialog dlg(this, configs[i], configs, was ? currentFile(configs[i].id) : "");
	if (!dlg.execute(PLACEMENT_OWNER)) return 1;
	store(dlg.result(), was || (dlg.result().start == pd::Config::START_AT && dlg.result().startAt > (long)time(NULL)));
	return onRefresh(NULL, 0, NULL);
}

long PerfMon::onStartStop(FXObject*, FXSelector sel, void*) {
	const int i = current();
	if (i < 0 || !haveRoot(this)) return 1;
	const pd::Config c = configs[i];
	const int row = list->currentRow();
	if (FXSELID(sel) == ID_STOP) control(c.id, false);
	else {
		const std::string e = pd::validate(c, (long)time(NULL));
		if (!e.empty()) ice2kui::error(this, MBOX_OK, TITLE, "%s", e.c_str());
		else {
			pd::Config n = c;
			n.startAt = 0;                 // von Hand gestartet: nicht mehr warten
			store(n, true);
		}
	}
	onRefresh(NULL, 0, NULL);
	list->selectRow(row);
	return 1;
}

long PerfMon::onDelete(FXObject*, FXSelector, void*) {
	const int i = current();
	if (i < 0) return 1;
	const pd::Config c = configs[i];
	if (c.id == SAMPLE_ID) { ice2kui::error(this, MBOX_OK, TITLE, "Beispielprotokolle und Warnungsabfragen können nicht gelöscht werden."); return 1; }
	if (ice2kui::question(this, MBOX_YES_NO, TITLE, running[c.id] ? "Das Protokoll oder die Warnung wird ausgeführt. Soll es gelöscht werden?" : "Möchten Sie \"%s\" löschen?\n\nDie Protokolldateien bleiben erhalten.", c.name.c_str()) != MBOX_CLICKED_YES || !haveRoot(this)) return 1;
	std::string out;
	if (run({ "sh", "-c", "systemctl disable --now \"ice2k-perflog@$1.service\" >/dev/null 2>&1; rm -f \"$2$1.conf\" \"$3$1.serial\" \"$3$1.file\"", "sh", c.id, CONF, STATE }, out, true) != 0) ice2kui::error(this, MBOX_OK, TITLE, "%s", out.c_str());
	return onRefresh(NULL, 0, NULL);
}

long PerfMon::onViewLog(FXObject*, FXSelector, void*) {
	const int i = current();
	if (i < 0 || !monitor->openLog(currentFile(configs[i].id))) return 1;
	tree->setCurrentItem(monitorItem);
	tree->selectItem(monitorItem);
	show();
	return 1;
}

long PerfMon::onListDouble(FXObject*, FXSelector, void*) {
	if (current() >= 0) return onProps(NULL, 0, NULL);
	const int r = list->currentRow();
	if (r >= 0) console->openChild(list->rowText(r).section('\t', 0));
	return 1;
}

long PerfMon::onAbout(FXObject*, FXSelector, void*) {
	ice2kui::information(this, MBOX_OK, "Info", "Systemmonitor (ice2k)\n\n"
		"Nachbau von perfmon.msc aus Windows 2000.\n"
		"Die Messwerte kommen aus /proc und /sys.");
	return 1;
}

int main(int argc, char* argv[]) {
	FXApp application("PerfMon", "Ice2KProj");
	ice2kui::Session ice2kSession(application);
	application.init(argc, argv);
	PerfMon* w = new PerfMon(&application);
	application.create();
	if (argc > 1) w->openLog(argv[1]);   // Protokolldatei direkt ansehen
	return application.run();
}
