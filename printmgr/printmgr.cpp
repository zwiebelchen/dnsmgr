// printmgr.cpp -- Druckserver für ice2k (CUPS und Samba)
//
//   printmgr             2000/2003: Ordner "Drucker"; ab 2003 R2: "Druckverwaltung"
//   printmgr --folder    immer der Ordner "Drucker"
//   printmgr --console   immer die Druckverwaltung
//   printmgr --queue X   Warteschlange eines Druckers
#include <fx.h>
#include <FXPNGIcon.h>
#include <FXGIFIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "prndialogs.h"
#include "../common/edition/edition.h"
#include "../common/mmc/ask.h"
#include "../common/mmc/mmc.h"
#include "../common/svcprobe/svcprompt.h"
#include "../common/sysrun/sysrun.h"
#include "../common/ui/dlg.h"
#include "../common/remote/connect.h"

#include <cstring>
#include <unistd.h>

using namespace ice2kui;
using prn::Printer;

bool g_haveRoot = false;
const FXString TITLE = "Drucker";

static FXIcon* png(FXApp* a, const unsigned char* d) { FXIcon* i = new FXPNGIcon(a, d, 0, IMAGE_NEAREST); i->create(); return i; }
static FXString when(time_t t) { char b[40]; strftime(b, sizeof b, "%H:%M:%S  %d.%m.%Y", localtime(&t)); return b; }

// Anhalten/Fortsetzen usw.
static bool togglePause(FXWindow* w, const Printer& p) { return allowed(w) && change(w, { p.state == 5 ? "cupsenable" : "cupsdisable", p.name }, "Der Vorgang ist fehlgeschlagen."); }
static bool toggleAccept(FXWindow* w, const Printer& p) { return allowed(w) && change(w, { p.accepting ? "cupsreject" : "cupsaccept", p.name }, "Der Vorgang ist fehlgeschlagen."); }
static bool makeDefault(FXWindow* w, const Printer& p) { return allowed(w) && change(w, { "lpadmin", "-d", p.name }, "Der Vorgang ist fehlgeschlagen."); }
static bool purge(FXWindow* w, const Printer& p) {
	if (ice2kui::question(w, MBOX_YES_NO, TITLE.text(), "Möchten Sie alle Druckaufträge für \"%s\" abbrechen?", p.name.c_str()) != MBOX_CLICKED_YES) return false;
	std::string out;
	if (sysrun::run({ "cancel", "-a", p.name }, out, g_haveRoot) != 0) ice2kui::error(w, MBOX_OK, TITLE.text(), "%s", svcprompt::tail(out).c_str());
	return true;
}

