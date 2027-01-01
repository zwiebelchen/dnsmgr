// ntbackup.cpp -- Sicherung
//
// Nachbau des Sicherungsprogramms aus Windows 2000/Server 2003: Sichern,
// Wiederherstellen, geplante Aufträge und Automatische Systemwieder-
// herstellung (ASR). Einstellungen und Zustand: backupcore, Dienstteil auf dem
// Server: ice2k-backup.py (restic, Relax-and-Recover).
#include <fx.h>
#include <FXGIFIcon.h>
#include <FXPNGIcon.h>
#include <algorithm>
#include <cstdlib>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "backupcore.h"
#include "../common/mmc/mmc.h"
#include "../common/remote/connect.h"
#include "../common/sysrun/sysrun.h"
#include "../common/ui/dlg.h"
#include "../common/ui/wizard2k.h"

using namespace ice2kui;
using namespace backup;

static const FXString TITLE = "Sicherung";
static bool g_haveRoot = false;

static int root(const Args& args, const std::string& input, std::string& out, std::string& err) {
	Args a = { "i2ksudo" };
	a.insert(a.end(), args.begin(), args.end());
	return remote::run(a, out, &err, false, &input);
}
static bool call(FXWindow* w, const Args& a, const std::string& in, std::string& out, const char* what) {
	std::string e;
	out.clear();
	w->getApp()->beginWaitCursor();
	const bool ok = agent(root, a, in, out, e);
	w->getApp()->endWaitCursor();
	if (!ok) error(w, MBOX_OK, TITLE.text(), "%s\n\n%s", what, e.c_str());
	return ok;
}
static std::string when(time_t t, const char* f = "%d.%m.%Y %H:%M") {
	if (!t) return "";
	char b[40];
	struct tm x;
	localtime_r(&t, &x);
	strftime(b, sizeof b, f, &x);
	return b;
}
static FXFont* boldFont() {
	static FXFont* f = NULL;
	if (!f) {
		FXFontDesc d;
		FXApp::instance()->getNormalFont()->getFontDesc(d);
		d.weight = FXFont::Bold;
		f = new FXFont(FXApp::instance(), d);
		f->create();
	}
	return f;
}

struct Icons {
	enum Kind { FOLDER, FILE_, DRIVE, SYSTEM, MAIL };
	FXIcon* pick[5][3];
	FXIcon *root, *medium, *snap, *job, *jobBad, *save, *restore, *asr;
	void load(FXApp* a) {
		auto png = [&](const unsigned char* d) { FXIcon* i = new FXPNGIcon(a, d, 0, IMAGE_NEAREST); i->create(); return i; };
		const unsigned char* const P[5][3] = { { resico_bk_folder0, resico_bk_folder1, resico_bk_folder2 }, { resico_bk_file0, resico_bk_file1, resico_bk_file2 },
			{ resico_bk_drive0, resico_bk_drive1, resico_bk_drive2 }, { resico_bk_system0, resico_bk_system1, resico_bk_system2 }, { resico_bk_mail0, resico_bk_mail1, resico_bk_mail2 } };
		for (int k = 0; k < 5; k++) for (int s = 0; s < 3; s++) pick[k][s] = png(P[k][s]);
		root = png(resico_bk_root); medium = png(resico_bk_medium); snap = png(resico_bk_snap); job = png(resico_bk_job); jobBad = png(resico_bk_jobbad);
		save = png(resico_bk_big_save); restore = png(resico_bk_big_restore); asr = png(resico_bk_big_asr);
	}
};
static Icons ico;

// ---------------------------------------------------------------------
// Auswahl mit Kontrollkästchen: links Ordner, rechts der Inhalt
// ---------------------------------------------------------------------
class Node : public FXTreeItem {
	FXDECLARE(Node)
protected:
	Node() {}
public:
	std::string path;
	Icons::Kind kind = Icons::FOLDER;
	bool loaded = false;
	Node(const FXString& t, const std::string& p, Icons::Kind k) : FXTreeItem(t, ico.pick[k][0], ico.pick[k][0], NULL), path(p), kind(k) {}
};
FXIMPLEMENT(Node, FXTreeItem, NULL, 0)

class Picker : public FXSplitter {
	FXDECLARE(Picker)
	FXTreeList* tree;
	mmc::List* list;
	std::vector<Entry> now;                             // Inhalt des gewählten Ordners
	std::string dir;
protected:
	Picker() {}
public:
	typedef std::function<bool(const std::string&, std::vector<Entry>&)> Loader;
	Loader load;
	Selection sel;
	std::function<void()> changed;
	enum { ID_TREE = FXSplitter::ID_LAST, ID_LIST };

	Picker(FXComposite* p, FXuint opts, FXint treeWidth) : FXSplitter(p, opts | SPLITTER_TRACKING) {
		FXPacker* a = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,treeWidth,0, 0,0,0,0);
		tree = new FXTreeList(a, this, ID_TREE, LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
		FXPacker* b = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		list = new mmc::List(b, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		list->appendHeader("Name", NULL, 190); list->appendHeader("Größe", NULL, 75); list->appendHeader("Geändert am", NULL, 115);
	}
	void clear() { tree->clearItems(); list->clearItems(); now.clear(); dir.clear(); }
	Node* add(Node* parent, const FXString& text, const std::string& path, Icons::Kind k) {
		Node* n = new Node(text, path, k);
		tree->appendItem(parent, n);
		n->loaded = path[0] == '@';
		n->setHasItems(!n->loaded);
		paint(n);
		return n;
	}
	void open(Node* n) { expand(n); tree->expandTree(n); tree->setCurrentItem(n); tree->selectItem(n); showDir(n); }
	void refresh() { for (FXTreeItem* i = tree->getFirstItem(); i; i = i->getNext()) all((Node*)i); marks(); if (changed) changed(); }

	// Gewählte Pfade ohne Ausnahmen: Ein teilweise gewählter Ordner zerfällt in
	// das, was darin gewählt ist.
	bool resolve(std::vector<std::string>& out) {
		if (!sel.hasExceptions()) { out = sel.included(); return true; }
		for (auto& p : sel.included()) if (!below(p, out) && !split(p, out)) return false;
		return true;
	}

	long onExpand(FXObject*, FXSelector, void* p) { expand((Node*)p); return 1; }
	long onCurrent(FXObject*, FXSelector, void* p) { if (p) showDir((Node*)p); return 1; }
	long onTreePress(FXObject*, FXSelector, void* p) {
		const FXEvent* e = (const FXEvent*)p;
		FXTreeItem* i = tree->getItemAt(e->win_x, e->win_y);
		if (!i || tree->hitItem(i, e->win_x, e->win_y) != 1) return 0;
		toggle(((Node*)i)->path);
		tree->setCurrentItem(i, true);
		tree->selectItem(i);
		return 1;
	}
	long onListPress(FXObject*, FXSelector, void* p) {
		const FXEvent* e = (const FXEvent*)p;
		const int r = list->rowAt(e->win_x, e->win_y);
		if (r < 0 || e->win_x - list->getXPosition() > 22) return 0;
		toggle(joinPath(dir, now[r].name));
		list->selectRow(r);
		return 1;
	}
	long onTreeKey(FXObject*, FXSelector, void* p) {
		if (((const FXEvent*)p)->code != KEY_space || !tree->getCurrentItem()) return 0;
		toggle(((Node*)tree->getCurrentItem())->path);
		return 1;
	}
	long onListKey(FXObject*, FXSelector, void* p) {
		if (((const FXEvent*)p)->code != KEY_space || list->currentRow() < 0) return 0;
		toggle(joinPath(dir, now[list->currentRow()].name));
		return 1;
	}
	long onListDouble(FXObject*, FXSelector, void* p) {
		const int r = list->currentRow();
		Node* n = (Node*)tree->getCurrentItem();
		if (r < 0 || !n || !now[r].dir) return 1;
		expand(n);
		tree->expandTree(n);
		for (FXTreeItem* i = n->getFirst(); i; i = i->getNext()) if (((Node*)i)->path == joinPath(dir, now[r].name)) { tree->setCurrentItem(i); tree->selectItem(i); tree->makeItemVisible(i); showDir((Node*)i); break; }
		return 1;
	}
private:
	static bool below(const std::string& p, const std::vector<std::string>& v) { for (auto& t : v) if (p == t || p.compare(0, t.size() + 1, t + "/") == 0) return true; return false; }
	bool split(const std::string& p, std::vector<std::string>& out) {
		const Selection::Check c = sel.state(p);
		if (c == Selection::ON) out.push_back(p);
		if (c != Selection::PARTIAL) return true;
		std::vector<Entry> v;
		if (!load(p, v)) return false;
		for (auto& e : v) if (!below(joinPath(p, e.name), out) && !split(joinPath(p, e.name), out)) return false;
		return true;
	}
	void toggle(const std::string& p) { sel.toggle(p); refresh(); }
	void paint(Node* n) { FXIcon* i = ico.pick[n->kind][sel.state(n->path)]; tree->setItemOpenIcon(n, i); tree->setItemClosedIcon(n, i); }
	void all(Node* n) { paint(n); for (FXTreeItem* c = n->getFirst(); c; c = c->getNext()) all((Node*)c); }
	void marks() { for (size_t i = 0; i < now.size(); i++) list->setRowIcon((int)i, ico.pick[now[i].dir ? Icons::FOLDER : Icons::FILE_][sel.state(joinPath(dir, now[i].name))]); }
	bool read(Node* n, std::vector<Entry>& v) {
		getApp()->beginWaitCursor();
		const bool ok = load && load(n->path, v);
		getApp()->endWaitCursor();
		return ok;
	}
	void expand(Node* n) {
		if (n->loaded) return;
		n->loaded = true;
		std::vector<Entry> v;
		if (!read(n, v)) { n->setHasItems(false); tree->update(); return; }
		for (auto& e : v) if (e.dir) add(n, fx(e.name), joinPath(n->path, e.name), Icons::FOLDER);
		n->setHasItems(n->getFirst() != NULL);
		tree->recalc();
	}
	void showDir(Node* n) {
		list->clearItems();
		now.clear();
		dir = n->path;
		if (dir[0] == '@') return;
		read(n, now);
		for (auto& e : now) list->appendItem(fx(e.name + "\t" + (e.dir ? "" : sizeText(e.size)) + "\t" + when(e.time)));
		marks();
	}
};
FXDEFMAP(Picker) PickerMap[] = {
	FXMAPFUNC(SEL_EXPANDED, Picker::ID_TREE, Picker::onExpand),
	FXMAPFUNC(SEL_CHANGED, Picker::ID_TREE, Picker::onCurrent),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, Picker::ID_TREE, Picker::onTreePress),
	FXMAPFUNC(SEL_KEYPRESS, Picker::ID_TREE, Picker::onTreeKey),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, Picker::ID_LIST, Picker::onListPress),
	FXMAPFUNC(SEL_KEYPRESS, Picker::ID_LIST, Picker::onListKey),
	FXMAPFUNC(SEL_DOUBLECLICKED, Picker::ID_LIST, Picker::onListDouble),
};
FXIMPLEMENT(Picker, FXSplitter, PickerMap, ARRAYNUMBER(PickerMap))

