// mmc3.h -- Konsole im Aufbau der MMC 3.0 (ab Windows Server 2008): links der
// Baum, in der Mitte eine Liste oder eine Übersichtsseite, rechts "Aktionen".
//
// Ein Programm legt nur Knoten an. Jeder Knoten sagt, was er zeigt (show) und
// was man mit ihm tun kann (acts); daraus entstehen Aktionsbereich, Menü
// "Aktion" und Kontextmenü:
//
//   mmc3::Window w(&app, "Failovercluster-Manager", icon32, icon16);
//   int n = w.add(0, "Knoten", icon, [&] { ... w.table(...); w.row(...); },
//                 [&] { return mmc3::Acts{ { "Knoten hinzufügen...", [&] { ... } } }; });
#pragma once

#include <fx.h>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "../mmc/mmc.h"
#include "../ui/dlg.h"

namespace mmc3 {

struct Act {
	std::string text;                     // "-": Trennlinie
	std::function<void()> run = nullptr;
	bool on = true;
	const unsigned char* icon = NULL;     // PNG, 16x16
	std::vector<Act> sub = {};
};
typedef std::vector<Act> Acts;
typedef std::vector<std::pair<std::string, std::string> > Facts;
typedef std::vector<std::pair<const char*, int> > Columns;

FXIcon* pngIcon(const unsigned char* png);
// Bricht Text auf die angegebene Breite in Bildpunkten um.
FXString wrap(const std::string& text, int width, FXFont* font = NULL);
// Führt fn im Hintergrund aus und zeigt nach kurzer Zeit einen Balken.
void work(FXWindow* owner, const std::string& what, std::function<void()> fn);

// ---------------------------------------------------------------------
// Abfragen
// ---------------------------------------------------------------------
struct Field {
	enum Kind { TEXT, SECRET, CHECK, FILE, CHOICE, FIXED, LINES };
	std::string key, label, value = "";   // CHECK: "1" oder ""
	Kind kind = TEXT;
	std::vector<std::pair<std::string, std::string> > choices = {};   // Wert, Beschriftung
};
typedef std::map<std::string, std::string> Values;
// Felder auf einer Seite eines Assistenten oder Dialogs anlegen; read() liest sie.
class Fields {
	struct Item { Field f; FXWindow* w; };
	std::vector<Item> items;
	std::vector<std::unique_ptr<ice2kui::Act> > acts;
public:
	void build(FXComposite* parent, const std::vector<Field>& fields, int labelWidth = 0);
	Values read() const;
	std::string get(const std::string& key) const;
	void set(const std::string& key, const std::string& value);
	FXWindow* widget(const std::string& key) const;
};
bool form(FXWindow* owner, const std::string& title, const std::string& intro, const std::vector<Field>& fields, Values& out,
          std::function<std::string(const Values&)> check = nullptr);
bool ask(FXWindow* owner, const std::string& title, const std::string& question);
void tell(FXWindow* owner, const std::string& title, const std::string& text);
void fail(FXWindow* owner, const std::string& title, const std::string& text);
// Verlangt, dass jemand den Namen genau abschreibt.
bool typed(FXWindow* owner, const std::string& title, const std::string& warning, const std::string& expected);
// Langer Text zum Lesen; mit okText auch zum Zustimmen.
bool report(FXWindow* owner, const std::string& title, const std::string& intro, const std::string& text, const char* okText = NULL);

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
class Window : public FXMainWindow {
	FXDECLARE(Window)
public:
	enum { ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_BUILD, ID_REFRESH, ID_ABOUT, ID_TREEACT, ID_ROWACT = ID_TREEACT + 300, ID_END = ID_ROWACT + 300 };

	Window(FXApp* a, const FXString& title, const unsigned char* icon32, const unsigned char* icon16, int w = 1000, int h = 620);
	virtual ~Window();
	virtual void create();