// ---------------------------------------------------------------------
// Warteschlange
// ---------------------------------------------------------------------
class QueueWindow : public FXMainWindow {
	FXDECLARE(QueueWindow)
	std::string name;
	Printer p;
	std::vector<Printer> all;
	std::vector<prn::Job> jobs;
	mmc::List* list = NULL;
	FXLabel* status = NULL;
	FXIcon* doc;
	FXMenuCheck *pause, *accept, *standard;
	std::string shown;
protected:
	QueueWindow() {}
public:
	enum { ID_LIST = FXMainWindow::ID_LAST, ID_TICK, ID_DEFAULT, ID_PREFS, ID_PAUSE, ID_ACCEPT_JOBS, ID_PURGE, ID_SHARE, ID_PROPS, ID_HOLD, ID_RESUME, ID_RESTART, ID_CANCEL_JOB, ID_JOBPROPS, ID_REFRESH, ID_ABOUT };
	QueueWindow(FXApp* a, const std::string& printer);
	virtual ~QueueWindow() { getApp()->removeTimeout(this, ID_TICK); }
	virtual void create() { FXMainWindow::create(); load(); show(PLACEMENT_SCREEN); getApp()->addTimeout(this, ID_TICK, 3000); }
	long onTick(FXObject*, FXSelector, void*) { load(); getApp()->addTimeout(this, ID_TICK, 3000); return 1; }
	long onRefresh(FXObject*, FXSelector, void*) { load(); return 1; }
	long onPrinter(FXObject*, FXSelector sel, void*);
	long onJob(FXObject*, FXSelector sel, void*);
	long onRight(FXObject*, FXSelector, void* ptr);
	long onAbout(FXObject*, FXSelector, void*) { ice2kui::information(this, MBOX_OK, "Info", "Warteschlange von \"%s\"\n\nNachbau aus Windows 2000 für ice2k, Druckdienst ist CUPS.", name.c_str()); return 1; }
private:
	void load();
	void documentMenu(FXMenuPane* m) {
		new FXMenuCommand(m, "&Anhalten", NULL, this, ID_HOLD);
		new FXMenuCommand(m, "&Fortsetzen", NULL, this, ID_RESUME);
		new FXMenuCommand(m, "&Neu starten", NULL, this, ID_RESTART);
		new FXMenuCommand(m, "A&bbrechen", NULL, this, ID_CANCEL_JOB);
		new FXMenuSeparator(m);
		new FXMenuCommand(m, "&Eigenschaften...", NULL, this, ID_JOBPROPS);
	}
};
FXDEFMAP(QueueWindow) QueueWindowMap[] = {
	FXMAPFUNC(SEL_TIMEOUT, QueueWindow::ID_TICK, QueueWindow::onTick),
	FXMAPFUNC(SEL_COMMAND, QueueWindow::ID_REFRESH, QueueWindow::onRefresh),
	FXMAPFUNC(SEL_COMMAND, QueueWindow::ID_ABOUT, QueueWindow::onAbout),
	FXMAPFUNCS(SEL_COMMAND, QueueWindow::ID_DEFAULT, QueueWindow::ID_PROPS, QueueWindow::onPrinter),
	FXMAPFUNCS(SEL_COMMAND, QueueWindow::ID_HOLD, QueueWindow::ID_JOBPROPS, QueueWindow::onJob),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, QueueWindow::ID_LIST, QueueWindow::onRight),
};
FXIMPLEMENT(QueueWindow, FXMainWindow, QueueWindowMap, ARRAYNUMBER(QueueWindowMap))