static bool loadLocal(FXWindow* w, const std::string& path, std::vector<Entry>& v) {
	std::string out;
	if (!call(w, { "ls", path }, "", out, "Der Ordner kann nicht angezeigt werden.")) return false;
	v = parseEntries(out);
	return true;
}
static void fillLocal(Picker* p, const State& st) {
	p->clear();
	p->load = [p](const std::string& path, std::vector<Entry>& v) { return loadLocal(p, path, v); };
	Node* top = p->add(NULL, "Lokale Datenträger (/)", "/", Icons::DRIVE);
	p->add(NULL, "Systemstatus", "@system", Icons::SYSTEM);
	if (st.mail) p->add(NULL, "Exchange-Postfächer", "@mail", Icons::MAIL);
	p->open(top);
}

// ---------------------------------------------------------------------
// Kalender der geplanten Aufträge
// ---------------------------------------------------------------------
class Calendar : public FXFrame {
	FXDECLARE(Calendar)
	struct Hit { FXint x, y; int job; };
	std::vector<Hit> hits;
	FXColor grey = FXRGB(212, 208, 200);
protected:
	Calendar() {}
public:
	const State* st = NULL;
	int year = 2000, month = 0;                         // month 0..11
	std::function<void(int)> chosen;
	std::function<void(int)> dayClicked;                // Wochentag, 0 = Montag

	Calendar(FXComposite* p, FXuint opts) : FXFrame(p, opts | FRAME_SUNKEN | FRAME_THICK) { flags |= FLAG_ENABLED; }
	virtual FXint getDefaultWidth() { return 430; }
	virtual FXint getDefaultHeight() { return 230; }
	void shift(int by) { month += by; while (month < 0) { month += 12; year--; } while (month > 11) { month -= 12; year++; } update(); }

	int firstCell() const { struct tm t = {}; t.tm_year = year - 1900; t.tm_mon = month; t.tm_mday = 1; t.tm_hour = 12; t.tm_isdst = -1; mktime(&t); return (t.tm_wday + 6) % 7; }
	int daysIn() const { struct tm t = {}; t.tm_year = year - 1900; t.tm_mon = month + 1; t.tm_mday = 0; t.tm_hour = 12; t.tm_isdst = -1; mktime(&t); return t.tm_mday; }
	long onPaint(FXObject*, FXSelector, void* ptr) {
		FXDCWindow dc(this, (FXEvent*)ptr);
		dc.setFont(getApp()->getNormalFont());
		dc.setForeground(FXRGB(255, 255, 255));
		dc.fillRectangle(0, 0, width, height);
		static const char* const D[] = { "Mo", "Di", "Mi", "Do", "Fr", "Sa", "So" };
		const FXint head = 18, cw = (width - 4) / 7, ch = (height - 4 - head) / 6;
		dc.setForeground(grey);
		dc.fillRectangle(2, 2, width - 4, head);
		dc.setForeground(FXRGB(0, 0, 0));
		for (int i = 0; i < 7; i++) dc.drawText(2 + i * cw + (cw - getApp()->getNormalFont()->getTextWidth(D[i], 2)) / 2, 15, D[i], 2);
		time_t now = time(NULL);
		struct tm t;
		localtime_r(&now, &t);
		hits.clear();
		const int f = firstCell(), n = daysIn();
		for (int c = 0; c < 42; c++) {
			const FXint x = 2 + (c % 7) * cw, y = 2 + head + (c / 7) * ch;
			const int d = c - f + 1;
			const bool in = d >= 1 && d <= n, today = in && year == t.tm_year + 1900 && month == t.tm_mon && d == t.tm_mday;
			dc.setForeground(!in ? grey : today ? FXRGB(255, 255, 206) : FXRGB(255, 255, 255));
			dc.fillRectangle(x, y, cw, ch);
			dc.setForeground(FXRGB(160, 160, 160));
			dc.drawRectangle(x, y, cw, ch);
			if (!in) continue;
			dc.setForeground(today ? FXRGB(0, 0, 132) : FXRGB(0, 0, 0));
			const FXString s = FXStringVal(d);
			dc.drawText(x + cw - 4 - getApp()->getNormalFont()->getTextWidth(s), y + 13, s);
			// Nur was noch kommt: Vergangenes steht in den Berichten
			const bool past = year < t.tm_year + 1900 || (year == t.tm_year + 1900 && (month < t.tm_mon || (month == t.tm_mon && d < t.tm_mday)));
			if (!st || past) continue;
			FXint px = x + 3;
			for (size_t j = 0; j < st->jobs.size(); j++) if (st->jobs[j].on(c % 7) && px + 16 < x + cw) {
				const auto r = st->last.find(st->jobs[j].id);
				const bool bad = r != st->last.end() && (r->second.result == "fail" || r->second.result == "warn");
				dc.drawIcon(bad ? ico.jobBad : ico.job, px, y + ch - 18);
				hits.push_back({ px, y + ch - 18, (int)j });
				px += 17;
			}
		}
		drawFrame(dc, 0, 0, width, height);
		return 1;
	}
	int jobAt(FXint x, FXint y) const { for (auto& h : hits) if (x >= h.x && x < h.x + 16 && y >= h.y && y < h.y + 16) return h.job; return -1; }
	long onPress(FXObject*, FXSelector, void* p) {
		const FXEvent* e = (const FXEvent*)p;
		const int j = jobAt(e->win_x, e->win_y);
		if (j >= 0) { if (chosen) chosen(j); }
		else if (e->click_count == 2 && dayClicked && e->win_y > 20) dayClicked(std::min(6, (e->win_x - 2) * 7 / std::max(1, width - 4)));
		return 1;
	}
	long onTip(FXObject* s, FXSelector, void*) {
		FXint x, y;
		FXuint b;
		getCursorPosition(x, y, b);
		const int j = jobAt(x, y);
		if (j < 0) return 0;
		FXString t = fx(st->jobs[j].name + ", " + st->jobs[j].schedule());
		s->handle(this, FXSEL(SEL_COMMAND, ID_SETSTRINGVALUE), &t);
		return 1;
	}
};
FXDEFMAP(Calendar) CalendarMap[] = {
	FXMAPFUNC(SEL_PAINT, 0, Calendar::onPaint),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, 0, Calendar::onPress),
	FXMAPFUNC(SEL_QUERY_TIP, 0, Calendar::onTip),
};
FXIMPLEMENT(Calendar, FXFrame, CalendarMap, ARRAYNUMBER(CalendarMap))

// ---------------------------------------------------------------------
// Bericht und Fortschritt
// ---------------------------------------------------------------------
static void showReport(FXWindow* owner, const std::string& path) {
	std::string out;
	if (!call(owner, { "log", path }, "", out, "Der Bericht kann nicht gelesen werden.")) return;
	Dlg d(owner, "Sicherungsbericht");
	FXHorizontalFrame* b = d.buttons();
	d.button(b, "Schließen", [&] { d.finish(true); }, BUTTON_DEFAULT);
	FXPacker* f = new FXPacker(&d, FRAME_SUNKEN | FRAME_THICK, 0,0,0,0, 0,0,0,0);
	FXText* t = new FXText(f, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP);
	t->setVisibleRows(22);
	t->setVisibleColumns(90);
	t->setText(fx(out));
	d.execute(PLACEMENT_OWNER);
}

// Klick und Pfeiltasten: Den ersten Eintrag hält FOX von Anfang an für den
// aktuellen, ein Klick darauf meldet nur SEL_COMMAND.
class PickAct : public FXObject {
	std::function<void()> f;
public:
	PickAct(std::function<void()> fn) : f(fn) {}
	virtual long handle(FXObject*, FXSelector sel, void*) { if (FXSELTYPE(sel) != SEL_CHANGED && FXSELTYPE(sel) != SEL_COMMAND) return 0; f(); return 1; }
};