	// --- Baum ---
	int add(int parent, const std::string& text, const unsigned char* png, std::function<void()> show, std::function<Acts()> acts = nullptr);
	void rename(int node, const std::string& text);
	void clear(int node);                 // Unterknoten entfernen
	void choose(int node);
	void expand(int node);
	int current() const;
	std::string label(int node) const;
	void show();                          // Mitte und Aktionen neu aufbauen
	void refreshActions();                // nur die Aktionen

	// --- Mitte: Liste (in show() eines Knotens aufrufen) ---
	mmc::List* table(const std::string& heading, const Columns& columns, const std::string& intro = "");
	int row(const std::vector<std::string>& cells, const unsigned char* png = NULL);
	int selected() const;
	std::function<Acts(int)> rowActs;     // gelten bis zum nächsten Knoten
	std::function<std::string(int)> rowName;
	std::function<void(int)> rowOpen;     // Doppelklick; sonst die erste Aktion "Eigenschaften"
	std::function<Facts(int)> rowFacts;   // Einzelheiten unter der Liste
	void facts(const std::string& heading, const Facts& f);

	// --- Mitte: Übersichtsseite ---
	void page(const std::string& heading, const std::string& intro = "", const unsigned char* png32 = NULL);
	// Kasten mit Überschrift, links Inhalt, rechts Verweise
	FXVerticalFrame* section(const std::string& title, const Acts& links = Acts());
	void lines(FXComposite* p, const Facts& f);
	void note(FXComposite* p, const std::string& text, bool warning = false);
	void output(FXComposite* p, const std::string& text, int height = 150);
	void link(FXComposite* p, const Act& a);

	void plain();                         // nur die Seite: ohne Baum, Aktionen und Menü
	bool secondary = false;               // Schließen beendet nur dieses Fenster
	void status(const std::string& text);
	std::function<void()> reload;         // "Aktualisieren": Daten neu lesen
	std::string about;                    // Text für "Info"
	std::function<bool()> mayClose;
	mmc::Console* mmc() { return console; }

	long onTree(FXObject*, FXSelector, void*);
	long onTreeMenu(FXObject*, FXSelector, void*);
	long onList(FXObject*, FXSelector, void*);
	long onListMenu(FXObject*, FXSelector, void*);
	long onOpen(FXObject*, FXSelector, void*);
	long onBuild(FXObject*, FXSelector, void*);
	long onRefresh(FXObject*, FXSelector, void*);
	long onAbout(FXObject*, FXSelector, void*);
	long onAct(FXObject*, FXSelector, void*);
	long onClose(FXObject*, FXSelector, void*);
protected:
	Window() {}
private:
	struct Node { int parent; FXTreeItem* item; std::function<void()> show; std::function<Acts()> acts; };
	std::map<int, Node> nodes;
	int next = 0, shown = -1, rows = 0;
	FXTreeList* tree = NULL;
	mmc::List* list = NULL;
	mmc::Console* console = NULL;
	FXSwitcher* middle = NULL;
	std::vector<FXWindow*> frame;         // alles außer der Mitte
	FXVerticalFrame *pageBox = NULL, *actions = NULL, *lower = NULL;
	FXScrollWindow *pageScroll = NULL, *actionScroll = NULL;
	FXLabel *heading = NULL, *intro = NULL, *lowerHead = NULL, *state = NULL;
	FXMatrix* lowerFacts = NULL;
	FXFont *bold = NULL, *big = NULL;
	std::unique_ptr<FXMenuPane> popup;
	std::deque<std::unique_ptr<ice2kui::Act> > kept;
	bool building = false;
	unsigned drawn = 0;

	void menu(FXMenuPane* m, const Acts& a, FXuint& id);
	void factGrid(FXMatrix* m, const Facts& f, FXColor back, int width);
	bool find(const Acts& a, int& n, Act& out) const;
	Acts nodeActs() const;
	Acts listActs() const;
};

} // namespace mmc3