QueueWindow::QueueWindow(FXApp* a, const std::string& printer) : FXMainWindow(a, fx(printer), NULL, NULL, DECOR_ALL, 0,0, 640,240), name(printer) {
	setMiniIcon(png(a, resico_prn16));
	setIcon(png(a, resico_prn32));
	doc = png(a, resico_prn_doc);
	FXMenuBar* bar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	FXMenuPane* m = mmc::newMenuPane(this);
	new FXMenuTitle(bar, "&Drucker", NULL, m);
	standard = new FXMenuCheck(m, "Als &Standard definieren", this, ID_DEFAULT);
	new FXMenuCommand(m, "&Druckeinstellungen...", NULL, this, ID_PREFS);
	new FXMenuSeparator(m);
	pause = new FXMenuCheck(m, "Drucker &anhalten", this, ID_PAUSE);
	accept = new FXMenuCheck(m, "&Keine neuen Aufträge annehmen", this, ID_ACCEPT_JOBS);
	new FXMenuCommand(m, "Alle Druckaufträge a&bbrechen", NULL, this, ID_PURGE);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "&Freigabe...", NULL, this, ID_SHARE);
	new FXMenuCommand(m, "&Eigenschaften", NULL, this, ID_PROPS);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "S&chließen", NULL, this, ID_CLOSE);
	m = mmc::newMenuPane(this);
	new FXMenuTitle(bar, "D&okument", NULL, m);
	documentMenu(m);
	m = mmc::newMenuPane(this);
	new FXMenuTitle(bar, "&Ansicht", NULL, m);
	new FXMenuCommand(m, "&Aktualisieren\tF5", NULL, this, ID_REFRESH);
	m = mmc::newMenuPane(this);
	new FXMenuTitle(bar, "&?", NULL, m);
	new FXMenuCommand(m, "&Info", NULL, this, ID_ABOUT);
	status = new FXLabel(this, " ", NULL, FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);
	FXPacker* f = new FXPacker(this, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(f, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	static const std::pair<const char*, int> C[] = { { "Dokumentname", 180 }, { "Status", 120 }, { "Besitzer", 90 }, { "Nummer", 55 }, { "Größe", 60 }, { "Gesendet", 130 } };
	for (auto& c : C) list->appendHeader(c.first, NULL, c.second);
	list->setMultiSelect(true);
	getAccelTable()->addAccel(MKUINT(KEY_Delete, 0), this, FXSEL(SEL_COMMAND, ID_CANCEL_JOB));
}

void QueueWindow::load() {
	std::string e;
	bool found = false;
	if (prn::printers(all, e)) for (auto& x : all) if (x.name == name) { p = x; found = true; }
	if (!found) { status->setText(e.empty() ? FXString(" Der Drucker ist nicht mehr vorhanden.") : " " + fx(e)); list->clearItems(); jobs.clear(); shown = "-"; return; }
	const auto s = prn::shares(sambaConf());
	const auto i = s.find(name);
	p.share = i == s.end() ? "" : i->second;
	jobs = prn::jobs(name);
	FXString t = fx(name);
	if (p.state == 5) t += " - Angehalten";
	if (!p.accepting) t += " - Nimmt keine Aufträge an";
	setTitle(t);
	pause->setCheck(p.state == 5);
	accept->setCheck(!p.accepting);
	standard->setCheck(p.standard);
	status->setText(" " + fx(std::to_string(jobs.size())) + (jobs.size() == 1 ? " Dokument" : " Dokumente") + " in der Warteschlange" + (p.reasons.empty() || prn::reasonText(p.reasons).empty() ? FXString() : "   |   " + fx(prn::reasonText(p.reasons))));
	// Nur bei Änderungen neu aufbauen, sonst ginge die Markierung verloren
	std::string text;
	std::vector<FXString> rows;
	for (auto& j : jobs) { rows.push_back(fx(j.title) + "\t" + fx(prn::jobStatus(j, &p)) + "\t" + fx(j.user) + "\t" + fx(std::to_string(j.id)) + "\t" + fx(prn::sizeText(j.kbytes)) + "\t" + when(j.created)); text += rows.back().text() + std::string("\n"); }
	if (text == shown) return;
	shown = text;
	std::vector<int> keep;             // Auftragsnummern
	for (int r : list->selectedRows()) keep.push_back(FXIntVal(list->rowText(r).section('\t', 3)));
	list->clearItems();
	for (auto& r : rows) list->appendItem(r, doc, doc);
	list->deselect();
	for (size_t i = 0; i < jobs.size(); i++) if (std::find(keep.begin(), keep.end(), jobs[i].id) != keep.end()) list->markRow((int)i);
}

long QueueWindow::onRight(FXObject*, FXSelector, void* ptr) {
	const FXEvent* e = (const FXEvent*)ptr;
	if (e->moved) return 1;
	const int r = list->rowAt(e->win_x, e->win_y);
	if (r < 0) return 1;
	const auto s = list->selectedRows();
	if (std::find(s.begin(), s.end(), r) == s.end()) { list->deselect(); list->selectRow(r); }
	std::unique_ptr<FXMenuPane> m(mmc::newMenuPane(this));
	documentMenu(m.get());
	m->create();
	m->popup(NULL, e->root_x, e->root_y);
	m->grabKeyboard();   // sonst wirkt Escape nicht
	getApp()->runModalWhileShown(m.get());
	return 1;
}

long QueueWindow::onPrinter(FXObject*, FXSelector sel, void*) {
	switch (FXSELID(sel)) {
	case ID_DEFAULT: makeDefault(this, p); break;
	case ID_PREFS: printerDefaults(this, name); break;
	case ID_PAUSE: togglePause(this, p); break;
	case ID_ACCEPT_JOBS: toggleAccept(this, p); break;
	case ID_PURGE: purge(this, p); break;
	case ID_SHARE: printerProperties(this, p, all, 1); break;
	case ID_PROPS: printerProperties(this, p, all, 0); break;
	}
	load();
	return 1;
}

long QueueWindow::onJob(FXObject*, FXSelector sel, void*) {
	const std::vector<int> rows = list->selectedRows();
	if (rows.empty()) return 1;
	const FXuint cmd = FXSELID(sel);
	if (cmd == ID_JOBPROPS) {
		const prn::Job j = jobs[rows[0]];
		Dlg dlg(this, "Eigenschaften von " + fx(j.title));
		FXSpinner* prio;
		dlg.okCancel([&] {
			std::string out;
			if (prio->getValue() == j.priority) return true;
			return sysrun::run({ "lp", "-i", std::to_string(j.id), "-q", std::to_string(prio->getValue()) }, out, g_haveRoot) == 0 || dlg.fail("Die Priorität konnte nicht geändert werden.\n\n" + out);
		});
		FXMatrix* m = new FXMatrix(&dlg, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 12,6);
		auto line = [&](const char* a, const FXString& b) { label(m, a); label(m, b); };
		line("Auftrag:", fx(std::to_string(j.id)));
		line("Größe:", fx(prn::sizeText(j.kbytes)));
		line("Datentyp:", fx(j.format));
		line("Besitzer:", fx(j.user));
		line("Gesendet:", when(j.created));
		line("Status:", fx(prn::jobStatus(j, &p)));
		label(m, "&Priorität (1 bis 100):");
		prio = new FXSpinner(m, 5, NULL, 0, FRAME_SUNKEN | FRAME_THICK);
		prio->setRange(1, 100);
		prio->setValue(j.priority);
		dlg.execute(PLACEMENT_OWNER);
	} else for (int r : rows) {
		const prn::Job& j = jobs[r];
		const std::string id = std::to_string(j.id);
		std::vector<std::string> a = cmd == ID_CANCEL_JOB ? std::vector<std::string>{ "cancel", name + "-" + id } : std::vector<std::string>{ "lp", "-i", id, "-H", cmd == ID_HOLD ? "hold" : cmd == ID_RESUME ? "resume" : "restart" };
		std::string out;
		if (sysrun::run(a, out, g_haveRoot) != 0) { ice2kui::error(this, MBOX_OK, TITLE.text(), "Der Vorgang ist für \"%s\" fehlgeschlagen.\n\n%s", j.title.c_str(), svcprompt::tail(out).c_str()); break; }
	}
	load();
	return 1;
}

// ---------------------------------------------------------------------
// Ordner "Drucker" und Druckverwaltung
// ---------------------------------------------------------------------
class PrintWindow : public FXMainWindow {
	FXDECLARE(PrintWindow)
	enum Page { ROOT, FILTERS, F_ALL, F_BAD, F_BUSY, SERVERS, SERVER, DRIVERS, FORMS_, PORTS, PRINTERS, PAGES };
	bool folder;
	FXTreeList* tree = NULL;
	mmc::List* list = NULL;
	mmc::Console* console = NULL;
	FXLabel* status = NULL;
	FXTreeItem* items[PAGES] = {};
	FXIcon *small[4], *big[4], *add16, *add32, *icoFolder, *icoServer, *icoDoc;
	std::vector<Printer> all, rows;      // rows: was die Liste gerade zeigt
	std::string error, shown;
	bool asked = false;
protected:
	PrintWindow() {}
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_REFRESH, ID_ABOUT, ID_FIRST, ID_TICK, ID_ADD, ID_SERVERPROPS, ID_OPEN, ID_DEFAULT, ID_PREFS, ID_PAUSE, ID_ACCEPT_JOBS, ID_PURGE, ID_SHARE, ID_TEST, ID_DELETE, ID_RENAME, ID_PROPS };
	PrintWindow(FXApp* a, bool folder);
	virtual ~PrintWindow() { getApp()->removeTimeout(this, ID_TICK); getApp()->removeChore(this, ID_FIRST); }
	virtual void create();
	long onTree(FXObject*, FXSelector, void*) { shown = "?"; showList(); return 1; }
	long onTreeRight(FXObject*, FXSelector, void* p) { return console->treeRightClick(p); }
	long onListRight(FXObject*, FXSelector, void* p) { return console->listRightClick(p); }
	long onDouble(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*) { shown = "?"; load(); return 1; }
	long onTick(FXObject*, FXSelector, void*) { load(); getApp()->addTimeout(this, ID_TICK, 5000); return 1; }
	long onFirst(FXObject*, FXSelector, void*);
	long onCmd(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*) { ice2kui::information(this, MBOX_OK, "Info", "%s\n\nNachbau aus Windows %s für ice2k.\nDruckdienst ist CUPS, Freigaben übernimmt Samba.", getTitle().text(), folder ? "2000 Server" : "Server 2003 R2"); return 1; }
private:
	Page page() const { if (folder) return PRINTERS; for (int i = 0; i < PAGES; i++) if (items[i] && items[i] == tree->getCurrentItem()) return (Page)i; return ROOT; }
	bool printerPage() const { const Page p = page(); return p == PRINTERS || (p >= F_ALL && p <= F_BUSY); }
	const Printer* current() const { const int i = list->currentRow() - (folder ? 1 : 0); return printerPage() && i >= 0 && i < (int)rows.size() ? &rows[i] : NULL; }
	void load();
	void showList();
	void menu(FXMenuPane* m, bool item);
};
FXDEFMAP(PrintWindow) PrintWindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, PrintWindow::ID_TREE, PrintWindow::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, PrintWindow::ID_TREE, PrintWindow::onTreeRight),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, PrintWindow::ID_LIST, PrintWindow::onListRight),
	FXMAPFUNC(SEL_DOUBLECLICKED, PrintWindow::ID_LIST, PrintWindow::onDouble),
	FXMAPFUNC(SEL_COMMAND, PrintWindow::ID_REFRESH, PrintWindow::onRefresh),
	FXMAPFUNC(SEL_COMMAND, PrintWindow::ID_ABOUT, PrintWindow::onAbout),
	FXMAPFUNC(SEL_TIMEOUT, PrintWindow::ID_TICK, PrintWindow::onTick),
	FXMAPFUNC(SEL_CHORE, PrintWindow::ID_FIRST, PrintWindow::onFirst),
	FXMAPFUNCS(SEL_COMMAND, PrintWindow::ID_ADD, PrintWindow::ID_PROPS, PrintWindow::onCmd),
};
FXIMPLEMENT(PrintWindow, FXMainWindow, PrintWindowMap, ARRAYNUMBER(PrintWindowMap))

