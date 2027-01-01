// fsrm.cpp -- Ressourcen-Manager für Dateiserver
//
// Nachbau des Snap-Ins aus Windows Server 2003 R2: Kontingente für Ordner,
// Dateiprüfungen und Speicherberichte. Einstellungen und Zustand: fsrmcore,
// Dienstteil auf dem Server: ice2k-fsrm.py.
#include <fx.h>
#include <FXGIFIcon.h>
#include <FXPNGIcon.h>
#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "fsrmcore.h"
#include "../common/mmc/ask.h"
#include "../common/mmc/mmc.h"
#include "../common/remote/connect.h"
#include "../common/sysrun/sysrun.h"
#include "../common/ui/dlg.h"

using namespace ice2kui;
using namespace fsrm;

static const FXString TITLE = "Ressourcen-Manager für Dateiserver";
static const FXString CUSTOM = "(Benutzerdefiniert)";
static bool g_haveRoot = false;

static int root(const Args& args, const std::string& input, std::string& out, std::string& err) {
	Args a = { "i2ksudo" };
	a.insert(a.end(), args.begin(), args.end());
	return remote::run(a, out, &err, false, &input);
}

static std::string when(time_t t) {
	char b[40];
	struct tm x;
	localtime_r(&t, &x);
	strftime(b, sizeof b, "%d.%m.%Y %H:%M", &x);
	return b;
}
static std::string cleanPath(const FXTextField* f) { std::string p = trimmed(f->getText()); while (p.size() > 1 && p.back() == '/') p.pop_back(); return p; }

// ---------------------------------------------------------------------
// Bausteine
// ---------------------------------------------------------------------
static FXTextField* pathField(Dlg* d, FXComposite* p, const char* title, const std::string& v) {
	text(p, title);
	FXHorizontalFrame* r = row(p);
	FXTextField* f = field(r, v.empty() ? "/srv/" : v);
	d->button(r, "&Durchsuchen...", [=] { browseDir(d, f); });
	return f;
}

struct NotifyBoxes {
	FXCheckButton *log, *mail;
	NotifyBoxes(FXComposite* p, const Notify& n) {
		log = new FXCheckButton(p, "Warnung an das &Ereignisprotokoll senden");
		mail = new FXCheckButton(p, "E-&Mail an den Administrator senden");
		set(n);
	}
	void set(const Notify& n) { log->setCheck(n.log); mail->setCheck(n.mail); }
	Notify get() const { Notify n; n.log = log->getCheck(); n.mail = mail->getCheck(); return n; }
};

static bool markDialog(FXWindow* owner, Mark& m) {
	Dlg d(owner, "Schwellenwert");
	FXSpinner* pc;
	NotifyBoxes* n = NULL;
	d.okCancel([&] { m.percent = pc->getValue(); m.how = n->get(); return true; });
	FXHorizontalFrame* r = row(&d);
	label(r, "Benachrichtigen, wenn die &Belegung erreicht:");
	pc = new FXSpinner(r, 4, NULL, 0, FIELD); pc->setRange(1, 200); pc->setValue(m.percent);
	label(r, "%");
	NotifyBoxes boxes(group(&d, "Benachrichtigung"), m.how);
	n = &boxes;
	return d.execute(PLACEMENT_OWNER);
}

// Grenze, Typ und Schwellen -- für Kontingente und Vorlagen
class LimitFields {
	Dlg* d;
	FXTextField* number;
	FXListBox* unit;
	FXRadioButton *hard, *soft;
	mmc::List* list;
	std::vector<Mark> marks;
	void fill(int sel = 0) {
		std::sort(marks.begin(), marks.end(), [](const Mark& a, const Mark& b) { return a.percent < b.percent; });
		list->clearItems();
		for (auto& m : marks) list->appendItem(fx(std::to_string(m.percent) + " %\t" + (m.how.log && m.how.mail ? "Ereignisprotokoll, E-Mail" : m.how.log ? "Ereignisprotokoll" : m.how.mail ? "E-Mail" : "Keine")));
		if (sel < (int)marks.size()) list->selectRow(sel);
	}
public:
	std::vector<FXWindow*> parts;
	LimitFields(Dlg* dlg, FXComposite* p) : d(dlg) {
		FXVerticalFrame* g = group(p, "Speicherplatzgrenze");
		parts.push_back(g);
		FXHorizontalFrame* r = row(g);
		label(r, "&Grenze:");
		number = field(r, "", 9);
		unit = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
		for (const char* u : { "MB", "GB", "TB" }) unit->appendItem(u);
		unit->setNumVisible(3);
		hard = new FXRadioButton(g, "&Harte Grenze: Benutzer können sie nicht überschreiten");
		soft = new FXRadioButton(g, "&Weiche Grenze: nur überwachen und melden");
		d->radios({ hard, soft });
		g = group(p, "Schwellenwerte für Benachrichtigungen", LAYOUT_FILL_X | LAYOUT_FILL_Y);
		parts.push_back(g);
		list = listBox(g, 84, { { "Schwelle", 80 }, { "Benachrichtigung", 230 } });
		r = row(g, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH);
		d->button(r, "&Hinzufügen...", [this] { Mark m; if (markDialog(d, m)) { marks.push_back(m); fill(); } });
		d->button(r, "&Bearbeiten...", [this] { const int i = list->currentRow(); if (i >= 0 && markDialog(d, marks[i])) fill(i); });
		d->button(r, "&Entfernen", [this] { const int i = list->currentRow(); if (i >= 0) { marks.erase(marks.begin() + i); fill(); } });
	}
	void set(const Limit& l) {
		int u = 0;
		double v = l.bytes / 1048576.0;
		while (u < 2 && v >= 1024 && l.bytes % (1024ull << (20 + 10 * u)) == 0) { v /= 1024; u++; }
		char t[40];
		snprintf(t, sizeof t, "%.10g", v);
		FXString s = t;
		s.substitute('.', ',');
		number->setText(s);
		unit->setCurrentItem(u);
		hard->setCheck(l.hard); soft->setCheck(!l.hard);
		marks = l.marks;
		fill();
	}
	bool get(Limit& l) {
		FXString s = number->getText();
		s.substitute(',', '.');
		char* end = NULL;
		const std::string t = trimmed(s);
		const double v = strtod(t.c_str(), &end);
		if (t.empty() || *end || !(v > 0) || v > 1e6) return d->fail("Geben Sie die Grenze als Zahl ein.");
		l.bytes = (uint64_t)(v * (double)(1ull << (20 + 10 * unit->getCurrentItem())) + 0.5);
		if (l.bytes < 1 << 20) return d->fail("Die Grenze muss mindestens 1 MB betragen.");
		l.hard = hard->getCheck();
		l.marks = marks;
		for (size_t i = 1; i < marks.size(); i++) if (marks[i].percent == marks[i - 1].percent) return d->fail("Ein Schwellenwert kommt doppelt vor.");
		return true;
	}
};