// Zeigt den laufenden Vorgang, bis er fertig ist. "Schließen" lässt ihn im
// Hintergrund weiterlaufen. Liefert das Ergebnis oder leer.
class ProgressDlg : public Dlg {
	FXDECLARE(ProgressDlg)
	FXLabel *what, *phase, *current, *time_, *files, *bytes, *hint;
	FXProgressBar* bar;
	FXButton *stopB, *report, *close_;
	int failures = 0;
protected:
	ProgressDlg() : Dlg(NULL, "") {}
public:
	Status s;
	enum { ID_TICK = Dlg::ID_LAST };
	ProgressDlg(FXWindow* owner, const FXString& title) : Dlg(owner, title) {
		FXHorizontalFrame* b = buttons();
		stopB = button(b, "&Abbrechen", [this] {
			if (question(this, MBOX_YES_NO, TITLE.text(), "Soll der Vorgang wirklich abgebrochen werden?") != MBOX_CLICKED_YES) return;
			std::string out;
			call(this, { "cancel" }, "", out, "Der Vorgang konnte nicht abgebrochen werden.");
		});
		report = button(b, "&Bericht...", [this] { showReport(this, s.report); });
		close_ = button(b, "&Schließen", [this] { finish(true); }, BUTTON_DEFAULT);
		report->disable();
		auto line = [&](const char* t) { FXHorizontalFrame* r = row(this); label(r, t, 90); FXLabel* l = new FXLabel(r, " ", NULL, FRAME_SUNKEN | JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 4,4,2,2); return l; };
		what = line("Auftrag:");
		phase = line("Status:");
		bar = new FXProgressBar(this, NULL, 0, PROGRESSBAR_NORMAL | LAYOUT_FILL_X | FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_HEIGHT, 0,0,0,20);
		bar->setTotal(100);
		current = line("Verarbeite:");
		time_ = line("Vergangen:");
		files = line("Dateien:");
		bytes = line("Bytes:");
		hint = text(this, "Der Vorgang läuft auf dem Server weiter, auch wenn Sie dieses Fenster schließen.");
		new FXFrame(this, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,470,1);
	}
	virtual ~ProgressDlg() { getApp()->removeTimeout(this, ID_TICK); }
	virtual void create() { Dlg::create(); tick(); }
	long onTick(FXObject*, FXSelector, void*) { tick(); return 1; }
	void tick() {
		std::string out, e;
		if (!agent(root, { "status" }, "", out, e)) { if (++failures > 5) { phase->setText("Der Server antwortet nicht."); return; } }
		else {
			failures = 0;
			s = parseStatus(out);
			what->setText(fx(s.name));
			phase->setText(fx(s.phase));
			bar->setProgress(s.percent);
			std::string c = s.current;
			while (getApp()->getNormalFont()->getTextWidth(c.c_str(), c.size()) > 350 && c.size() > 8) c = "..." + c.substr(7);
			for (size_t i = 3; i < c.size() && (c[i] & 0xC0) == 0x80; ) c.erase(i, 1);
			current->setText(c.empty() ? FXString(" ") : fx(c));
			const long t = s.started ? (long)((s.finished ? s.finished : ::time(NULL)) - s.started) : 0;
			time_->setText(FXStringFormat("%ld:%02ld:%02ld", t / 3600, t / 60 % 60, t % 60));
			files->setText(fx(std::to_string(s.files) + (s.totalFiles && !s.finished ? " von " + std::to_string(s.totalFiles) : "")));
			bytes->setText(fx(sizeText(s.bytes) + (s.totalBytes && !s.finished ? " von " + sizeText(s.totalBytes) : "")));
			if (s.finished) {
				stopB->disable();
				if (!s.report.empty()) report->enable();
				hint->setText(s.result == "ok" ? "Der Vorgang wurde erfolgreich abgeschlossen." : s.result == "warn" ? "Einige Dateien ließen sich nicht verarbeiten. Einzelheiten stehen im Bericht." : s.result == "stop" ? "Der Vorgang wurde abgebrochen." : "Der Vorgang ist fehlgeschlagen. Der Grund steht im Bericht.");
				return;
			}
		}
		getApp()->addTimeout(this, ID_TICK, 1000);
	}
};
FXDEFMAP(ProgressDlg) ProgressMap[] = { FXMAPFUNC(SEL_TIMEOUT, ProgressDlg::ID_TICK, ProgressDlg::onTick) };
FXIMPLEMENT(ProgressDlg, Dlg, ProgressMap, ARRAYNUMBER(ProgressMap))

// ---------------------------------------------------------------------
// Sicherungsmedien
// ---------------------------------------------------------------------
static void showKey(FXWindow* owner, const std::string& name, const std::string& key, bool fresh) {
	Dlg d(owner, "Schlüssel des Sicherungsmediums");
	FXHorizontalFrame* b = d.buttons();
	d.button(b, "OK", [&] { d.finish(true); }, BUTTON_DEFAULT);
	if (fresh) text(&d, "Das Sicherungsmedium ist eingerichtet. Alle Sicherungen darauf sind verschlüsselt.");
	text(&d, fx("Schlüssel für \"" + name + "\":"));
	FXTextField* f = field(&d, key, 40);
	f->setEditable(false);
	text(&d, "Bewahren Sie ihn außerhalb dieses Servers auf, zum Beispiel ausgedruckt oder im\nKennwortspeicher. Geht der Server verloren, kommen Sie ohne diesen Schlüssel nicht\nmehr an die Sicherungen. Niemand kann ihn wiederherstellen.");
	d.execute(PLACEMENT_OWNER);
}