static const char* folderTitle() { return ice2kedition::tools() >= ice2kedition::Srv03 ? "Drucker und Faxgeräte" : "Drucker"; }
static const char* addText() { return ice2kedition::tools() >= ice2kedition::Srv03 ? "Drucker hinzufügen" : "Neuer Drucker"; }

PrintWindow::PrintWindow(FXApp* a, bool f) : FXMainWindow(a, f ? folderTitle() : "Druckverwaltung", NULL, NULL, DECOR_ALL, 0,0, f ? 560 : 860, f ? 360 : 480), folder(f) {
	const unsigned char* const S[] = { resico_prn16, resico_prn_def16, resico_prn_share16, resico_prn_defshare16 };
	const unsigned char* const B[] = { resico_prn32, resico_prn_def32, resico_prn_share32, resico_prn_defshare32 };
	for (int i = 0; i < 4; i++) { small[i] = png(a, S[i]); big[i] = png(a, B[i]); }
	add16 = png(a, resico_prn_add16); add32 = png(a, resico_prn_add32);
	icoFolder = png(a, resico_prn_folder); icoServer = png(a, resico_prn_server); icoDoc = png(a, resico_prn_doc);
	setMiniIcon(small[0]);
	setIcon(new FXGIFIcon(a, resico_prn_32));
	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	console->canConnect = true;
	console->treeMenu = [this](FXMenuPane* m) { menu(m, false); };
	console->listMenu = [this](FXMenuPane* m) { menu(m, true); };
	FXMenuBar* bar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	new FXMenuTitle(bar, folder ? "&Datei" : "V&organg", NULL, console->actionMenu());
	new FXMenuTitle(bar, "&Ansicht", NULL, console->viewPane());
	FXMenuPane* help = new FXMenuPane(this);
	new FXMenuTitle(bar, "&?", NULL, help);
	new FXMenuCommand(help, "&Info", NULL, this, ID_ABOUT);
	FXToolBar* tools = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
	console->toolbar(tools);
	new FXToolTip(a);
	status = new FXLabel(this, " ", NULL, FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);
	FXSplitter* sp = new FXSplitter(this, LAYOUT_FILL_X | LAYOUT_FILL_Y | SPLITTER_TRACKING);
	FXPacker* tf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,240,0, 0,0,0,0);
	tree = new FXTreeList(tf, this, ID_TREE, LAYOUT_FILL_X | LAYOUT_FILL_Y | TREELIST_SHOWS_BOXES | TREELIST_SHOWS_LINES | TREELIST_BROWSESELECT | TREELIST_ROOT_BOXES);
	FXPacker* lf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(lf, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	console->attach(tree, tf, list);
	console->part("Standardsym&bolleiste", tools);
	console->part("&Statusleiste", status);
	auto node = [&](Page p, Page parent, const FXString& t, FXIcon* i) { items[p] = tree->appendItem(p == ROOT ? NULL : items[parent], t, i, i); };
	node(ROOT, ROOT, getTitle(), small[0]);
	if (folder) { tf->hide(); tools->hide(); return; }
	char host[256] = "server";
	snprintf(host, sizeof(host), "%s", remote::hostname().c_str());
	node(FILTERS, ROOT, "Benutzerdefinierte Druckerfilter", icoFolder);
	node(F_ALL, FILTERS, "Alle Drucker", small[0]);
	node(F_BAD, FILTERS, "Nicht bereite Drucker", small[0]);
	node(F_BUSY, FILTERS, "Drucker mit Druckaufträgen", small[0]);
	node(SERVERS, ROOT, "Druckserver", icoFolder);
	node(SERVER, SERVERS, FXString(host) + (remote::active() ? "" : " (lokal)"), icoServer);
	node(DRIVERS, SERVER, "Treiber", icoFolder);
	node(FORMS_, SERVER, "Formulare", icoFolder);
	node(PORTS, SERVER, "Anschlüsse", icoFolder);
	node(PRINTERS, SERVER, "Drucker", small[0]);
	for (Page p : { ROOT, FILTERS, SERVERS, SERVER }) tree->expandTree(items[p]);
}