// Prüfungstyp, Dateigruppen und Meldung
class RuleFields {
	Dlg* d;
	FXRadioButton *active, *passive;
	std::vector<FXCheckButton*> boxes;
	std::vector<std::string> names;
	NotifyBoxes* note;
public:
	RuleFields(Dlg* dlg, FXComposite* p, const Config& c) : d(dlg) {
		FXVerticalFrame* g = group(p, "Prüfungstyp");
		active = new FXRadioButton(g, "&Aktiv: Benutzer können solche Dateien nicht speichern");
		passive = new FXRadioButton(g, "&Passiv: speichern erlauben, aber melden");
		d->radios({ active, passive });
		g = group(p, "Dateigruppen");
		FXPacker* f = new FXPacker(g, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,130, 0,0,0,0);
		FXScrollWindow* sw = new FXScrollWindow(f, LAYOUT_FILL_X | LAYOUT_FILL_Y | HSCROLLING_OFF);
		FXVerticalFrame* v = new FXVerticalFrame(sw, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 4,4,2,2, 0,1);
		sw->setBackColor(FXRGB(255, 255, 255)); v->setBackColor(FXRGB(255, 255, 255));
		for (auto& x : c.groups) { boxes.push_back(new FXCheckButton(v, fx(x.name))); boxes.back()->setBackColor(FXRGB(255, 255, 255)); names.push_back(x.name); }
		note = new NotifyBoxes(group(p, "Benachrichtigung"), Notify());
	}
	~RuleFields() { delete note; }
	void set(const Rule& r) {
		active->setCheck(r.active); passive->setCheck(!r.active);
		for (size_t i = 0; i < names.size(); i++) boxes[i]->setCheck(std::find(r.groups.begin(), r.groups.end(), names[i]) != r.groups.end());
		note->set(r.how);
	}
	bool get(Rule& r) {
		r.active = active->getCheck();
		r.groups.clear();
		for (size_t i = 0; i < names.size(); i++) if (boxes[i]->getCheck()) r.groups.push_back(names[i]);
		r.how = note->get();
		return r.groups.empty() ? d->fail("Wählen Sie mindestens eine Dateigruppe aus.") : true;
	}
};

// Auswahl "Eigenschaften aus Vorlage"
template <class T> static FXListBox* templateBox(Dlg* d, FXComposite* p, const std::vector<T>& v, const std::string& now, std::function<void(int)> chosen) {
	FXHorizontalFrame* r = row(p);
	label(r, "Eigenschaften aus &Vorlage:");
	FXListBox* b = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	b->appendItem(CUSTOM);
	for (auto& t : v) { b->appendItem(fx(t.name)); if (t.name == now) b->setCurrentItem(b->getNumItems() - 1); }
	b->setNumVisible(std::min(12, b->getNumItems()));
	b->setTarget(d->on([=] { if (b->getCurrentItem() > 0) chosen(b->getCurrentItem() - 1); }));
	return b;
}

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class FsrmWindow : public FXMainWindow {
	FXDECLARE(FsrmWindow)
	enum Page { ROOT, QUOTA_ROOT, QUOTAS, QTEMPLATES, SCREEN_ROOT, SCREENS, STEMPLATES, GROUPS, REPORTS, PAGES };
	FXTreeList* tree = NULL;
	mmc::List* list = NULL;
	mmc::Console* console = NULL;
	FXLabel* status = NULL;
	FXTreeItem* items[PAGES] = {};
	FXIcon *icoFolder, *icoQuota, *icoFull, *icoTemplate, *icoScreen, *icoGroup, *icoReport;
	State st;
	struct Row { char type; int index; std::string path; };     // Q Kontingent, A automatisch, D davon abgeleitet
	std::vector<Row> rows;
protected:
	FsrmWindow() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_REFRESH, ID_ABOUT, ID_NEW, ID_PROPS, ID_DELETE, ID_OPTIONS, ID_MEASURE, ID_RUN_REPORT, ID_SHOW_REPORT };
	FsrmWindow(FXApp* a);
	virtual void create();
	long onTree(FXObject*, FXSelector, void*) { showList(); return 1; }
	long onTreeRight(FXObject*, FXSelector, void* p) { return console->treeRightClick(p); }
	long onListRight(FXObject*, FXSelector, void* p) { return console->listRightClick(p); }
	long onListDouble(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*) { reload(); return 1; }
	long onNew(FXObject*, FXSelector, void*) { if (allowed(this)) edit(-1); return 1; }
	long onProps(FXObject*, FXSelector, void*) { if (list->currentRow() >= 0 && allowed(this)) edit(list->currentRow()); return 1; }
	long onDelete(FXObject*, FXSelector, void*);
	long onOptions(FXObject*, FXSelector, void*);
	long onMeasure(FXObject*, FXSelector, void*);
	long onReport(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
private:
	Page page() const { for (int i = 0; i < PAGES; i++) if (items[i] == tree->getCurrentItem()) return (Page)i; return ROOT; }
	bool allowed(FXWindow* w) { if (!g_haveRoot) error(w, MBOX_OK, TITLE.text(), "Ohne Root-Rechte kann nichts geändert werden."); return g_haveRoot; }
	bool call(FXWindow* w, const Args& a, const std::string& in, std::string& out, const char* what);
	bool save(FXWindow* w, const Config& c);
	void reload();
	void showList(int select = -1);
	void menu(FXMenuPane* m, bool item);
	void edit(int row);
	void editQuota(int row);
	void editScreen(int i);
	void editGroup(int i);
	void editReport(int i);
	bool confirmHard(Dlg* d, const std::string& path, Limit& l);
};