// Liefert die Kennung des neuen Mediums oder leer
static std::string addMedium(FXWindow* owner) {
	Dlg d(owner, "Sicherungsmedium hinzufügen");
	std::string result, out;
	FXListBox* type;
	FXSwitcher* sw;
	FXTextField *folder, *share, *shareUser, *sharePw, *host, *hostDir, *hostUser, *url, *access, *secret, *name, *key, *pub;
	d.okCancel([&] {
		const int t = type->getCurrentItem();
		static const char* const K[] = { "folder", "smb", "sftp", "s3" };
		std::string loc, user, pw;
		if (t == 0) loc = trimmed(folder->getText());
		else if (t == 1) { loc = trimmed(share->getText()); user = trimmed(shareUser->getText()); pw = sharePw->getText().text(); }
		else if (t == 2) { loc = trimmed(host->getText()) + trimmed(hostDir->getText()); user = trimmed(hostUser->getText()); }
		else { loc = trimmed(url->getText()); user = trimmed(access->getText()); pw = secret->getText().text(); }
		if (loc.empty()) return d.fail("Geben Sie an, wo die Sicherungen liegen sollen.");
		const std::string n = trimmed(name->getText());
		const std::string in = std::string(K[t]) + "\n" + loc + "\n" + user + "\n" + pw + "\n" + trimmed(key->getText()) + "\n" + n + "\n";
		std::string e;
		d.getApp()->beginWaitCursor();
		const bool ok = agent(root, { "connect" }, in, out, e);
		d.getApp()->endWaitCursor();
		if (!ok && e == "SCHLUESSEL") { d.fail("Dort liegen bereits Sicherungen. Geben Sie unten den zugehörigen Schlüssel ein, um sie weiter zu verwenden."); key->setFocus(); return false; }
		if (!ok) return d.fail("Das Sicherungsmedium konnte nicht eingerichtet werden.\n\n" + e);
		std::vector<std::string> f;
		std::string cur;
		for (char c : out + "\t") if (c == '\t' || c == '\n') { f.push_back(cur); cur.clear(); } else cur += c;
		if (f.size() < 4) return d.fail("Der Server hat unerwartet geantwortet.");
		result = f[0];
		if (f[3] == "1") warning(&d, MBOX_OK, TITLE.text(), "Der Ordner liegt auf demselben Datenträger wie das System.\n\nFällt dieser Datenträger aus, sind auch die Sicherungen verloren. Für die Automatische Systemwiederherstellung ist der Ordner nicht geeignet.");
		if (f[2] == "1") showKey(&d, n.empty() ? loc : n, f[1], true);
		return true;
	});
	FXHorizontalFrame* r = row(&d);
	label(r, "&Art:", 130);
	type = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	for (const char* t : { "Ordner (zweite Festplatte, USB-Laufwerk, eingehängtes Netzlaufwerk)", "Windows-Freigabe", "SFTP-Server", "S3-Speicher" }) type->appendItem(t);
	type->setNumVisible(4);
	sw = new FXSwitcher(&d, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
	auto page = [&] { return new FXVerticalFrame(sw, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,6); };
	auto line = [&](FXComposite* p, const char* t, const char* v = "", bool hidden = false) {
		FXHorizontalFrame* h = row(p);
		label(h, t, 130);
		FXTextField* f = field(h, v, 46);
		if (hidden) f->setTextStyle(f->getTextStyle() | TEXTFIELD_PASSWD);
		return f;
	};
	FXVerticalFrame* p = page();
	folder = line(p, "&Ordner:", "/media/");
	d.button(row(p, LAYOUT_RIGHT), "&Durchsuchen...", [&] { browseDir(&d, folder); });
	text(p, "Leerer oder neuer Ordner. Er muss vor jeder Sicherung erreichbar sein, ein Laufwerk also\neingehängt (mit Eintrag in /etc/fstab, am besten mit der Option nofail).");
	p = page();
	share = line(p, "&Freigabe:", "\\\\server\\freigabe\\ordner");
	shareUser = line(p, "&Benutzer:", "");
	sharePw = line(p, "&Kennwort:", "", true);
	text(p, "Benutzer in der Form DOMÄNE\\name oder name. Das Kennwort liegt auf dem Server und ist\nnur für root lesbar.");
	p = page();
	host = line(p, "&Server:", "");
	hostDir = line(p, "&Ordner:", "/srv/sicherung");
	hostUser = line(p, "&Benutzer:", "");
	pub = line(p, "Öffentlicher Schlüssel:", "");
	pub->setEditable(false);
	text(p, "Tragen Sie den öffentlichen Schlüssel beim Benutzer auf dem Zielserver in\n.ssh/authorized_keys ein. Anderer Anschluss: server:2222.");
	p = page();
	url = line(p, "&Adresse mit Bucket:", "https://");
	access = line(p, "&Zugriffsschlüssel:", "");
	secret = line(p, "&Geheimer Schlüssel:", "", true);
	text(p, "Zum Beispiel https://s3.example.com/sicherung/server1");
	type->setTarget(d.on([&] {
		sw->setCurrent(type->getCurrentItem());
		if (type->getCurrentItem() == 2 && pub->getText().empty() && call(&d, { "sshkey" }, "", out, "Der Schlüssel konnte nicht erzeugt werden.")) pub->setText(fx(out).trim());
	}));
	FXVerticalFrame* g = group(&d, "Bezeichnung und vorhandene Sicherungen");
	name = line(g, "&Name:", "");
	key = line(g, "Vorhandener Schl&üssel:", "");
	text(g, "Den Schlüssel nur eingeben, wenn dort schon Sicherungen liegen, etwa die eines\nausgefallenen Servers.");
	d.focus(folder);
	return d.execute(PLACEMENT_OWNER) ? result : "";
}

// Auswahl des Mediums mit "Neu..."
struct MediumBox {
	FXListBox* box = NULL;
	std::vector<std::string> ids;
	void fill(const State& st, const std::string& select) {
		box->clearItems();
		ids.clear();
		for (auto& m : st.media) { ids.push_back(m.id); box->appendItem(fx(m.name + (m.name == m.location ? "" : "  (" + m.location + ")")), ico.medium); if (m.id == select) box->setCurrentItem(box->getNumItems() - 1); }
		if (ids.empty()) box->appendItem("(kein Sicherungsmedium eingerichtet)");
		box->setNumVisible(std::min(10, std::max(1, box->getNumItems())));
	}
	std::string id() const { return ids.empty() ? "" : ids[box->getCurrentItem()]; }
};

// ---------------------------------------------------------------------
// Felder eines Zeitplans
// ---------------------------------------------------------------------
struct ScheduleFields {
	FXCheckButton* day[7];
	FXTextField* at;
	FXSpinner *daily, *weekly, *monthly;
	ScheduleFields(FXComposite* p, const Job& j) {
		static const char* const D[] = { "&Montag", "&Dienstag", "M&ittwoch", "D&onnerstag", "&Freitag", "&Samstag", "Sonn&tag" };
		FXVerticalFrame* g = group(p, "Zeitplan");
		FXMatrix* m = new FXMatrix(g, 4, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 14,2);
		for (int i = 0; i < 7; i++) { day[i] = new FXCheckButton(m, D[i]); day[i]->setCheck(j.on(i)); }
		FXHorizontalFrame* r = row(g);
		label(r, "&Uhrzeit:");
		at = field(r, FXStringFormat("%02d:%02d", j.hour, j.minute).text(), 6);
		label(r, "War der Server aus, wird die Sicherung nachgeholt.");
		g = group(p, "Aufbewahren");
		r = row(g);
		auto spin = [&](const char* t, int v) { FXSpinner* s = new FXSpinner(r, 3, NULL, 0, SPIN_NORMAL | FIELD | LAYOUT_CENTER_Y); s->setRange(0, 999); s->setValue(v); label(r, t); return s; };
		daily = spin("Tage", j.daily); weekly = spin("Wochen", j.weekly); monthly = spin("Monate", j.monthly);
		text(g, "Je Tag, Woche und Monat bleibt die letzte Sicherung, Ältere werden gelöscht.\nAlle drei auf 0: nichts löschen.");
	}
	bool get(Dlg* d, Job& j) {
		j.days = 0;
		for (int i = 0; i < 7; i++) if (day[i]->getCheck()) j.days |= 1 << i;
		int h, m;
		char rest;
		if (sscanf(at->getText().text(), "%d:%d%c", &h, &m, &rest) != 2 || h < 0 || h > 23 || m < 0 || m > 59) return d->fail("Geben Sie die Uhrzeit in der Form 21:30 ein.");
		j.hour = h; j.minute = m;
		j.daily = daily->getValue(); j.weekly = weekly->getValue(); j.monthly = monthly->getValue();
		return true;
	}
};

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class BackupWindow : public FXMainWindow {
	FXDECLARE(BackupWindow)
	State st;
	FXTabBook* tabs;
	Picker *pick, *rpick;
	MediumBox medium, rmedium;
	mmc::List *snaps, *jobs;
	std::vector<Snapshot> snapshots;
	std::string snapMedium;                             // zu welchem Medium die Liste gehört
	int shownSnap = -1;
	FXListBox *target, *how;
	FXTextField* targetDir;
	Calendar* cal;
	FXLabel *status, *monthName;
	std::vector<std::unique_ptr<Act> > acts;
	Act* on(std::function<void()> f, FXuint type = SEL_COMMAND) { acts.emplace_back(new Act(f, type)); return acts.back().get(); }
	FXButton* btn(FXComposite* p, const char* t, std::function<void()> f, FXuint opts = 0) { return new FXButton(p, t, NULL, on(f), 0, BUTTON | opts, 0,0,0,0, 12,12,3,3); }
	void cmd(FXMenuPane* m, const char* t, std::function<void()> f) { new FXMenuCommand(m, t, NULL, on(f), 0); }
protected:
	BackupWindow() {}
public:
	enum { TAB_WELCOME, TAB_BACKUP, TAB_RESTORE, TAB_JOBS };
	BackupWindow(FXApp* a);
	virtual void create();
	void start(const std::string& arg);
private:
	bool allowed() { if (!g_haveRoot) error(this, MBOX_OK, TITLE.text(), "Ohne Root-Rechte ist keine Sicherung möglich."); return g_haveRoot; }
	bool ready();                                       // restic da, Rechte da
	void reload();
	void showJobs();
	void welcome(FXComposite* p);
	void newMedium(MediumBox& box);
	void mediaDialog();
	void reports();
	void options();
	void backupNow();
	void backupWizard(const std::vector<std::string>& items, int weekday = -1);
	void restoreWizard();
	void adRestoreWizard();
	void asrWizard();
	void jobProps(int i);
	void jobDelete(int i);
	bool saveJobs(FXWindow* w, const State& n);
	bool runOnce(FXWindow* w, const Job& j);
	void progress(const FXString& title);
	bool snapsStale = true;                             // erst lesen, wenn das Register offen ist
	bool loadSnapshots(const std::string& id, std::vector<Snapshot>& v);
	void fillSnapshots(mmc::List* l, const std::vector<Snapshot>& v);
	void fillSnapshot(Picker* p, const std::string& id, const Snapshot& s);
	void showSnapshots();
	bool startRestore(FXWindow* w, const std::string& id, const std::string& snap, const std::vector<std::string>& paths, const std::string& dir, int mode);
	static mmc::List* snapList(FXComposite* p, FXint h);
	static FXListBox* howBox(FXComposite* p) {
		FXListBox* b = new FXListBox(p, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
		for (const char* t : { "Vorhandene Dateien nicht ersetzen (empfohlen)", "Nur ersetzen, wenn die vorhandene Datei älter ist", "Vorhandene Dateien immer ersetzen" }) b->appendItem(t);
		b->setNumVisible(3);
		return b;
	}
};
FXIMPLEMENT(BackupWindow, FXMainWindow, NULL, 0)

BackupWindow::BackupWindow(FXApp* a) : FXMainWindow(a, TITLE, NULL, NULL, DECOR_ALL, 0,0, 760,560) {
	setMiniIcon(ico.root);
	setIcon(new FXGIFIcon(a, resico_ntbackup_32));
	setTitle(remote::active() ? fx(TITLE.text() + std::string(" - ") + remote::name()) : TITLE);
	FXMenuBar* bar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	FXMenuPane* m = new FXMenuPane(this);
	new FXMenuTitle(bar, "&Auftrag", NULL, m);
	cmd(m, "&Neu", [this] { pick->sel.clear(); pick->refresh(); tabs->setCurrent(TAB_BACKUP, true); });
	cmd(m, "&Starten...", [this] { tabs->setCurrent(TAB_BACKUP, true); backupNow(); });
	new FXMenuSeparator(m);
	cmd(m, "&Verbindung mit anderem Computer herstellen...", [this] { remote::switchComputer(this); });
	new FXMenuSeparator(m);
	cmd(m, "&Beenden\tAlt+F4", [this] { close(true); });
	m = new FXMenuPane(this);
	new FXMenuTitle(bar, "A&nsicht", NULL, m);
	cmd(m, "A&ktualisieren\tF5", [this] { reload(); });
	m = new FXMenuPane(this);
	new FXMenuTitle(bar, "E&xtras", NULL, m);
	cmd(m, "&Sicherungs-Assistent...", [this] { backupWizard({}); });
	cmd(m, "&Wiederherstellungs-Assistent...", [this] { restoreWizard(); });
	cmd(m, "Active Directory wiederherstellen...", [this] { adRestoreWizard(); });
	cmd(m, "&Assistent für die automatische Systemwiederherstellung...", [this] { asrWizard(); });
	new FXMenuSeparator(m);
	cmd(m, "Sicherungs&medien...", [this] { mediaDialog(); });
	cmd(m, "&Bericht...", [this] { reports(); });
	cmd(m, "&Laufender Vorgang...", [this] { progress("Status"); reload(); });
	cmd(m, "&Optionen...", [this] { options(); });
	m = new FXMenuPane(this);
	new FXMenuTitle(bar, "&?", NULL, m);
	cmd(m, "&Info", [this] { information(this, MBOX_OK, "Info", "Sicherung\n\nNachbau des Sicherungsprogramms aus Windows 2000 und Server 2003 für ice2k.\nDie Daten sichert restic, das Startabbild für die Systemwiederherstellung\nerstellt Relax-and-Recover."); });
	new FXToolTip(getApp());
	status = new FXLabel(this, " ", NULL, FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);
	tabs = new FXTabBook(this, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 6,6,6,6);
	tabs->setTarget(on([this] { if (tabs->getCurrent() == TAB_RESTORE && snapsStale) showSnapshots(); }));
	auto page = [&](const char* t) { new FXTabItem(tabs, t, NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,2,2); return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6); };

	welcome(page("Willkommen"));

	FXVerticalFrame* p = page("Sichern");
	text(p, "Aktivieren Sie die Kontrollkästchen der Laufwerke, Ordner und Dateien, die Sie sichern möchten.");
	pick = new Picker(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 270);
	FXHorizontalFrame* r = row(p);
	label(r, "Sicherungs&medium:");
	medium.box = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	btn(r, "&Hinzufügen...", [this] { newMedium(medium); });
	btn(r, "Sicherung &starten", [this] { backupNow(); });

	p = page("Medien wiederherstellen und verwalten");
	r = row(p);
	label(r, "Sicherungs&medium:");
	rmedium.box = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	rmedium.box->setTarget(on([this] { showSnapshots(); }));
	btn(r, "&Hinzufügen...", [this] { newMedium(rmedium); });
	btn(r, "Sicherung &löschen", [this] {
		const int i = snaps->currentRow();
		if (i < 0 || !allowed()) return;
		if (question(this, MBOX_YES_NO, TITLE.text(), "Möchten Sie die Sicherung vom %s endgültig löschen?\n\nAndere Sicherungen auf dem Medium bleiben vollständig.", when(snapshots[i].time).c_str()) != MBOX_CLICKED_YES) return;
		std::string out;
		if (call(this, { "delete", snapMedium, snapshots[i].id }, "", out, "Die Sicherung konnte nicht gelöscht werden.")) showSnapshots();
	});
	snaps = snapList(p, 110);
	snaps->setTarget(new PickAct([this] {
		const int i = snaps->currentRow();
		if (i < 0 || i == shownSnap) return;
		shownSnap = i;
		fillSnapshot(rpick, snapMedium, snapshots[i]);
	}));
	text(p, "Aktivieren Sie die Kontrollkästchen der Ordner und Dateien, die Sie wiederherstellen möchten.");
	rpick = new Picker(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 270);
	r = row(p);
	label(r, "Dateien wiederherstellen &in:", 150);
	target = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
	target->appendItem("Ursprünglicher Bereich");
	target->appendItem("Alternativer Bereich");
	target->setNumVisible(2);
	targetDir = field(r, "/srv/wiederhergestellt");
	targetDir->disable();
	target->setTarget(on([this] { setOn(targetDir, target->getCurrentItem() == 1); }));
	r = row(p);
	label(r, "V&orhandene Dateien:", 150);
	how = howBox(r);
	btn(r, "&Wiederherstellung starten", [this] {
		const int i = snaps->currentRow();
		if (i < 0) { error(this, MBOX_OK, TITLE.text(), "Wählen Sie zuerst eine Sicherung aus."); return; }
		std::vector<std::string> paths;
		if (rpick->resolve(paths)) startRestore(this, snapMedium, snapshots[i].id, paths, target->getCurrentItem() ? trimmed(targetDir->getText()) : "-", how->getCurrentItem());
	}, LAYOUT_RIGHT);

	p = page("Aufträge planen");
	r = row(p);
	btn(r, "<", [this] { cal->shift(-1); showJobs(); });
	monthName = new FXLabel(r, " ", NULL, LAYOUT_CENTER_Y | LAYOUT_FIX_WIDTH | JUSTIFY_CENTER_X, 0,0,130,0);
	btn(r, ">", [this] { cal->shift(1); showJobs(); });
	btn(r, "&Heute", [this] { cal->year = 0; showJobs(); });
	cal = new Calendar(p, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	cal->st = &st;
	cal->chosen = [this](int j) { jobs->selectRow(j); jobProps(j); };
	cal->dayClicked = [this](int d) { backupWizard({}, d); };
	jobs = listBox(p, 110, { { "Auftrag", 130 }, { "Zeitplan", 110 }, { "Nächste Ausführung", 115 }, { "Letztes Ergebnis", 165 }, { "Zuletzt erfolgreich", 115 } });
	jobs->setTarget(on([this] { jobProps(jobs->currentRow()); }, SEL_DOUBLECLICKED));
	r = row(p, LAYOUT_RIGHT);
	btn(r, "Auftrag &hinzufügen...", [this] { backupWizard({}); });
	btn(r, "&Eigenschaften...", [this] { jobProps(jobs->currentRow()); });
	btn(r, "&Jetzt ausführen", [this] {
		const int i = jobs->currentRow();
		std::string out;
		if (i >= 0 && ready() && call(this, { "start", st.jobs[i].id }, "", out, "Der Auftrag konnte nicht gestartet werden.")) { progress("Sicherungsvorgang"); reload(); }
	});
	btn(r, "&Löschen", [this] { jobDelete(jobs->currentRow()); });
}

mmc::List* BackupWindow::snapList(FXComposite* p, FXint h) { return listBox(p, h, { { "Gesichert am", 125 }, { "Auftrag", 140 }, { "Computer", 90 }, { "Größe", 75 }, { "Inhalt", 260 } }); }

void BackupWindow::welcome(FXComposite* p) {
	const FXColor WHITE = FXRGB(255, 255, 255);
	p->setBackColor(WHITE);
	auto white = [&](FXComposite* c, const FXString& t, FXFont* f = NULL) { FXLabel* l = new FXLabel(c, t, NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,1,1); l->setBackColor(WHITE); if (f) l->setFont(f); return l; };
	white(p, "Willkommen bei der Sicherung", boldFont());
	white(p, "Mit diesem Programm sichern Sie Dateien, Einstellungen und das ganze System und stellen sie im Notfall wieder her.");
	auto item = [&](FXIcon* i, const char* t, const char* d, std::function<void()> f) {
		FXHorizontalFrame* r = new FXHorizontalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 6,0,14,0, 14,0);
		r->setBackColor(WHITE);
		new FXButton(r, "", i, on(f), 0, BUTTON | LAYOUT_CENTER_Y, 0,0,0,0, 8,8,8,8);
		FXVerticalFrame* v = new FXVerticalFrame(r, LAYOUT_CENTER_Y, 0,0,0,0, 0,0,0,0, 0,2);
		v->setBackColor(WHITE);
		white(v, t, boldFont());
		white(v, d);
	};
	item(ico.save, "Sicherungs-Assistent", "Hilft Ihnen, Dateien und Einstellungen zu sichern, jetzt oder nach einem Zeitplan.", [this] { backupWizard({}); });
	item(ico.restore, "Wiederherstellungs-Assistent", "Holt gesicherte Dateien an ihren alten Platz oder in einen anderen Ordner zurück.", [this] { restoreWizard(); });
	item(ico.restore, "Active Directory wiederherstellen", "Stellt einen nativen Samba-Domänenbackup auf einem isolierten Wiederherstellungsserver wieder her.", [this] { adRestoreWizard(); });
	item(ico.asr, "Assistent für die automatische Systemwiederherstellung", "Sichert das ganze System und erstellt ein Startabbild, mit dem Sie den Server auf einer\nleeren Festplatte wieder aufbauen.", [this] { asrWizard(); });
}

void BackupWindow::create() {
	FXMainWindow::create();
	show(PLACEMENT_SCREEN);
	reload();
	if (g_haveRoot) fillLocal(pick, st);
}

void BackupWindow::start(const std::string& arg) { if (arg == "asr") asrWizard(); else if (arg == "backup") backupWizard({}); }

bool BackupWindow::ready() {
	if (!allowed()) return false;
	if (!st.restic) { error(this, MBOX_OK, TITLE.text(), "Auf dem Server fehlt das Programm restic, das die Daten sichert.\n\nInstallieren Sie es mit:\nsudo apt install restic"); return false; }
	return true;
}

void BackupWindow::reload() {
	std::string out;
	if (g_haveRoot && call(this, { "state" }, "", out, "Die Einstellungen konnten nicht gelesen werden.")) st = parseState(out);
	medium.fill(st, medium.id());
	rmedium.fill(st, rmedium.id());
	showJobs();
	std::string s = st.media.empty() ? "Noch kein Sicherungsmedium eingerichtet." : "Bereit.";
	if (st.busy) s = "Ein Vorgang läuft. \"Extras\", \"Laufender Vorgang...\" zeigt ihn an.";
	else for (auto& j : st.jobs) { const auto r = st.last.find(j.id); if (r != st.last.end() && r->second.result == "fail") s = "Der Auftrag \"" + j.name + "\" ist zuletzt fehlgeschlagen: " + r->second.error; }
	status->setText(fx(" " + s));
}

void BackupWindow::showJobs() {
	static const char* const M[] = { "Januar", "Februar", "März", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober", "November", "Dezember" };
	const time_t now = time(NULL);
	if (cal->year <= 2000) { struct tm t; localtime_r(&now, &t); cal->year = t.tm_year + 1900; cal->month = t.tm_mon; }
	monthName->setText(FXString(M[cal->month]) + " " + FXStringVal(cal->year));
	cal->update();
	const int keep = jobs->currentRow();
	jobs->clearItems();
	for (auto& j : st.jobs) {
		const auto r = st.last.find(j.id);
		const Result l = r == st.last.end() ? Result() : r->second;
		const bool bad = l.result == "fail" || l.result == "warn";
		const std::string n = when(j.next(now));
		jobs->appendItem(fx(j.name + "\t" + j.schedule() + "\t" + (n.empty() ? "-" : n) + "\t" + l.text() + "\t" + (l.good ? when(l.good) : "-")), bad ? ico.jobBad : ico.job, bad ? ico.jobBad : ico.job);
	}
	if (keep >= 0 && keep < (int)st.jobs.size()) jobs->selectRow(keep);
}

void BackupWindow::newMedium(MediumBox& box) {
	if (!ready()) return;
	const std::string id = addMedium(this);
	if (id.empty()) return;
	reload();
	box.fill(st, id);
	if (&box == &rmedium) showSnapshots();
}

void BackupWindow::mediaDialog() {
	if (!ready()) return;
	Dlg d(this, "Sicherungsmedien");
	FXHorizontalFrame* b = d.buttons();
	d.button(b, "Schließen", [&] { d.finish(true); }, BUTTON_DEFAULT);
	mmc::List* l = listBox(&d, 160, { { "Name", 150 }, { "Art", 110 }, { "Ort", 260 } });
	new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,530,1);
	auto fill = [&] { l->clearItems(); for (auto& m : st.media) l->appendItem(fx(m.name + "\t" + m.typeText() + "\t" + m.location), ico.medium, ico.medium); };
	fill();
	std::string out;
	FXHorizontalFrame* r = row(&d);
	d.button(r, "&Hinzufügen...", [&] { if (!addMedium(&d).empty()) { reload(); fill(); } });
	d.button(r, "&Schlüssel anzeigen...", [&] { const int i = l->currentRow(); if (i >= 0 && call(&d, { "key", st.media[i].id }, "", out, "Der Schlüssel konnte nicht gelesen werden.")) showKey(&d, st.media[i].name, fx(out).trim().text(), false); });
	d.button(r, "&Entfernen", [&] {
		const int i = l->currentRow();
		if (i < 0 || question(&d, MBOX_YES_NO, TITLE.text(), "Möchten Sie \"%s\" nicht mehr verwenden?\n\nDie Sicherungen darauf bleiben erhalten. Um sie später wieder zu lesen, brauchen Sie den Schlüssel des Mediums. Er wird hier gelöscht.", st.media[i].name.c_str()) != MBOX_CLICKED_YES) return;
		if (call(&d, { "forget-medium", st.media[i].id }, "", out, "Das Medium konnte nicht entfernt werden.")) { reload(); fill(); }
	});
	d.execute(PLACEMENT_OWNER);
	showSnapshots();
}

void BackupWindow::reports() {
	reload();
	Dlg d(this, "Sicherungsberichte");
	mmc::List* l;
	auto open = [&] { if (l->currentRow() >= 0) showReport(&d, st.reports[l->currentRow()]); };
	FXHorizontalFrame* b = d.buttons();
	d.button(b, "&Anzeigen", open, BUTTON_DEFAULT);
	d.button(b, "Schließen", [&] { d.finish(true); });
	text(&d, "Wählen Sie den Bericht aus, den Sie anzeigen möchten.");
	l = listBox(&d, 220, { { "Datum", 130 }, { "Auftrag", 280 } });
	new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,430,1);
	l->setTarget(d.on(open, SEL_DOUBLECLICKED));
	for (auto& r : st.reports) {
		const std::string f = r.substr(r.rfind('/') + 1);     // 2026-12-28_21-00-00_Name.log
		if (f.size() > 24) l->appendItem(fx(f.substr(8, 2) + "." + f.substr(5, 2) + "." + f.substr(0, 4) + " " + f.substr(11, 2) + ":" + f.substr(14, 2) + "\t" + f.substr(20, f.size() - 24)), ico.snap, ico.snap);
	}
	d.execute(PLACEMENT_OWNER);
}