void PrintWindow::create() {
	FXMainWindow::create();
	FXTreeItem* t = folder ? items[ROOT] : items[PRINTERS];
	tree->setCurrentItem(t);
	tree->selectItem(t);
	if (folder) list->setViewMode(mmc::List::BIG_ICONS);
	shown = "?";
	load();
	show(PLACEMENT_SCREEN);
	getApp()->addChore(this, ID_FIRST);
	getApp()->addTimeout(this, ID_TICK, 5000);
}

long PrintWindow::onFirst(FXObject*, FXSelector, void*) {
	svcprompt::Service s;
	s.caption = TITLE.text();
	s.what = "Der Druckdienst (CUPS)";
	s.unit = "cups";
	s.pkgs = { "cups", "cups-client", "cups-filters" };
	s.missingHint = "Ohne ihn kann dieser Server nicht drucken.";
	svcprompt::ensure(this, s, [](const std::vector<std::string>& a, std::string& out) { return sysrun::run(a, out, true); }, g_haveRoot, [this](const char* t) { status->setText(t); });
	shown = "?";
	load();
	return 1;
}

void PrintWindow::load() {
	error.clear();
	prn::printers(all, error);
	const auto s = prn::shares(sambaConf());
	for (auto& p : all) { const auto i = s.find(p.name); if (i != s.end()) p.share = i->second; }
	std::string now = error;
	for (auto& p : all) now += p.name + "\t" + p.comment + "\t" + p.location + "\t" + p.model + "\t" + p.uri + "\t" + p.share + "\t" + std::to_string(p.jobs) + prn::statusText(p) + (p.standard ? "*" : "") + "\n";
	if (now == shown) return;
	showList();
	shown = now;
}