FXDEFMAP(FsrmWindow) FsrmWindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, FsrmWindow::ID_TREE, FsrmWindow::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, FsrmWindow::ID_TREE, FsrmWindow::onTreeRight),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, FsrmWindow::ID_LIST, FsrmWindow::onListRight),
	FXMAPFUNC(SEL_DOUBLECLICKED, FsrmWindow::ID_LIST, FsrmWindow::onListDouble),
	FXMAPFUNC(SEL_COMMAND, FsrmWindow::ID_REFRESH, FsrmWindow::onRefresh),
	FXMAPFUNC(SEL_COMMAND, FsrmWindow::ID_NEW, FsrmWindow::onNew),
	FXMAPFUNC(SEL_COMMAND, FsrmWindow::ID_PROPS, FsrmWindow::onProps),
	FXMAPFUNC(SEL_COMMAND, FsrmWindow::ID_DELETE, FsrmWindow::onDelete),
	FXMAPFUNC(SEL_COMMAND, FsrmWindow::ID_OPTIONS, FsrmWindow::onOptions),
	FXMAPFUNC(SEL_COMMAND, FsrmWindow::ID_MEASURE, FsrmWindow::onMeasure),
	FXMAPFUNCS(SEL_COMMAND, FsrmWindow::ID_RUN_REPORT, FsrmWindow::ID_SHOW_REPORT, FsrmWindow::onReport),
	FXMAPFUNC(SEL_COMMAND, FsrmWindow::ID_ABOUT, FsrmWindow::onAbout),
};
FXIMPLEMENT(FsrmWindow, FXMainWindow, FsrmWindowMap, ARRAYNUMBER(FsrmWindowMap))