void BackupWindow::options() {
	if (!allowed()) return;
	Dlg d(this, "Optionen");
	FXTextField *mail, *from, *server;
	d.okCancel([&] {
		State n = st;
		n.options["mail"] = trimmed(mail->getText()); n.options["from"] = trimmed(from->getText()); n.options["server"] = trimmed(server->getText());
		for (const char* k : { "mail", "from" }) if (!n.options[k].empty() && n.options[k].find('@') == std::string::npos) return d.fail("\"" + n.options[k] + "\" ist keine E-Mail-Adresse.");
		return saveJobs(&d, n);
	});
	FXVerticalFrame* g = group(&d, "Bei Fehlern benachrichtigen");
	auto line = [&](const char* t, const char* k) { FXHorizontalFrame* r = row(g); label(r, t, 130); return field(r, st.options[k], 34); };
	mail = line("&E-Mail an:", "mail");
	from = line("&Absenderadresse:", "from");
	server = line("&SMTP-Server:", "server");
	text(g, "SMTP-Server leer: über den Mailserver dieses Computers (sendmail).\nIm Ereignisprotokoll steht das Ergebnis jeder Sicherung in jedem Fall.");
	d.focus(mail);
	d.execute(PLACEMENT_OWNER);
}

bool BackupWindow::saveJobs(FXWindow* w, const State& n) {
	std::string out;
	if (!call(w, { "apply" }, n.format(), out, "Die Einstellungen konnten nicht gespeichert werden.")) return false;
	reload();
	return true;
}