void PrintWindow::showList() {
	const Page p = page();
	const Printer* c = current();
	const std::string keep = c ? c->name : "";
	while (list->getNumHeaders() > 0) list->removeHeader(0);
	list->clearItems();
	rows.clear();
	auto head = [&](std::initializer_list<std::pair<const char*, int> > v) { for (auto& x : v) list->appendHeader(x.first, NULL, x.second); };
	auto children = [&](std::initializer_list<Page> v) { head({ { "Name", 300 } }); for (Page x : v) list->appendItem(items[x]->getText(), items[x]->getClosedIcon(), items[x]->getClosedIcon()); };
	FXString s = " ";
	if (printerPage()) {
		if (folder) head({ { "Name", 150 }, { "Dokumente", 70 }, { "Status", 130 }, { "Kommentar", 150 }, { "Standort", 110 }, { "Modell", 180 } });
		else head({ { "Druckername", 140 }, { "Warteschlangenstatus", 130 }, { "Aufträge in der Warteschlange", 90 }, { "Freigabename", 100 }, { "Treibername", 190 }, { "Anschluss", 110 }, { "Standort", 110 } });
		if (folder) list->appendItem(addText(), add32, add16);
		for (auto& x : all) {
			if (p == F_BAD && x.state != 5 && x.accepting && prn::reasonText(x.reasons).empty()) continue;
			if (p == F_BUSY && !x.jobs) continue;
			const int i = (x.standard ? 1 : 0) + (x.share.empty() ? 0 : 2);
			const FXString n = fx(std::to_string(x.jobs));
			list->appendItem(folder ? fx(x.name) + "\t" + n + "\t" + fx(prn::statusText(x)) + "\t" + fx(x.comment) + "\t" + fx(x.location) + "\t" + fx(x.model)
				: fx(x.name) + "\t" + fx(prn::statusText(x)) + "\t" + n + "\t" + fx(x.share) + "\t" + fx(x.model) + "\t" + fx(prn::portName(x.uri)) + "\t" + fx(x.location), big[i], small[i]);
			if (x.name == keep) list->selectRow((int)rows.size() + (folder ? 1 : 0));
			rows.push_back(x);
		}
		s = " " + fx(std::to_string(rows.size())) + " Drucker";
	} else if (p == ROOT) children({ FILTERS, SERVERS });
	else if (p == FILTERS) children({ F_ALL, F_BAD, F_BUSY });
	else if (p == SERVERS) children({ SERVER });
	else if (p == SERVER) children({ DRIVERS, FORMS_, PORTS, PRINTERS });
	else if (p == FORMS_) { head({ { "Formularname", 200 }, { "Papiergröße", 160 } }); for (int i = 0; i < FORM_COUNT; i++) list->appendItem(FXString(FORMS[i][0]) + "\t" + FORMS[i][1], icoDoc, icoDoc); }
	else {
		std::map<std::string, std::string> m;
		for (auto& x : all) { std::string& t = m[p == PORTS ? x.uri : x.model]; t += (t.empty() ? "" : ", ") + x.name; }
		if (p == PORTS) head({ { "Anschlussname", 150 }, { "Beschreibung", 220 }, { "Drucker", 170 }, { "Adresse", 240 } }); else head({ { "Treibername", 320 }, { "Drucker", 220 } });
		for (auto& x : m) list->appendItem(p == PORTS ? fx(prn::portName(x.first)) + "\t" + fx(prn::portType(x.first)) + "\t" + fx(x.second) + "\t" + fx(x.first) : fx(x.first.empty() ? "(ohne Treiber)" : x.first) + "\t" + fx(x.second), small[0], small[0]);
	}
	status->setText(error.empty() ? s : " " + fx(error));
}