FsrmWindow::FsrmWindow(FXApp* a) : FXMainWindow(a, TITLE, NULL, NULL, DECOR_ALL, 0,0, 900,500) {
	auto png = [&](const unsigned char* d) { FXIcon* i = new FXPNGIcon(a, d, 0, IMAGE_NEAREST); i->create(); return i; };
	icoFolder = png(resico_fsrm_folder); icoQuota = png(resico_fsrm_quota); icoFull = png(resico_fsrm_full); icoTemplate = png(resico_fsrm_template);
	icoScreen = png(resico_fsrm_screen); icoGroup = png(resico_fsrm_group); icoReport = png(resico_fsrm_report);
	FXIcon* icoRoot = png(resico_fsrm_root);
	setMiniIcon(icoRoot);
	setIcon(new FXGIFIcon(a, resico_fsrm_32));
	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->canConnect = true;
	console->treeMenu = [this](FXMenuPane* m) { menu(m, false); };
	console->listMenu = [this](FXMenuPane* m) { if (list->currentRow() >= 0) menu(m, true); };
	FXMenuBar* bar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	new FXMenuTitle(bar, "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(bar, "&Ansicht", NULL, console->viewPane());
	FXMenuPane* help = new FXMenuPane(this);
	new FXMenuTitle(bar, "&?", NULL, help);
	new FXMenuCommand(help, "&Info", NULL, this, ID_ABOUT);
	FXToolBar* tools = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
	console->toolbar(tools);
	new FXToolTip(getApp());
	status = new FXLabel(this, " ", NULL, FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);
	FXSplitter* sp = new FXSplitter(this, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
	FXPacker* tf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,270,0, 0,0,0,0);
	tree = new FXTreeList(tf, this, ID_TREE, LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
	FXPacker* lf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(lf, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	console->attach(tree, tf, list);
	console->part("Standardsym&bolleiste", tools);
	console->part("&Statusleiste", status);
	auto add = [&](Page p, FXTreeItem* parent, const FXString& t, FXIcon* i) { items[p] = tree->appendItem(parent, t, i, i); };
	add(ROOT, 0, fx(remote::label(TITLE.text())), icoRoot);
	add(QUOTA_ROOT, items[ROOT], "Kontingentverwaltung", icoFolder);
	add(QUOTAS, items[QUOTA_ROOT], "Kontingente", icoQuota);
	add(QTEMPLATES, items[QUOTA_ROOT], "Kontingentvorlagen", icoTemplate);
	add(SCREEN_ROOT, items[ROOT], "Dateiprüfungsverwaltung", icoFolder);
	add(SCREENS, items[SCREEN_ROOT], "Dateiprüfungen", icoScreen);
	add(STEMPLATES, items[SCREEN_ROOT], "Dateiprüfungsvorlagen", icoTemplate);
	add(GROUPS, items[SCREEN_ROOT], "Dateigruppen", icoGroup);
	add(REPORTS, items[ROOT], "Speicherberichteverwaltung", icoReport);
	for (Page p : { ROOT, QUOTA_ROOT, SCREEN_ROOT }) tree->expandTree(items[p]);
}

void FsrmWindow::create() {
	FXMainWindow::create();
	tree->setCurrentItem(items[QUOTAS]);
	tree->selectItem(items[QUOTAS]);
	show(PLACEMENT_SCREEN);
	reload();
}

bool FsrmWindow::call(FXWindow* w, const Args& a, const std::string& in, std::string& out, const char* what) {
	std::string e;
	getApp()->beginWaitCursor();
	const bool ok = agent(root, a, in, out, e);
	getApp()->endWaitCursor();
	if (!ok) error(w, MBOX_OK, TITLE.text(), "%s\n\n%s", what, e.c_str());
	return ok;
}

bool FsrmWindow::save(FXWindow* w, const Config& c) {
	const std::string bad = c.check();
	if (!bad.empty()) { error(w, MBOX_OK, TITLE.text(), "%s", bad.c_str()); return false; }
	std::string out;
	if (!call(w, { "apply" }, c.format(), out, "Die Einstellungen konnten nicht übernommen werden.")) return false;
	reload();
	return true;
}

void FsrmWindow::reload() {
	std::string out;
	if (g_haveRoot && call(this, { "state" }, "", out, "Die Einstellungen konnten nicht gelesen werden.")) st = parseState(out);
	showList();
}

void FsrmWindow::showList(int select) {
	const Page p = page();
	const Config& c = st.conf;
	while (list->getNumHeaders() > 0) list->removeHeader(0);
	list->clearItems();
	rows.clear();
	auto head = [&](std::initializer_list<std::pair<const char*, int> > v) { for (auto& h : v) list->appendHeader(h.first, NULL, h.second); };
	auto add = [&](const std::string& t, FXIcon* i) { list->appendItem(fx(t), i, i); };
	auto number = [&](size_t n, const char* what) { status->setText(" " + FXStringVal((FXint)n) + " " + what); };
	if (p == ROOT || p == QUOTA_ROOT || p == SCREEN_ROOT) {
		head({ { "Name", 210 }, { "Beschreibung", 400 } });
		static const std::map<int, const char*> D = {
			{ QUOTA_ROOT, "Speicherplatz von Ordnern begrenzen und überwachen" }, { QUOTAS, "Ordner mit einer Grenze" }, { QTEMPLATES, "Vorgaben für neue Kontingente" },
			{ SCREEN_ROOT, "Unerwünschte Dateitypen abweisen oder melden" }, { SCREENS, "Ordner, in denen Dateitypen geprüft werden" }, { STEMPLATES, "Vorgaben für neue Dateiprüfungen" },
			{ GROUPS, "Dateitypen, die zusammengehören" }, { REPORTS, "Große, doppelte und alte Dateien finden, auf Wunsch nach Zeitplan" } };
		for (FXTreeItem* i = items[p]->getFirst(); i; i = i->getNext()) for (int k = 0; k < PAGES; k++) if (items[k] == i) list->appendItem(i->getText() + "\t" + D.at(k), tree->getItemClosedIcon(i), tree->getItemClosedIcon(i));
		status->setText(" ");
	} else if (p == QUOTAS) {
		head({ { "Kontingentpfad", 190 }, { "% belegt", 65 }, { "Belegt", 75 }, { "Grenze", 75 }, { "Typ", 80 }, { "Quellvorlage", 150 }, { "Hinweis", 330 } });
		auto line = [&](const Row& r, const std::string& path, const std::string& from) {
			const Usage* u = NULL;
			for (auto& x : st.usage) if (x.path == path) u = &x;
			if (!u) return;
			const int pc = u->used < 0 || !u->limit ? -1 : (int)(u->used * 100 / (int64_t)u->limit);
			add(path + "\t" + (pc < 0 ? "-" : std::to_string(pc) + " %") + "\t" + (u->used < 0 ? "-" : sizeText(u->used)) + "\t" + sizeText(u->limit) + "\t" + (u->hard ? "Hart" : "Weich") + "\t" + from + "\t" + u->note, pc >= 85 ? icoFull : icoQuota);
			rows.push_back(r);
		};
		for (size_t i = 0; i < c.quotas.size(); i++) line({ 'Q', (int)i, c.quotas[i].path }, c.quotas[i].path, c.quotas[i].from);
		for (size_t i = 0; i < c.autos.size(); i++) {
			add(c.autos[i].path + "/*\t\t\t\tAutomatisch\t" + c.autos[i].from + "\tGilt für jeden Unterordner", icoTemplate);
			rows.push_back({ 'A', (int)i, c.autos[i].path });
			for (auto& u : st.usage) if (u.autoBase == c.autos[i].path) line({ 'D', (int)i, u.path }, u.path, c.autos[i].from);
		}
		status->setText(rows.empty() ? FXString(" Noch keine Kontingente. \"Vorgang\", \"Kontingent erstellen...\" legt eines an.") : FXString(" Gemessen wird alle zehn Minuten, bei großen Ordnern mit weicher Grenze seltener."));
	} else if (p == QTEMPLATES) {
		head({ { "Vorlage", 230 }, { "Grenze", 90 }, { "Typ", 80 }, { "Schwellenwerte", 200 } });
		for (auto& t : c.quotaTemplates) {
			std::string m;
			for (auto& x : t.limit.marks) m += (m.empty() ? "" : ", ") + std::to_string(x.percent) + " %";
			add(t.name + "\t" + sizeText(t.limit.bytes) + "\t" + (t.limit.hard ? "Hart" : "Weich") + "\t" + m, icoTemplate);
		}
		number(c.quotaTemplates.size(), "Vorlage(n)");
	} else if (p == SCREENS || p == STEMPLATES) {
		head({ { p == SCREENS ? "Dateiprüfungspfad" : "Vorlage", p == SCREENS ? 200 : 280 }, { "Prüfungstyp", 85 }, { "Dateigruppen", 300 } });
		if (p == SCREENS) { list->appendHeader("Quellvorlage", NULL, 200); list->appendHeader("Freigaben", NULL, 160); }
		if (p == SCREENS) for (auto& s : c.screens) {
			std::string n;
			for (auto& h : st.shares) if (below(h.path, s.path)) n += (n.empty() ? "" : ", ") + h.name;
			add(s.path + "\t" + (s.rule.active ? "Aktiv" : "Passiv") + "\t" + joined(s.rule.groups, ", ") + "\t" + s.from + "\t" + n, icoScreen);
		}
		else for (auto& t : c.screenTemplates) add(t.name + "\t" + (t.rule.active ? "Aktiv" : "Passiv") + "\t" + joined(t.rule.groups, ", "), icoTemplate);
		if (p == SCREENS) status->setText(" Aktive Prüfungen gelten für Zugriffe über Freigaben. Verbundene Clients bemerken Änderungen nach dem Neuverbinden.");
		else number(c.screenTemplates.size(), "Vorlage(n)");
	} else if (p == GROUPS) {
		head({ { "Dateigruppe", 200 }, { "Dateimuster", 420 } });
		for (auto& g : c.groups) add(g.name + "\t" + joined(g.patterns, ", "), icoGroup);
		number(c.groups.size(), "Dateigruppe(n)");
	} else {
		head({ { "Auftrag", 150 }, { "Ordner", 180 }, { "Berichte", 220 }, { "Zeitplan", 120 }, { "Zuletzt erstellt", 120 } });
		for (auto& r : c.reports) {
			std::string k, t = "Nie";
			for (auto& x : REPORT_KINDS) if (std::find(r.kinds.begin(), r.kinds.end(), x.key) != r.kinds.end()) k += (k.empty() ? "" : ", ") + std::string(x.name);
			for (auto& l : st.reports) if (l.name == r.name) t = when(l.time);
			add(r.name + "\t" + joined(r.paths, ", ") + "\t" + k + "\t" + r.schedule() + "\t" + t, icoReport);
		}
		status->setText(c.reports.empty() ? FXString(" Noch keine Berichtsaufträge.") : FXString(" Berichte liegen auf dem Server unter /var/lib/ice2k/fsrm/berichte."));
	}
	if (select >= 0) list->selectRow(select);
}

void FsrmWindow::menu(FXMenuPane* m, bool item) {
	const Page p = page();
	const int i = list->currentRow();
	if (!item) {
		if (p == QUOTAS) {
			new FXMenuCommand(m, "&Kontingent erstellen...", NULL, this, ID_NEW);
			new FXMenuCommand(m, "&Jetzt messen", NULL, this, ID_MEASURE);
		}
		else if (p == QTEMPLATES) new FXMenuCommand(m, "Kontingent&vorlage erstellen...", NULL, this, ID_NEW);
		else if (p == SCREENS) new FXMenuCommand(m, "&Dateiprüfung erstellen...", NULL, this, ID_NEW);
		else if (p == STEMPLATES) new FXMenuCommand(m, "Dateiprüfungs&vorlage erstellen...", NULL, this, ID_NEW);
		else if (p == GROUPS) new FXMenuCommand(m, "Datei&gruppe erstellen...", NULL, this, ID_NEW);
		else if (p == REPORTS) new FXMenuCommand(m, "&Neuen Bericht planen...", NULL, this, ID_NEW);
		else if (p == ROOT) new FXMenuCommand(m, "&Optionen konfigurieren...", NULL, this, ID_OPTIONS);
		return;
	}
	if (p == ROOT || p == QUOTA_ROOT || p == SCREEN_ROOT) return;
	if (p == QUOTAS && i < (int)rows.size() && rows[i].type == 'D') { new FXMenuCommand(m, "&Eigenes Kontingent erstellen...", NULL, this, ID_PROPS); return; }
	if (p == REPORTS && i < (int)st.conf.reports.size()) {
		new FXMenuCommand(m, "&Bericht jetzt erstellen", NULL, this, ID_RUN_REPORT);
		FXMenuCommand* s = new FXMenuCommand(m, "&Letzten Bericht anzeigen", NULL, this, ID_SHOW_REPORT);
		s->disable();
		for (auto& l : st.reports) if (l.name == st.conf.reports[i].name) s->enable();
	}
	new FXMenuCommand(m, "&Löschen", NULL, this, ID_DELETE);
	new FXMenuCommand(m, "&Eigenschaften", NULL, this, ID_PROPS);
}

long FsrmWindow::onListDouble(FXObject*, FXSelector, void*) {
	const Page p = page();
	const int i = list->currentRow();
	if (i < 0) return 1;
	if (p == ROOT || p == QUOTA_ROOT || p == SCREEN_ROOT) { console->openChild(list->rowText(i).before('\t')); return 1; }
	return onProps(NULL, 0, NULL);
}

// ---------------------------------------------------------------------
// Kontingente
// ---------------------------------------------------------------------
// Geht die harte Grenze an diesem Ort? Sonst Grund nennen, bevor der
// Administrator sich darauf verlässt.
bool FsrmWindow::confirmHard(Dlg* d, const std::string& path, Limit& l) {
	std::string out;
	if (!call(d, { "check", path }, "", out, "Der Ordner konnte nicht geprüft werden.")) return false;
	while (!out.empty() && out.back() == '\n') out.pop_back();
	const std::string kind = out.substr(0, out.find('\t')), why = out.find('\t') == std::string::npos ? "" : out.substr(out.find('\t') + 1);
	if (why.find("nicht vorhanden") != std::string::npos) return d->fail(why);
	if (!l.hard) return true;
	if (kind == "empty") return question(d, MBOX_YES_NO, TITLE.text(),
		"Der leere Ordner %s wird dafür in ein btrfs-Untervolume umgewandelt.\nBesitzer und Rechte bleiben erhalten.\n\n"
		"Schattenkopien des umgebenden Volumes enthalten den Ordner danach nicht mehr.\n\nMöchten Sie den Vorgang fortsetzen?", path.c_str()) == MBOX_CLICKED_YES;
	if (!kind.empty()) return true;
	if (question(d, MBOX_YES_NO, TITLE.text(), "Eine harte Grenze ist hier nicht möglich.\n\n%s\n\nSoll das Kontingent als weiche Grenze angelegt werden? Es überwacht und meldet dann nur.", why.c_str()) != MBOX_CLICKED_YES) return false;
	l.hard = false;
	return true;
}

void FsrmWindow::editQuota(int r) {
	const Config& c = st.conf;
	Row at = r < 0 ? Row{ 0, -1, "" } : rows[r];
	Limit limit;
	std::string from;
	if (at.type == 'Q') { limit = c.quotas[at.index].limit; from = c.quotas[at.index].from; }
	else if (at.type) { from = c.autos[at.index].from; for (auto& t : c.quotaTemplates) if (t.name == from) limit = t.limit; }
	else if (!c.quotaTemplates.empty()) { limit = c.quotaTemplates[0].limit; from = c.quotaTemplates[0].name; }
	Dlg d(this, at.type == 'Q' || at.type == 'A' ? "Eigenschaften des Kontingents" : "Kontingent erstellen");
	FXTextField* path;
	FXRadioButton *one, *each;
	FXListBox* box;
	LimitFields* lf;
	d.okCancel([&] {
		Config n = c;
		const std::string p = cleanPath(path);
		if (!d.fail(badPath(p))) return false;
		const std::string t = box->getCurrentItem() > 0 ? box->getItemText(box->getCurrentItem()).text() : "";
		if (each->getCheck()) {
			if (t.empty()) return d.fail("Wählen Sie für die Unterordner eine Vorlage aus.");
			Limit soft;
			soft.hard = false;
			if (!confirmHard(&d, p, soft)) return false;
			if (at.type == 'A') n.autos[at.index] = { p, t }; else n.autos.push_back({ p, t });
		} else {
			Quota q;
			q.path = p;
			if (!lf->get(q.limit)) return false;
			const bool same = at.type == 'Q' && c.quotas[at.index].path == p && c.quotas[at.index].limit.hard == q.limit.hard;
			if (!same && !confirmHard(&d, p, q.limit)) return false;
			for (auto& x : c.quotaTemplates) if (x.name == t && x.limit == q.limit) q.from = t;
			if (at.type == 'Q') n.quotas[at.index] = q; else n.quotas.push_back(q);
		}
		return save(&d, n);
	});
	path = pathField(&d, &d, "Kontingent&pfad:", at.path);
	if (at.type) path->setEditable(FALSE);
	one = new FXRadioButton(&d, "Kontingent für diesen &Ordner erstellen");
	each = new FXRadioButton(&d, "Vorlage automatisch auf &Unterordner anwenden, auch auf künftige");
	box = templateBox(&d, &d, c.quotaTemplates, from, [&](int i) { lf->set(c.quotaTemplates[i].limit); });
	LimitFields fields(&d, &d);
	lf = &fields;
	auto mode = [&] { for (FXWindow* w : fields.parts) setOn(w, one->getCheck()); };
	d.radios({ one, each }, mode);
	(at.type == 'A' ? each : one)->setCheck(TRUE);
	if (at.type) { one->disable(); each->disable(); }
	fields.set(limit);
	mode();
	if (at.type == 0) d.focus(path);
	d.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Dateiprüfungen
// ---------------------------------------------------------------------
void FsrmWindow::editScreen(int i) {
	const Config& c = st.conf;
	Screen s;
	if (i >= 0) s = c.screens[i];
	else if (!c.screenTemplates.empty()) { s.rule = c.screenTemplates[0].rule; s.from = c.screenTemplates[0].name; }
	Dlg d(this, i >= 0 ? "Eigenschaften der Dateiprüfung" : "Dateiprüfung erstellen");
	FXTextField* path;
	FXListBox* box;
	RuleFields* rf;
	d.okCancel([&] {
		Config n = c;
		Screen x;
		x.path = cleanPath(path);
		if (!d.fail(badPath(x.path)) || !rf->get(x.rule)) return false;
		const std::string t = box->getCurrentItem() > 0 ? box->getItemText(box->getCurrentItem()).text() : "";
		for (auto& y : c.screenTemplates) if (y.name == t && y.rule == x.rule) x.from = t;
		if (x.rule.active) {
			std::string names, above;
			for (auto& h : st.shares) { if (below(h.path, x.path)) names += h.name + " "; else if (below(x.path, h.path)) above = h.name; }
			if (names.empty()) return d.fail(above.empty()
				? "In oder unter diesem Ordner ist nichts freigegeben. Eine aktive Prüfung wirkt über\ndie Freigaben von Samba.\n\nGeben Sie den Ordner zuerst frei oder wählen Sie eine passive Prüfung."
				: "Der Ordner liegt innerhalb der Freigabe \"" + above + "\". Samba kann Dateitypen nur für eine\nganze Freigabe abweisen.\n\nWählen Sie den Ordner der Freigabe oder eine passive Prüfung.");
			if (i < 0 || !(c.screens[i].rule == x.rule) || c.screens[i].path != x.path) {
				Args a = { "matches", x.path };
				for (auto& p : c.patterns(x.rule.groups)) a.push_back(p);
				std::string out, some;
				int count = 0;
				if (!call(&d, a, "", out, "Der Ordner konnte nicht durchsucht werden.")) return false;
				std::istringstream in(out);
				for (std::string l; std::getline(in, l); ) if (l[0] == 'M') some += l.substr(2) + "\n"; else if (l[0] == 'N') count = atoi(l.c_str() + 2);
				if (count && warning(&d, MBOX_YES_NO, TITLE.text(), "In dem Ordner liegen bereits %d passende Dateien, zum Beispiel:\n\n%s\n"
					"Samba blendet sie aus: Benutzer sehen und öffnen sie über die Freigabe nicht mehr,\nsolange die Prüfung aktiv ist. Gelöscht wird nichts.\n\nMöchten Sie den Vorgang fortsetzen?", count, some.c_str()) != MBOX_CLICKED_YES) return false;
			}
		}
		if (i >= 0) n.screens[i] = x; else n.screens.push_back(x);
		return save(&d, n);
	});
	path = pathField(&d, &d, "Dateiprüfungs&pfad:", s.path);
	if (i >= 0) path->setEditable(FALSE);
	box = templateBox(&d, &d, c.screenTemplates, s.from, [&](int k) { rf->set(c.screenTemplates[k].rule); });
	RuleFields fields(&d, &d, c);
	rf = &fields;
	fields.set(s.rule);
	if (i < 0) d.focus(path);
	d.execute(PLACEMENT_OWNER);
}

void FsrmWindow::editGroup(int i) {
	Group g;
	if (i >= 0) g = st.conf.groups[i];
	Dlg d(this, i >= 0 ? "Eigenschaften der Dateigruppe" : "Dateigruppe erstellen");
	FXTextField* name;
	FXText* pats;
	d.okCancel([&] {
		Config n = st.conf;
		Group x;
		x.name = trimmed(name->getText());
		std::istringstream in(pats->getText().text());
		for (std::string w; std::getline(in, w); ) { w = trimmed(fx(w)); if (!w.empty() && std::find(x.patterns.begin(), x.patterns.end(), w) == x.patterns.end()) x.patterns.push_back(w); }
		if (i >= 0) {
			n.groups[i] = x;
			auto rename = [&](std::vector<std::string>& v) { for (auto& y : v) if (y == g.name) y = x.name; };
			for (auto& t : n.screenTemplates) rename(t.rule.groups);
			for (auto& t : n.screens) rename(t.rule.groups);
			for (auto& t : n.reports) rename(t.groups);
		} else n.groups.push_back(x);
		return save(&d, n);
	});
	FXHorizontalFrame* r = row(&d);
	label(r, "&Name:");
	name = field(r, g.name);
	text(&d, "&Dateimuster, eines je Zeile (* für beliebig viele Zeichen, ? für eines):");
	FXPacker* f = new FXPacker(&d, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,360,200, 0,0,0,0);
	pats = new FXText(f, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	pats->setText(fx(joined(g.patterns, "\n")));
	d.focus(name);
	d.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Berichte
// ---------------------------------------------------------------------
void FsrmWindow::editReport(int i) {
	Report r;
	if (i >= 0) r = st.conf.reports[i]; else { r.kinds = { "big", "dup", "quota" }; r.days = 1 << 6; }
	Dlg d(this, i >= 0 ? "Eigenschaften des Berichtsauftrags" : "Neuen Bericht planen", 8);
	FXTextField* name;
	FXList* paths;
	FXCheckButton *kind[8], *day[7], *mail;
	FXSpinner *big, *old, *recent, *hour, *minute;
	d.okCancel([&] {
		Report x = r;
		x.name = trimmed(name->getText());
		x.paths.clear(); x.kinds.clear(); x.days = 0;
		for (int k = 0; k < paths->getNumItems(); k++) x.paths.push_back(paths->getItemText(k).text());
		for (int k = 0; k < 8; k++) if (kind[k]->getCheck()) x.kinds.push_back(REPORT_KINDS[k].key);
		for (int k = 0; k < 7; k++) if (day[k]->getCheck()) x.days |= 1 << k;
		x.bigMb = big->getValue(); x.oldDays = old->getValue(); x.recentDays = recent->getValue();
		x.hour = hour->getValue(); x.minute = minute->getValue(); x.mail = mail->getCheck();
		Config n = st.conf;
		if (x.mail && n.options["mail"].empty()) return d.fail("Tragen Sie zuerst unter \"Optionen konfigurieren...\" (oberster Knoten) die E-Mail-Adresse\ndes Administrators ein.");
		if (i >= 0) n.reports[i] = x; else n.reports.push_back(x);
		return save(&d, n);
	});
	FXTabBook* tabs = new FXTabBook(&d, NULL, 0, TABBOOK_TOPTABS | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	auto tab = [&](const char* n) {
		new FXTabItem(tabs, n, NULL, TAB_TOP_NORMAL, 0,0,0,0, 6,6,2,3);
		return new FXVerticalFrame(tabs, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,7);
	};
	FXVerticalFrame* f = tab("Einstellungen");
	FXHorizontalFrame* h = row(f);
	label(h, "&Name:");
	name = field(h, r.name);
	text(f, "&Ordner, die der Bericht umfasst:");
	h = row(f);
	FXPacker* pf = new FXPacker(h, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,66, 0,0,0,0);
	paths = new FXList(pf, NULL, 0, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	for (auto& p : r.paths) paths->appendItem(fx(p));
	FXVerticalFrame* b = new FXVerticalFrame(h, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,4);
	d.button(b, "&Hinzufügen...", [&] {
		Dlg a(&d, "Ordner hinzufügen");
		FXTextField* t;
		a.okCancel([&] { const std::string p = cleanPath(t); if (!a.fail(badPath(p))) return false; if (paths->findItem(fx(p), -1, SEARCH_FORWARD | SEARCH_WRAP) < 0) paths->appendItem(fx(p)); return true; });
		t = pathField(&a, &a, "&Ordner:", "");
		a.focus(t);
		a.execute(PLACEMENT_OWNER);
	});
	d.button(b, "&Entfernen", [&] { if (paths->getCurrentItem() >= 0) paths->removeItem(paths->getCurrentItem()); });
	FXVerticalFrame* g = group(f, "Berichte");
	auto spin = [&](FXComposite* p, int lo, int hi, int v, const char* unit) { FXSpinner* s = new FXSpinner(p, 5, NULL, 0, FIELD | LAYOUT_CENTER_Y); s->setRange(lo, hi); s->setValue(v); label(p, unit); return s; };
	for (int k = 0; k < 8; k++) {
		h = row(g);
		kind[k] = new FXCheckButton(h, REPORT_KINDS[k].name, NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
		kind[k]->setCheck(std::find(r.kinds.begin(), r.kinds.end(), REPORT_KINDS[k].key) != r.kinds.end());
		const std::string key = REPORT_KINDS[k].key;
		if (key == "big") { label(h, "ab"); big = spin(h, 1, 1000000, r.bigMb, "MB"); }
		if (key == "old") { label(h, "seit"); old = spin(h, 1, 9999, r.oldDays, "Tagen"); }
		if (key == "recent") { label(h, "letzte"); recent = spin(h, 1, 9999, r.recentDays, "Tage"); }
	}
	f = tab("Zustellung");
	mail = new FXCheckButton(f, "Bericht als E-&Mail an den Administrator senden");
	mail->setCheck(r.mail);
	text(f, "Jeder Bericht bleibt außerdem auf dem Server gespeichert, die letzten 50 je Auftrag.\nEr nennt Dateinamen aus allen Ordnern und ist deshalb nur für root lesbar.");
	f = tab("Zeitplan");
	h = row(f);
	label(h, "&Uhrzeit:");
	hour = new FXSpinner(h, 3, NULL, 0, FIELD | SPIN_CYCLIC); hour->setRange(0, 23); hour->setValue(r.hour);
	label(h, ":");
	minute = new FXSpinner(h, 3, NULL, 0, FIELD | SPIN_CYCLIC); minute->setRange(0, 59); minute->setValue(r.minute);
	FXMatrix* m = new FXMatrix(group(f, "Wochentage"), 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 24,4);
	static const char* const DAY[] = { "Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag" };
	for (int k = 0; k < 7; k++) { day[k] = new FXCheckButton(m, DAY[k]); day[k]->setCheck(r.days >> k & 1); }
	text(f, "Ohne Wochentag entsteht der Bericht nur von Hand. Der Bericht beginnt bis zu\nzehn Minuten nach der Uhrzeit.");
	d.focus(name);
	d.execute(PLACEMENT_OWNER);
}

long FsrmWindow::onReport(FXObject*, FXSelector sel, void*) {
	const int i = list->currentRow();
	if (page() != REPORTS || i < 0 || i >= (int)st.conf.reports.size()) return 1;
	const std::string name = st.conf.reports[i].name;
	std::string file, content;
	if (FXSELID(sel) == ID_RUN_REPORT) {
		status->setText(" Der Bericht wird erstellt...");
		getApp()->forceRefresh();
		getApp()->flush(TRUE);
		if (!call(this, { "report", name }, "", file, "Der Bericht konnte nicht erstellt werden.")) return 1;
		while (!file.empty() && file.back() == '\n') file.pop_back();
		reload();
		list->selectRow(i);
	} else for (auto& l : st.reports) if (l.name == name) file = l.file;
	std::string err;
	if (file.empty()) return 1;
	if (root({ "cat", "--", file }, "", content, err) != 0) { error(this, MBOX_OK, TITLE.text(), "Der Bericht konnte nicht gelesen werden.\n\n%s", err.c_str()); return 1; }
	// Kopie, die nur dieser Benutzer lesen kann, für den Browser
	const char* run = getenv("XDG_RUNTIME_DIR");
	std::string tmp = std::string(run && *run ? run : "/tmp") + "/ice2k-fsrm-XXXXXX";
	if (!mkdtemp(&tmp[0])) return 1;
	const std::string copy = tmp + "/bericht.html";
	std::ofstream(copy) << content;
	std::string o;
	if (sysrun::run({ "sh", "-c", "command -v xdg-open" }, o, false) != 0 && !remote::active()) information(this, MBOX_OK, TITLE.text(), "Kein Browser gefunden. Der Bericht liegt hier:\n\n%s", copy.c_str());
	else { const pid_t p = fork(); if (p == 0) { setsid(); if (fork() == 0) { ::execlp("xdg-open", "xdg-open", copy.c_str(), (char*)NULL); _exit(127); } _exit(0); } if (p > 0) waitpid(p, NULL, 0); }
	return 1;
}

// ---------------------------------------------------------------------
void FsrmWindow::edit(int i) {
	const Page p = page();
	const Config& c = st.conf;
	if (p == QUOTAS) editQuota(i);
	else if (p == SCREENS) editScreen(i);
	else if (p == GROUPS) editGroup(i);
	else if (p == REPORTS) editReport(i);
	else if (p == QTEMPLATES || p == STEMPLATES) {
		const bool q = p == QTEMPLATES;
		const std::string old = i < 0 ? "" : q ? c.quotaTemplates[i].name : c.screenTemplates[i].name;
		Dlg d(this, i >= 0 ? "Eigenschaften der Vorlage" : q ? "Kontingentvorlage erstellen" : "Dateiprüfungsvorlage erstellen");
		FXTextField* name;
		LimitFields* lf = NULL;
		RuleFields* rf = NULL;
		d.okCancel([&] {
			Config n = c;
			const std::string nn = trimmed(name->getText());
			int used = 0;
			for (auto& x : c.quotas) if (q && i >= 0 && x.from == old) used++;
			for (auto& x : c.screens) if (!q && i >= 0 && x.from == old) used++;
			QuotaTemplate qt; ScreenTemplate s;
			qt.name = s.name = nn;
			if (q ? !lf->get(qt.limit) : !rf->get(s.rule)) return false;
			const bool changed = i >= 0 && (q ? !(qt.limit == c.quotaTemplates[i].limit) : !(s.rule == c.screenTemplates[i].rule));
			FXuint a = MBOX_CLICKED_YES;
			if (used && changed) a = question(&d, MBOX_YES_NO_CANCEL, TITLE.text(), "%d Einträge wurden aus dieser Vorlage erstellt.\n\nSollen sie ebenfalls geändert werden?", used);
			if (a == MBOX_CLICKED_CANCEL) return false;
			if (q) {
				if (i >= 0) n.quotaTemplates[i] = qt; else n.quotaTemplates.push_back(qt);
				for (auto& x : n.quotas) if (i >= 0 && x.from == old) { if (a == MBOX_CLICKED_YES) { x.limit = qt.limit; x.from = nn; } else x.from.clear(); }
				for (auto& x : n.autos) if (i >= 0 && x.from == old) x.from = nn;
			} else {
				if (i >= 0) n.screenTemplates[i] = s; else n.screenTemplates.push_back(s);
				for (auto& x : n.screens) if (i >= 0 && x.from == old) { if (a == MBOX_CLICKED_YES) { x.rule = s.rule; x.from = nn; } else x.from.clear(); }
			}
			return save(&d, n);
		});
		FXHorizontalFrame* r = row(&d);
		label(r, "&Vorlagenname:");
		name = field(r, old);
		std::unique_ptr<LimitFields> l;
		std::unique_ptr<RuleFields> f;
		if (q) { l.reset(lf = new LimitFields(&d, &d)); lf->set(i >= 0 ? c.quotaTemplates[i].limit : Limit()); }
		else { f.reset(rf = new RuleFields(&d, &d, c)); rf->set(i >= 0 ? c.screenTemplates[i].rule : Rule()); }
		d.focus(name);
		d.execute(PLACEMENT_OWNER);
	}
	if (i >= 0 && i < list->getNumItems()) list->selectRow(i);
}

long FsrmWindow::onDelete(FXObject*, FXSelector, void*) {
	const Page p = page();
	const int i = list->currentRow();
	if (i < 0 || p == ROOT || p == QUOTA_ROOT || p == SCREEN_ROOT || (p == QUOTAS && rows[i].type == 'D') || !allowed(this)) return 1;
	const std::string name = list->rowText(i).before('\t').text();
	const char* more = p == QUOTAS ? "Die Grenze entfällt. Der Ordner und seine Dateien bleiben erhalten." : p == SCREENS ? "Benutzer können solche Dateien danach wieder speichern." : p == REPORTS ? "Bereits erstellte Berichte bleiben auf dem Server." : "";
	if (question(this, MBOX_YES_NO, TITLE.text(), "Möchten Sie \"%s\" wirklich löschen?%s%s", name.c_str(), *more ? "\n\n" : "", more) != MBOX_CLICKED_YES) return 1;
	Config n = st.conf;
	if (p == QUOTAS) { if (rows[i].type == 'Q') n.quotas.erase(n.quotas.begin() + rows[i].index); else n.autos.erase(n.autos.begin() + rows[i].index); }
	else if (p == QTEMPLATES) {
		for (auto& a : n.autos) if (a.from == name) { error(this, MBOX_OK, TITLE.text(), "Die Vorlage wird für die Unterordner von %s verwendet.", a.path.c_str()); return 1; }
		for (auto& q : n.quotas) if (q.from == name) q.from.clear();
		n.quotaTemplates.erase(n.quotaTemplates.begin() + i);
	}
	else if (p == SCREENS) n.screens.erase(n.screens.begin() + i);
	else if (p == STEMPLATES) { for (auto& s : n.screens) if (s.from == name) s.from.clear(); n.screenTemplates.erase(n.screenTemplates.begin() + i); }
	else if (p == GROUPS) n.groups.erase(n.groups.begin() + i);
	else n.reports.erase(n.reports.begin() + i);
	save(this, n);
	return 1;
}

long FsrmWindow::onMeasure(FXObject*, FXSelector, void*) {
	std::string out;
	if (allowed(this) && call(this, { "run" }, "", out, "Die Messung ist fehlgeschlagen.")) reload();
	return 1;
}

long FsrmWindow::onOptions(FXObject*, FXSelector, void*) {
	if (!allowed(this)) return 1;
	Dlg d(this, "Optionen");
	FXTextField *mail, *from, *server;
	auto store = [&] {
		Config n = st.conf;
		n.options["mail"] = trimmed(mail->getText());
		n.options["from"] = trimmed(from->getText());
		n.options["server"] = trimmed(server->getText());
		for (const char* k : { "mail", "from" }) if (!n.options[k].empty() && n.options[k].find('@') == std::string::npos) return d.fail("\"" + n.options[k] + "\" ist keine E-Mail-Adresse.");
		return save(&d, n);
	};
	d.okCancel(store);
	FXVerticalFrame* g = group(&d, "E-Mail-Benachrichtigungen");
	FXHorizontalFrame* r = row(g);
	label(r, "&SMTP-Server:", 150);
	server = field(r, st.conf.options["server"], 32);
	text(g, "Leer: über den Mailserver dieses Computers (sendmail). Anmeldung und\nVerschlüsselung gibt es nur dort.");
	r = row(g);
	label(r, "&Administratoren:", 150);
	mail = field(r, st.conf.options["mail"], 32);
	r = row(g);
	label(r, "&Absenderadresse:", 150);
	from = field(r, st.conf.options["from"], 32);
	d.button(row(g, LAYOUT_RIGHT), "&Test-E-Mail senden", [&] {
		std::string out;
		if (store() && call(&d, { "testmail" }, "", out, "Die Test-E-Mail konnte nicht gesendet werden.")) information(&d, MBOX_OK, TITLE.text(), "Die Test-E-Mail wurde übergeben. Prüfen Sie, ob sie ankommt.");
	});
	d.focus(server);
	d.execute(PLACEMENT_OWNER);
	return 1;
}

long FsrmWindow::onAbout(FXObject*, FXSelector, void*) {
	information(this, MBOX_OK, "Info", "%s\n\nNachbau des Snap-Ins aus Windows Server 2003 R2 für ice2k.\nKontingente über btrfs, ext4 und XFS, Dateiprüfung über Samba.", TITLE.text());
	return 1;
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp app("Fsrm", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	g_haveRoot = sysrun::run({ "true" }, true) == 0;
	FsrmWindow* w = new FsrmWindow(&app);
	app.create();
	if (!g_haveRoot) warning(w, MBOX_OK, "Keine Root-Rechte", "Es wurden keine Root-Rechte erlangt. Die Einstellungen sind deshalb nicht verfügbar.");
	return app.run();
}