void BackupWindow::progress(const FXString& title) { ProgressDlg(this, title).execute(PLACEMENT_OWNER); }

bool BackupWindow::runOnce(FXWindow* w, const Job& j) {
	Job x = j;
	x.id = "einmalig"; x.days = 0;
	std::string out;
	return call(w, { "startonce" }, x.line(), out, "Die Sicherung konnte nicht gestartet werden.");
}

// Schaltfläche "Sicherung starten"
void BackupWindow::backupNow() {
	if (!ready()) return;
	if (pick->sel.empty()) { error(this, MBOX_OK, TITLE.text(), "Aktivieren Sie zuerst die Kontrollkästchen der Ordner und Dateien, die gesichert werden sollen."); return; }
	if (medium.id().empty()) { newMedium(medium); if (medium.id().empty()) return; }
	Dlg d(this, "Informationen über Sicherungsauftrag");
	Job j;
	j.items = pick->sel.items();
	j.medium = medium.id();
	FXTextField* name;
	FXCheckButton *shadow, *verify;
	int go = 0;
	auto take = [&] {
		j.name = trimmed(name->getText());
		if (!d.fail(badName(j.name))) return false;
		j.shadow = shadow->getCheck(); j.verify = verify->getCheck();
		return true;
	};
	FXHorizontalFrame* b = d.buttons();
	d.button(b, "Sicherung &starten", [&] { if (take() && runOnce(&d, j)) { go = 1; d.finish(true); } }, BUTTON_DEFAULT);
	d.button(b, "&Zeitplan...", [&] { go = 2; d.finish(true); });
	d.button(b, "Abbrechen", [&] { d.finish(false); });
	text(&d, "&Beschreibung:");
	name = field(&d, "Sicherung am " + when(time(NULL)), 50);
	shadow = new FXCheckButton(&d, "Volumes&chattenkopie verwenden (sichert auch geöffnete Dateien)");
	shadow->setCheck(true);
	verify = new FXCheckButton(&d, "Daten nach der Sicherung &überprüfen");
	text(&d, "Einmalige Sicherungen bleiben auf dem Medium, bis Sie sie löschen.");
	d.focus(name);
	d.execute(PLACEMENT_OWNER);
	if (go == 1) { progress("Sicherungsvorgang"); reload(); showSnapshots(); }
	if (go == 2) backupWizard(j.items);
}