void PrintWindow::menu(FXMenuPane* m, bool item) {
	if (!item || (folder && list->currentRow() == 0)) {
		const Page p = page();
		if (folder && item) new FXMenuCommand(m, "Ö&ffnen", NULL, this, ID_ADD);
		else if (printerPage() || p == SERVER) new FXMenuCommand(m, FXString("&") + addText() + "...", NULL, this, ID_ADD);
		if (folder || p == SERVER) new FXMenuCommand(m, folder ? "Ser&vereigenschaften" : "&Eigenschaften", NULL, this, ID_SERVERPROPS);
		return;
	}
	const Printer* c = current();
	if (!c) return;
	new FXMenuCommand(m, folder ? "Ö&ffnen" : "Druckerwarteschlange ö&ffnen...", NULL, this, ID_OPEN);
	FXMenuCheck* k = new FXMenuCheck(m, "Als &Standarddrucker definieren", this, ID_DEFAULT);
	k->setCheck(c->standard);
	new FXMenuCommand(m, "Druckeinstellun&gen...", NULL, this, ID_PREFS);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, c->state == 5 ? "Druckvorgang f&ortsetzen" : "Drucker an&halten", NULL, this, ID_PAUSE);
	new FXMenuCommand(m, c->accepting ? "&Keine neuen Aufträge annehmen" : "&Wieder Aufträge annehmen", NULL, this, ID_ACCEPT_JOBS);
	new FXMenuCommand(m, "Alle Druckaufträge a&bbrechen", NULL, this, ID_PURGE);
	new FXMenuSeparator(m);
	new FXMenuCommand(m, "F&reigabe...", NULL, this, ID_SHARE);
	new FXMenuCommand(m, "&Testseite drucken", NULL, this, ID_TEST);
	if (folder) new FXMenuCommand(m, "Ser&vereigenschaften", NULL, this, ID_SERVERPROPS);
	new FXMenuCommand(m, "&Löschen", NULL, this, ID_DELETE);
	new FXMenuCommand(m, "U&mbenennen", NULL, this, ID_RENAME);
	new FXMenuCommand(m, "&Eigenschaften", NULL, this, ID_PROPS);
}