void BackupWindow::backupWizard(const std::vector<std::string>& items, int weekday) {
	if (!ready()) return;
	Wizard w(this, "Sicherungs-Assistent", resico_bk_wizard, resico_bk_head);
	w.pending = true;
	Job j;
	j.days = weekday >= 0 ? 1 << weekday : 31;
	std::vector<FXRadioButton*> what, start;
	FXLabel* sum;
	Picker* p;
	MediumBox box;
	FXTextField* name;
	FXCheckButton *shadow, *verify;
	std::unique_ptr<ScheduleFields> plan;
	FXVerticalFrame* planFrame;
	bool filled = false;
	auto when_ = [&] { return start[1]->getCheck() != 0; };

	w.outer("Willkommen", "Dieser Assistent hilft Ihnen, Dateien und Einstellungen\ndieses Computers zu sichern.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");
	FXVerticalFrame* f = w.inner("Zu sichernde Daten", "Wählen Sie aus, was gesichert werden soll.");
	for (const char* t : { "&Alles auf diesem Computer sichern", "Ausgewählte &Dateien und Laufwerke sichern", "Nur die &Systemstatusdaten sichern" }) what.push_back(new FXRadioButton(f, t));
	what[items.empty() ? 0 : 1]->setCheck(true);
	w.radios(what);
	text(f, "\nDer Systemstatus umfasst die Konfiguration in /etc, das Active Directory, Datenbanken,\nDHCP und DNS und die Liste der installierten Pakete.");
	f = w.inner("Zu sichernde Elemente", "Aktivieren Sie die Kontrollkästchen der gewünschten Elemente.");
	p = new Picker(f, LAYOUT_FILL_X | LAYOUT_FILL_Y, 200);
	p->sel.load(items);
	w.entering([&] {
		setOn(p, what[1]->getCheck());
		if (!filled && what[1]->getCheck()) { filled = true; fillLocal(p, st); }
	});
	w.leave([&] {
		j.items = what[0]->getCheck() ? std::vector<std::string>{ "/", "@system" } : what[2]->getCheck() ? std::vector<std::string>{ "@system" } : p->sel.items();
		return !what[1]->getCheck() || !p->sel.empty() || w.fail("Aktivieren Sie mindestens ein Kontrollkästchen.");
	});
	f = w.inner("Speicherort der Sicherung", "Wohin sollen die Daten gesichert werden?");
	text(f, "&Sicherungsmedium:");
	box.box = new FXListBox(f, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	box.fill(st, medium.id());
	w.button(row(f, LAYOUT_RIGHT), "&Hinzufügen...", [&] { const std::string id = addMedium(&w); if (!id.empty()) { reload(); box.fill(st, id); } });
	w.leave([&] { j.medium = box.id(); return !j.medium.empty() || w.fail("Richten Sie zuerst ein Sicherungsmedium ein."); });
	f = w.inner("Name und Optionen", "Geben Sie der Sicherung einen Namen, an dem Sie sie wiedererkennen.");
	text(f, "&Name:");
	name = field(f, what[0]->getCheck() ? "Tägliche Sicherung" : "Sicherung");
	new FXFrame(f, LAYOUT_FIX_HEIGHT, 0,0,0,8);
	shadow = new FXCheckButton(f, "Volumes&chattenkopie verwenden (sichert auch geöffnete Dateien)");
	shadow->setCheck(true);
	text(f, "      Möglich auf btrfs und LVM mit Thin-Pool, sonst wird ohne gesichert.");
	verify = new FXCheckButton(f, "Daten nach der Sicherung ü&berprüfen");
	w.leave([&] { j.name = trimmed(name->getText()); j.shadow = shadow->getCheck(); j.verify = verify->getCheck(); return w.fail(badName(j.name)); }, name);
	f = w.inner("Zeitpunkt der Sicherung", "Die Sicherung kann jetzt oder regelmäßig ausgeführt werden.");
	FXHorizontalFrame* r = row(f);
	start.push_back(new FXRadioButton(r, "&Jetzt, einmalig"));
	start.push_back(new FXRadioButton(r, "&Regelmäßig nach Zeitplan"));
	planFrame = new FXVerticalFrame(f, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,2);
	plan.reset(new ScheduleFields(planFrame, j));
	start[1]->setCheck(true);
	w.radios(start, [&] { setOn(planFrame, when_()); });
	w.leave([&] {
		if (!when_()) return true;
		return plan->get(&w, j) && (j.days || w.fail("Wählen Sie mindestens einen Wochentag aus."));
	});
	f = w.outer("Fertigstellen des Assistenten", "Sie haben folgende Einstellungen gewählt:");
	sum = text(f, " ");
	sum->setBackColor(FXRGB(255, 255, 255));
	w.entering([&] {
		const Medium* m = st.medium(j.medium);
		std::string t = itemsText(j.items);
		for (size_t c = 46; c < t.size(); c += 47) { size_t s = t.rfind(' ', c); if (s == std::string::npos || s < c - 40) s = c; while (s < t.size() && (t[s] & 0xC0) == 0x80) s++; t.insert(s, "\n"); c = s; }
		sum->setText(fx("Name: " + j.name + "\nMedium: " + (m ? m->name : "") + "\nZeitpunkt: " + (when_() ? j.schedule() : "Jetzt") + (when_() ? "\nAufbewahren: " + j.keepText() : "") + "\n\nInhalt:\n" + t));
	});
	if (!w.execute(PLACEMENT_OWNER)) return;
	if (when_()) {
		State n = st;
		j.id = newId();
		n.jobs.push_back(j);
		if (saveJobs(this, n)) { tabs->setCurrent(TAB_JOBS, true); jobs->selectRow((int)st.jobs.size() - 1); }
	} else if (runOnce(this, j)) { progress("Sicherungsvorgang"); reload(); showSnapshots(); }
}

void BackupWindow::jobProps(int i) {
	if (i < 0 || !allowed()) return;
	Job j = st.jobs[i];
	Dlg d(this, "Eigenschaften von " + fx(j.name));
	FXTextField* name;
	MediumBox box;
	FXCheckButton *shadow, *verify;
	std::unique_ptr<ScheduleFields> plan;
	Selection sel;
	sel.load(j.items);
	FXLabel* what;
	d.okCancel([&] {
		j.name = trimmed(name->getText());
		if (!d.fail(badName(j.name)) || !plan->get(&d, j)) return false;
		j.medium = box.id(); j.shadow = shadow->getCheck(); j.verify = verify->getCheck(); j.items = sel.items();
		State n = st;
		n.jobs[i] = j;
		return saveJobs(&d, n);
	});
	FXHorizontalFrame* r = row(&d);
	label(r, "&Name:", 80);
	name = field(r, j.name);
	r = row(&d);
	label(r, "M&edium:", 80);
	box.box = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	box.fill(st, j.medium);
	r = row(&d);
	label(r, "Inhalt:", 80);
	what = new FXLabel(r, fx(itemsText(j.items)), NULL, FRAME_SUNKEN | JUSTIFY_LEFT | LAYOUT_FIX_WIDTH | LAYOUT_CENTER_Y, 0,0,300,0, 4,4,2,2);
	d.button(r, "Ä&ndern...", [&] {
		Dlg x(&d, "Zu sichernde Elemente");
		Picker* p;
		x.okCancel([&] { if (p->sel.empty()) return x.fail("Aktivieren Sie mindestens ein Kontrollkästchen."); sel = p->sel; what->setText(fx(itemsText(sel.items()))); return true; });
		p = new Picker(&x, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 230);
		p->resize(620, 340);
		p->setWidth(620); p->setHeight(340);
		p->sel = sel;
		x.create();
		fillLocal(p, st);
		x.execute(PLACEMENT_OWNER);
	});
	plan.reset(new ScheduleFields(&d, j));
	shadow = new FXCheckButton(&d, "Volumes&chattenkopie verwenden");
	shadow->setCheck(j.shadow);
	verify = new FXCheckButton(&d, "Daten nach der Sicherung ü&berprüfen");
	verify->setCheck(j.verify);
	const auto l = st.last.find(j.id);
	if (l != st.last.end()) {
		FXVerticalFrame* g = group(&d, "Letzte Ausführung");
		text(g, fx(when(l->second.start) + ": " + l->second.text() + "\n" + std::to_string(l->second.files) + " Dateien, " + sizeText(l->second.bytes) + ", davon neu auf dem Medium " + sizeText(l->second.added)));
		d.button(row(g, LAYOUT_RIGHT), "&Bericht...", [&] { showReport(&d, l->second.report); });
	}
	d.focus(name);
	d.execute(PLACEMENT_OWNER);
}

void BackupWindow::jobDelete(int i) {
	if (i < 0 || !allowed()) return;
	if (question(this, MBOX_YES_NO, TITLE.text(), "Möchten Sie den Auftrag \"%s\" wirklich löschen?\n\nBereits vorhandene Sicherungen bleiben auf dem Medium.", st.jobs[i].name.c_str()) != MBOX_CLICKED_YES) return;
	State n = st;
	n.jobs.erase(n.jobs.begin() + i);
	saveJobs(this, n);
}

// ---------------------------------------------------------------------
// Wiederherstellen
// ---------------------------------------------------------------------
bool BackupWindow::loadSnapshots(const std::string& id, std::vector<Snapshot>& v) {
	v.clear();
	std::string out;
	if (id.empty() || !call(this, { "snapshots", id }, "", out, "Das Sicherungsmedium kann nicht gelesen werden.")) return false;
	v = parseSnapshots(out);
	return true;
}
void BackupWindow::fillSnapshots(mmc::List* l, const std::vector<Snapshot>& v) {
	l->clearItems();
	for (auto& s : v) l->appendItem(fx(when(s.time) + "\t" + s.name + (s.asr ? " (ASR)" : "") + "\t" + s.host + "\t" + (s.size < 0 ? "" : sizeText(s.size)) + "\t" + joined(s.paths, ", ")), ico.snap, ico.snap);
}
void BackupWindow::fillSnapshot(Picker* p, const std::string& id, const Snapshot& s) {
	p->clear();
	p->sel.clear();
	const std::string snap = s.id;
	p->load = [p, id, snap](const std::string& path, std::vector<Entry>& v) {
		std::string out;
		if (!call(p, { "browse", id, snap, path }, "", out, "Der Inhalt der Sicherung kann nicht gelesen werden.")) return false;
		v = parseEntries(out);
		return true;
	};
	p->open(p->add(NULL, fx(s.host + " (/)"), "/", Icons::DRIVE));
}
void BackupWindow::showSnapshots() {
	snapsStale = tabs->getCurrent() != TAB_RESTORE;
	if (snapsStale) return;
	snapMedium = rmedium.id();
	shownSnap = -1;
	rpick->clear();
	rpick->sel.clear();
	loadSnapshots(snapMedium, snapshots);
	fillSnapshots(snaps, snapshots);
}

bool BackupWindow::startRestore(FXWindow* w, const std::string& id, const std::string& snap, const std::vector<std::string>& paths, const std::string& dir, int mode) {
	if (!ready()) return false;
	if (paths.empty()) { error(w, MBOX_OK, TITLE.text(), "Aktivieren Sie zuerst die Kontrollkästchen der Ordner und Dateien, die wiederhergestellt werden sollen."); return false; }
	if (mode < 2 && !st.overwrite) { error(w, MBOX_OK, TITLE.text(), "Die restic-Version auf dem Server kann vorhandene Dateien nicht auslassen (ab 0.17).\n\nWählen Sie \"Vorhandene Dateien immer ersetzen\" und am besten einen leeren alternativen Ordner."); return false; }
	if (dir == "-" && question(w, MBOX_YES_NO, TITLE.text(), "Die ausgewählten Dateien werden am ursprünglichen Ort wiederhergestellt.\n\n%s\n\nMöchten Sie fortfahren?", mode == 2 ? "Vorhandene Dateien gleichen Namens werden durch den gesicherten Stand ERSETZT." : mode == 1 ? "Ältere vorhandene Dateien werden ersetzt." : "Vorhandene Dateien bleiben unverändert.") != MBOX_CLICKED_YES) return false;
	static const char* const H[] = { "never", "newer", "always" };
	std::string out;
	if (!call(w, { "startrestore", id, snap, dir, H[mode] }, joined(paths, "\n") + "\n", out, "Die Wiederherstellung konnte nicht gestartet werden.")) return false;
	progress("Wiederherstellungsvorgang");
	reload();
	return true;
}

void BackupWindow::restoreWizard() {
	if (!ready()) return;
	if (st.media.empty()) { newMedium(rmedium); if (st.media.empty()) return; }
	Wizard w(this, "Wiederherstellungs-Assistent", resico_bk_wizard, resico_bk_head);
	w.pending = true;
	MediumBox box;
	mmc::List* l;
	std::vector<Snapshot> v;
	std::string id;
	int shown = -1;
	Picker* p;
	std::vector<FXRadioButton*> where, mode;
	FXTextField* dir;
	w.outer("Willkommen", "Dieser Assistent holt gesicherte Dateien und Ordner\nzurück.\n\nKlicken Sie auf \"Weiter\", um den Vorgang fortzusetzen.");
	FXVerticalFrame* f = w.inner("Sicherung auswählen", "Von welchem Zeitpunkt möchten Sie Dateien zurückholen?");
	box.box = new FXListBox(f, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	box.fill(st, rmedium.id());
	l = snapList(f, 0);
	auto fill = [&] { id = box.id(); shown = -1; loadSnapshots(id, v); fillSnapshots(l, v); };
	box.box->setTarget(w.on(fill));
	w.entering([&] { if (id.empty()) fill(); });
	w.leave([&] { return l->currentRow() >= 0 || w.fail("Wählen Sie eine Sicherung aus."); });
	f = w.inner("Wiederherzustellende Elemente", "Aktivieren Sie die Kontrollkästchen der Ordner und Dateien.");
	p = new Picker(f, LAYOUT_FILL_X | LAYOUT_FILL_Y, 200);
	w.entering([&] { if (shown != l->currentRow()) { shown = l->currentRow(); fillSnapshot(p, id, v[shown]); } });
	std::vector<std::string> paths;
	w.leave([&] {
		if (p->sel.empty()) return w.fail("Aktivieren Sie mindestens ein Kontrollkästchen.");
		paths.clear();
		return p->resolve(paths);
	});
	f = w.inner("Ziel der Wiederherstellung", "Wohin sollen die Dateien?");
	where.push_back(new FXRadioButton(f, "&Ursprünglicher Bereich"));
	where.push_back(new FXRadioButton(f, "&Alternativer Bereich:"));
	where[1]->setCheck(true);
	dir = field(f, "/srv/wiederhergestellt");
	w.radios(where, [&] { setOn(dir, where[1]->getCheck()); });
	text(f, "Im alternativen Bereich entsteht darunter dieselbe Ordnerstruktur. So können Sie in Ruhe\nvergleichen, bevor Sie etwas ersetzen.");
	w.leave([&] { return where[0]->getCheck() || trimmed(dir->getText()).compare(0, 1, "/") == 0 || w.fail("Geben Sie den vollständigen Pfad eines Ordners an."); });
	f = w.inner("Vorhandene Dateien", "Was soll geschehen, wenn eine Datei am Ziel schon vorhanden ist?");
	for (const char* t : { "Vorhandene Dateien &nicht ersetzen (empfohlen)", "Nur ersetzen, wenn die vorhandene Datei &älter ist", "Vorhandene Dateien &immer ersetzen" }) mode.push_back(new FXRadioButton(f, t));
	mode[st.overwrite ? 0 : 2]->setCheck(true);
	w.radios(mode);
	w.outer("Fertigstellen des Assistenten", "Klicken Sie auf \"Fertig stellen\", um die Wiederherstellung\nzu starten.");
	if (w.execute(PLACEMENT_OWNER)) startRestore(this, id, v[shown].id, paths, where[0]->getCheck() ? "-" : trimmed(dir->getText()), mode[0]->getCheck() ? 0 : mode[1]->getCheck() ? 1 : 2);
}

void BackupWindow::adRestoreWizard() {
	if (!ready()) return;
	if (st.media.empty()) { newMedium(rmedium); if (st.media.empty()) return; }
	Wizard w(this, "Active Directory wiederherstellen", resico_bk_wizard, resico_bk_head);
	w.pending = true;
	MediumBox box;
	std::vector<Snapshot> v;
	std::vector<Entry> archives;
	std::string id, full, archive;
	w.outer("Active Directory wiederherstellen",
		"Dieser Assistent stellt eine ganze Samba-AD-Domäne aus dem nativen\n"
		"Systemstatus-Backup in einen neuen, geschützten Ordner wieder her.\n\n"
		"Nicht zum Wiederherstellen eines einzelnen DC in einer laufenden\n"
		"Domäne verwenden. Gesunden DC stattdessen neu replizieren.\n"
		"Kein laufender Domänencontroller wird verändert oder gestartet.");
	auto* f = w.inner("Sicherung auswählen", "Wählen Sie das Sicherungsmedium und den gewünschten Stand.");
	box.box = new FXListBox(f, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	box.fill(st, rmedium.id());
	auto* snapshotsList = snapList(f, 0);
	auto fill = [&] { id = box.id(); loadSnapshots(id, v); fillSnapshots(snapshotsList, v); };
	box.box->setTarget(w.on(fill));
	w.entering([&] { if (id.empty()) fill(); });
	w.leave([&] { int i = snapshotsList->currentRow(); return (i >= 0 && i < (int)v.size()) || w.fail("Wählen Sie eine Sicherung aus."); });
	f = w.inner("AD-Archiv auswählen", "Nur native Samba-AD-Archive aus dem Systemstatus werden angezeigt.");
	auto* archiveList = listBox(f, 185, {{"Archiv",420},{"Größe",100}});
	w.entering([&] {
		archives.clear(); archiveList->clearItems(); full.clear(); archive.clear();
		int i = snapshotsList->currentRow();
		std::string out;
		if (i < 0 || i >= (int)v.size() || !call(&w, {"ad-archives", id, v[i].id}, "", out, "AD-Archive konnten nicht gelesen werden.")) return;
		auto nl = out.find('\n');
		if (nl == std::string::npos) return;
		full = out.substr(0,nl);
		archives = parseEntries(out.substr(nl+1));
		for (auto& a : archives) archiveList->appendItem(fx(a.name + "\t" + sizeText(a.size)), ico.snap, ico.snap);
		if (archives.empty()) warning(&w, MBOX_OK, TITLE.text(), "Diese Sicherung enthält kein natives Samba-AD-Archiv. Wählen Sie eine Systemstatus-Sicherung eines Samba-DC.");
	});
	w.leave([&] {
		int i = archiveList->currentRow();
		if (full.size() != 64 || i < 0 || i >= (int)archives.size()) return w.fail("Wählen Sie ein AD-Archiv aus.");
		archive = archives[i].name;
		return true;
	});
	f = w.inner("Ziel-Domänencontroller", "Neuer DC-Name (nicht der Name eines alten DC) und geplante IPv4-Adresse.");
	text(f, fx("Zielserver: " + remote::hostname()));
	auto* r = row(f); label(r,"Neuer NetBIOS-Name:",160); auto* name = field(r,"",16);
	r = row(f); label(r,"IPv4-Adresse:",160); auto* address = field(r,"",16);
	text(f,"Der Assistent legt einen eindeutigen Ordner unter\n/var/lib/ice2k/backup/ad-recovery/ an.\n"
	       "Keine Registrierung als produktiver DC, kein Samba-Dienststart.");
	auto* isolated = new FXCheckButton(f,"Zielserver und Wiederherstellung sind vom produktiven AD isoliert.");
	w.leave([&] { return (!trimmed(name->getText()).empty() && !trimmed(address->getText()).empty() && isolated->getCheck()) ||
		w.fail("Name, Adresse und Bestätigung der Isolation sind erforderlich."); });
	w.outer("Fertigstellen des Assistenten",
		"Die Wiederherstellung erzeugt einen neuen DC im Zielordner.\n"
		"Alte DCs werden aus dem wiederhergestellten AD entfernt.\n"
		"Wenn ein gesunder DC der Domäne existiert, brechen Sie ab.\n\n"
		"Die endgültige Wiederinbetriebnahme erfolgt erst nach separater\n"
		"Prüfung im isolierten Testnetz.");
	if (!w.execute(PLACEMENT_OWNER)) return;
	if (question(this,MBOX_YES_NO,TITLE.text(),"Native AD-Wiederherstellung jetzt in einen neuen, isolierten Ordner starten? Kein Samba-Dienst wird gestartet.") != MBOX_CLICKED_YES) return;
	std::string out;
	if (call(this, {"startadrestore", id, full, archive, trimmed(name->getText()), trimmed(address->getText()), "ISOLATED"},
	         "", out, "Die AD-Wiederherstellung konnte nicht gestartet werden.")) {
		progress("Active Directory wiederherstellen");
		reload();
	}
}


// ---------------------------------------------------------------------
// Automatische Systemwiederherstellung
// ---------------------------------------------------------------------
void BackupWindow::asrWizard() {
	if (!ready()) return;
	if (!st.rear) { error(this, MBOX_OK, TITLE.text(), "Auf dem Server fehlt das Programm Relax-and-Recover, das das Startabbild erstellt.\n\nInstallieren Sie es mit:\nsudo apt install rear"); return; }
	Wizard w(this, "Assistent für die automatische Systemwiederherstellung", resico_bk_wizard, resico_bk_head);
	w.pending = true;
	MediumBox box;
	FXTextField* dir;
	w.outer("Willkommen", "Dieser Assistent sichert das ganze System und erstellt\nein Startabbild. Damit bauen Sie den Server auf einer\nleeren Festplatte wieder auf.\n\nSie brauchen:\n- ein Sicherungsmedium außerhalb der Systemfestplatte\n- einen USB-Stick oder eine CD für das Startabbild");
	FXVerticalFrame* f = w.inner("Speicherort der Sicherung", "Wohin soll das System gesichert werden?");
	text(f, "&Sicherungsmedium:");
	box.box = new FXListBox(f, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	box.fill(st, medium.id());
	w.button(row(f, LAYOUT_RIGHT), "&Hinzufügen...", [&] { const std::string id = addMedium(&w); if (!id.empty()) { reload(); box.fill(st, id); } });
	w.leave([&] { return !box.id().empty() || w.fail("Richten Sie zuerst ein Sicherungsmedium ein."); });
	f = w.inner("Startabbild", "Das Startabbild ersetzt die Diskette des Originals.");
	text(f, "&Ordner für das Startabbild (ISO-Datei):");
	dir = field(f, "/var/lib/ice2k/backup/asr");
	text(f, "\nÜbertragen Sie die Datei danach auf einen USB-Stick oder eine CD und verwahren Sie sie\nan einem sicheren Ort: Sie enthält den Schlüssel zu Ihren Sicherungen.\n\nErstellen Sie sie neu, wenn sich Festplatten, Partitionen oder das Sicherungsmedium ändern.");
	w.leave([&] { return trimmed(dir->getText()).compare(0, 1, "/") == 0 || w.fail("Geben Sie den vollständigen Pfad eines Ordners an."); }, dir);
	w.outer("Fertigstellen des Assistenten", "Klicken Sie auf \"Fertig stellen\", um das System zu sichern.\nDas kann je nach Datenmenge lange dauern.");
	if (!w.execute(PLACEMENT_OWNER)) return;
	Job j;
	j.name = "Systemwiederherstellung"; j.medium = box.id(); j.items = { "/", "@system" }; j.asr = trimmed(dir->getText());
	while (j.asr.size() > 1 && j.asr.back() == '/') j.asr.pop_back();
	if (!runOnce(this, j)) return;
	ProgressDlg p(this, "Automatische Systemwiederherstellung");
	p.execute(PLACEMENT_OWNER);
	if (p.s.result == "ok" || p.s.result == "warn") information(this, MBOX_OK, TITLE.text(), "Das Startabbild liegt auf dem Server in %s.\n\nÜbertragen Sie die ISO-Datei auf einen USB-Stick oder eine CD und bewahren Sie sie getrennt vom Server auf. Probieren Sie einmal aus, ob der Server davon startet.", j.asr.c_str());
	reload();
	showSnapshots();
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp app("Ntbackup", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	g_haveRoot = sysrun::run({ "true" }, true) == 0;
	ico.load(&app);
	BackupWindow* w = new BackupWindow(&app);
	app.create();
	if (!g_haveRoot) warning(w, MBOX_OK, "Keine Root-Rechte", "Es wurden keine Root-Rechte erlangt. Die Sicherung ist deshalb nicht verfügbar.");
	else for (int i = 1; i < argc; i++) if (!strncmp(argv[i], "/", 1)) w->start(argv[i] + 1);
	return app.run();
}