long PrintWindow::onDouble(FXObject*, FXSelector, void*) {
	if (folder && list->currentRow() == 0) return onCmd(NULL, FXSEL(SEL_COMMAND, ID_ADD), NULL);
	if (current()) return onCmd(NULL, FXSEL(SEL_COMMAND, ID_OPEN), NULL);
	if (list->currentRow() >= 0) { FXString t = list->rowText(list->currentRow()); console->openChild(t.section('\t', 0)); }
	return 1;
}

long PrintWindow::onCmd(FXObject*, FXSelector sel, void*) {
	const FXuint cmd = FXSELID(sel);
	if (cmd == ID_ADD) { std::string n; addPrinter(this, all, n); }
	else if (cmd == ID_SERVERPROPS) serverProperties(this, all);
	else {
		const Printer* c = current();
		if (!c) return 1;
		const Printer p = *c;         // load() baut die Liste neu auf
		switch (cmd) {
		case ID_OPEN: {
			char self[1024];
			const ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
			remote::exportEnv();
			if (n > 0) sysrun::detach({ std::string(self, n), "--queue", p.name });
			for (const char* e : { "ICE2K_COMPUTER", "ICE2K_COMPUTER_HOST", "ICE2K_COMPUTER_ROOT" }) unsetenv(e);
			return 1;
		}
		case ID_DEFAULT: makeDefault(this, p); break;
		case ID_PREFS: printerDefaults(this, p.name); break;
		case ID_PAUSE: togglePause(this, p); break;
		case ID_ACCEPT_JOBS: toggleAccept(this, p); break;
		case ID_PURGE: purge(this, p); break;
		case ID_SHARE: printerProperties(this, p, all, 1); break;
		case ID_TEST: testPage(this, p.name); break;
		case ID_DELETE: deletePrinter(this, p); break;
		case ID_RENAME: { FXString n = fx(p.name); if (mmc::askText(this, "Umbenennen", "Neuer Name:", n)) renamePrinter(this, p, all, n.text()); break; }
		case ID_PROPS: printerProperties(this, p, all, 0); break;
		}
	}
	load();
	return 1;
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	bool folder = ice2kedition::tools() < ice2kedition::Srv03R2;
	std::string queue;
	for (int i = 1; i < argc; i++) {
		if (!strcmp(argv[i], "--folder")) folder = true;
		else if (!strcmp(argv[i], "--console")) folder = false;
		else if (!strcmp(argv[i], "--queue") && i + 1 < argc) queue = argv[++i];
	}
	FXApp app("Printmgr", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	g_haveRoot = sysrun::run({ "true" }, true) == 0;
	if (queue.empty()) new PrintWindow(&app, folder); else new QueueWindow(&app, queue);
	app.create();
	return app.run();
}
