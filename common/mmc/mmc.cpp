// mmc.cpp -- siehe mmc.h

#include "mmc.h"
#include "mmcicons.h"
#include "sortkey.h"
#include "../ui/msgbox.h"
#include "../remote/connect.h"

#include <FXGIFIcon.h>
#include <fxkeys.h>
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/wait.h>
#include <unistd.h>

namespace mmc {

// ---------------------------------------------------------------------
// Liste
// ---------------------------------------------------------------------

namespace {

class Item : public FXIconItem {
public:
	int row;
	Item(const FXString& text, FXIcon* big, FXIcon* mini, void* ptr, int row_)
		: FXIconItem(text, big, mini, ptr), row(row_) {}
	virtual void drawDetails(const FXIconList* list, FXDC& dc, FXint x, FXint y, FXint w, FXint h) const;
};

// FOX zeichnet Spalte 0 immer ganz links und in Spalten der Breite 0 noch
// "..." -- für umgeordnete oder ausgeblendete Spalten zeichnen wir selbst.
void Item::drawDetails(const FXIconList* iconList, FXDC& dc, FXint x, FXint y, FXint w, FXint h) const {
	const List* list = static_cast<const List*>(iconList);
	bool plain = true;
	for (FXint i = 0; i < list->getNumHeaders(); i++)
		if (list->getHeaderSize(i) <= 0 || list->columnAt(i) != i) plain = false;
	if (plain) { FXIconItem::drawDetails(iconList, dc, x, y, w, h); return; }

	FXFont* font = list->getFont();
	if (isSelected()) {
		dc.setForeground(list->getSelBackColor());
		dc.fillRectangle(x, y, w, h);
	}
	if (FXIconItem::hasFocus()) dc.drawFocusRectangle(x + 1, y + 1, w - 2, h - 2);
	const FXIcon* icon = miniIcon;
	const FXint dots = font->getTextWidth("...", 3);
	FXint left = x;
	for (FXint i = 0; i < list->getNumHeaders(); i++) {
		const FXint width = list->getHeaderSize(i), column = list->columnAt(i);
		if (width <= 0) continue;
		FXint tx = left + 3, room = width - 6;
		if (column == 0 && icon) {
			dc.drawIcon(icon, left + 2, y + (h - icon->getHeight()) / 2);
			tx += icon->getWidth() + 3;
			room -= icon->getWidth() + 3;
		}
		left += width;
		FXString text = label.section('\t', column);
		if (text.empty() || room <= 0) continue;
		if (font->getTextWidth(text) > room) {
			while (!text.empty() && font->getTextWidth(text) + dots > room) text.trunc(text.dec(text.length()));
			text += "...";
		}
		dc.setFont(font);
		dc.setForeground(!isEnabled() ? makeShadowColor(list->getBackColor())
		                 : isSelected() ? list->getSelTextColor() : list->getTextColor());
		dc.drawText(tx, y + (h - font->getFontHeight()) / 2 + font->getFontAscent(), text);
	}
}

// FOX übergibt der Vergleichsfunktion nur die beiden Einträge.
int g_sortCol = 0;
bool g_sortDesc = false;

FXint compareItems(const FXIconItem* a, const FXIconItem* b) {
	int c = compareText(a->getText().section('\t', g_sortCol).text(), b->getText().section('\t', g_sortCol).text());
	if (g_sortDesc) c = -c;
	// FOX sortiert nicht stabil: bei Gleichstand gilt die Reihenfolge des Programms.
	if (!c) c = static_cast<const Item*>(a)->row - static_cast<const Item*>(b)->row;
	return c;
}

} // namespace

List::List(FXComposite* p, FXObject* tgt, FXSelector sel, FXuint opts)
	: FXIconList(p, tgt, sel, opts | ICONLIST_DETAILED | ICONLIST_BROWSESELECT) {}

FXIconItem* List::createItem(const FXString& text, FXIcon* big, FXIcon* mini, void* ptr) {
	// FOX teilt beim Einfügen in eine Symbolansicht durch die Zeilenzahl; die ist
	// vor dem ersten layout() und bei leerer Liste 0.
	if (nrows < 1) nrows = 1;
	if (ncols < 1) ncols = 1;
	if (getNumItems() == 0) { nextRow = 0; autoSelected = true; }
	unsorted = true;
	changes++;
	return new Item(text, big, mini, ptr, nextRow++);
}

int List::indexOf(int row) const {
	for (FXint i = 0; i < getNumItems(); i++)
		if (static_cast<Item*>(getItem(i))->row == row) return i;
	return -1;
}

int List::rowAt(FXint x, FXint y) const {
	FXint i = getItemAt(x, y);
	return i < 0 ? -1 : static_cast<Item*>(getItem(i))->row;
}

int List::currentRow() const {
	FXint i = getCurrentItem();
	if (autoSelected || i < 0 || i >= getNumItems() || !isItemSelected(i)) return -1;
	return static_cast<Item*>(getItem(i))->row;
}

std::vector<int> List::selectedRows() const {
	std::vector<int> v;
	if (!autoSelected) for (FXint i = 0; i < getNumItems(); i++) if (isItemSelected(i)) v.push_back(static_cast<Item*>(getItem(i))->row);
	return v;
}

void List::selectRow(int row) {
	int i = indexOf(row);
	if (i < 0) return;
	autoSelected = false;
	setCurrentItem(i);
	selectItem(i);
	makeItemVisible(i);
}

void List::setRowIcon(int row, FXIcon* icon) {
	const int i = indexOf(row);
	if (i < 0) return;
	setItemBigIcon(i, icon);
	setItemMiniIcon(i, icon);
}
void List::markRow(int row) {
	int i = indexOf(row);
	if (i < 0) return;
	autoSelected = false;
	selectItem(i);
}

void List::deselect() { autoSelected = false; killSelection(); }

FXString List::rowText(int row) const {
	int i = indexOf(row);
	return i < 0 ? FXString() : getItemText(i);
}

std::string List::signature() const {
	std::string s;
	for (FXint i = 0; i < getNumHeaders(); i++) s += std::string(getHeaderText(i).text()) + "\t";
	return s;
}

List::View* List::view() { captureHeaders(); return getNumHeaders() ? &views[viewKey] : NULL; }
const List::View* List::view() const {
	auto it = views.find(viewKey);
	return it == views.end() ? NULL : &it->second;
}

int List::sortColumn() const { const View* v = view(); return v ? v->sortCol : -1; }
bool List::sortDescending() const { const View* v = view(); return v && v->descending; }

void List::sortBy(int column) {
	View* v = view();
	if (!v || column < 0 || column >= columnCount()) return;
	v->descending = v->sortCol == column && !v->descending;
	v->sortCol = column;
	unsorted = true;
	applyView();
}

// Hat das Programm die Köpfe neu angelegt, ist das der neue Ausgangszustand.
void List::captureHeaders() {
	const std::string now = signature();
	if (now == arranged && now.size() && (int)order.size() == getNumHeaders()) return;
	viewKey = arranged = now;
	baseText.clear();
	baseSize.clear();
	order.clear();
	for (FXint i = 0; i < getNumHeaders(); i++) {
		baseText.push_back(getHeaderText(i));
		baseSize.push_back(getHeaderSize(i));
		order.push_back(i);
	}
}

void List::rememberWidths() {
	View* v = view();
	if (!v) return;
	v->width.assign(columnCount(), 0);
	for (FXint i = 0; i < getNumHeaders(); i++) v->width[columnAt(i)] = getHeaderSize(i);
}

bool List::columnShown(int column) const {
	for (FXint i = 0; i < getNumHeaders(); i++) if (columnAt(i) == column) return getHeaderSize(i) > 0;
	return false;
}

std::vector<int> List::shownColumns() const {
	std::vector<int> r;
	for (FXint i = 0; i < getNumHeaders(); i++) if (getHeaderSize(i) > 0) r.push_back(columnAt(i));
	return r;
}

void List::setShownColumns(const std::vector<int>& columns) {
	View* v = view();
	if (!v) return;
	std::vector<int> width = v->width.empty() ? baseSize : v->width;
	std::vector<int> next;
	for (int c : columns) if (c >= 0 && c < columnCount() && std::find(next.begin(), next.end(), c) == next.end()) next.push_back(c);
	const size_t shown = next.size();
	for (size_t i = 0; i < shown; i++) if (width[next[i]] <= 0) width[next[i]] = std::max(baseSize[next[i]], 40);
	for (int c = 0; c < columnCount(); c++)
		if (std::find(next.begin(), next.end(), c) == next.end()) { next.push_back(c); width[c] = 0; }
	v->order = next;
	v->width = width;
	recalc();
	applyView();
}

void List::resetColumns() {
	View* v = view();
	if (!v) return;
	v->order.clear();
	for (int c = 0; c < columnCount(); c++) v->order.push_back(c);
	v->width = baseSize;
	recalc();
	applyView();
}

// Nach jeder Änderung an Köpfen oder Einträgen: gemerkte Breiten,
// Reihenfolge, Pfeil und Sortierung wieder herstellen.
void List::applyView() {
	if (applying) return;   // makeItemVisible() ruft wieder layout() auf
	applying = true;
	if (View* v = view()) {
		if (!v->order.empty() && v->order != order) {
			order = v->order;
			for (FXint i = 0; i < getNumHeaders(); i++) setHeaderText(i, baseText[order[i]]);
			arranged = signature();
			update();
		}
		if (!v->width.empty())
			for (FXint i = 0; i < getNumHeaders(); i++)
				if (getHeaderSize(i) != v->width[order[i]]) setHeaderSize(i, v->width[order[i]]);
		for (FXint i = 0; i < getNumHeaders(); i++) {
			FXbool dir = order[i] != v->sortCol ? MAYBE : v->descending ? FALSE : TRUE;
			if (getHeader()->getArrowDir(i) != dir) getHeader()->setArrowDir(i, dir);
		}
		if (unsorted && v->sortCol >= 0) {
			const int row = currentRow();
			g_sortCol = v->sortCol;
			g_sortDesc = v->descending;
			setSortFunc(compareItems);
			sortItems();
			// Der Fokus von FOX kann nach dem Umordnen woanders liegen.
			if (row >= 0 && currentRow() != row) selectRow(row);
			else if (row >= 0) makeItemVisible(getCurrentItem());
			update();
		}
	}
	unsorted = false;
	if (autoSelected) { autoSelected = false; killSelection(); }
	applying = false;
}

void List::layout() {
	applyView();
	FXIconList::layout();
}

void List::setViewMode(ViewMode m) {
	mode = m;
	FXuint style = getListStyle() & ~(ICONLIST_BIG_ICONS | ICONLIST_MINI_ICONS | ICONLIST_COLUMNS | ICONLIST_AUTOSIZE);
	if (m == BIG_ICONS) style |= ICONLIST_BIG_ICONS | ICONLIST_COLUMNS;
	if (m == SMALL_ICONS) style |= ICONLIST_MINI_ICONS | ICONLIST_COLUMNS | ICONLIST_AUTOSIZE;
	if (m == LIST) style |= ICONLIST_MINI_ICONS | ICONLIST_AUTOSIZE;
	setListStyle(style);
	recalc();
}

std::vector<int> List::displayedRows() const {
	std::vector<int> v;
	for (FXint i = 0; i < getNumItems(); i++) v.push_back(static_cast<Item*>(getItem(i))->row);
	return v;
}

std::string List::exportText(bool csv) const {
	auto field = [&](const FXString& v) -> std::string {
		std::string t = v.text();
		if (!csv) return t;
		std::string q = "\"";
		for (char c : t) { if (c == '"') q += '"'; q += c; }
		return q + "\"";
	};
	auto line = [&](std::function<FXString(FXint)> cell) {
		std::string l;
		bool first = true;
		for (int c : shownColumns()) {
			if (!first) l += csv ? "," : "\t";
			first = false;
			l += field(cell(c));
		}
		return l + "\r\n";
	};
	std::string out = line([&](FXint c) { return columnName(c); });
	for (FXint i = 0; i < getNumItems(); i++) {
		FXString text = getItemText(i);
		out += line([&](FXint c) { return text.section('\t', c); });
	}
	return out;
}

void List::setCurrentItem(FXint index, FXbool notify) {
	const FXint before = getCurrentItem();
	if (!notify || (getListStyle() & (ICONLIST_EXTENDEDSELECT | ICONLIST_SINGLESELECT | ICONLIST_BROWSESELECT | ICONLIST_MULTIPLESELECT)) != ICONLIST_BROWSESELECT) { FXIconList::setCurrentItem(index, notify); return; }
	const bool was = index >= 0 && index < getNumItems() && isItemSelected(index);
	FXIconList::setCurrentItem(index, FALSE);   // markiert die Zeile gleich mit, ohne es zu melden
	const FXint now = getCurrentItem();
	if (now == before) return;
	if (target && now >= 0 && !was && isItemSelected(now)) target->tryHandle(this, FXSEL(SEL_SELECTED, message), (void*)(FXival)now);
	if (target) target->tryHandle(this, FXSEL(SEL_CHANGED, message), (void*)(FXival)now);
}

long List::handle(FXObject* sender, FXSelector sel, void* ptr) {
	if (FXSELID(sel) == ID_HEADER_CHANGE) {
		if (FXSELTYPE(sel) == SEL_COMMAND) { sortBy(columnAt((FXint)(FXival)ptr)); return 1; }
		if (FXSELTYPE(sel) == SEL_CHANGED || FXSELTYPE(sel) == SEL_CLICKED) {
			long r = FXIconList::handle(sender, sel, ptr);
			rememberWidths();
			return r;
		}
	}
	// Alt+Eingabe sind die Eigenschaften, nicht der Doppelklick.
	if (FXSELTYPE(sel) == SEL_KEYPRESS && (((FXEvent*)ptr)->state & ALTMASK)) return 0;
	return FXIconList::handle(sender, sel, ptr);
}

// ---------------------------------------------------------------------
// Menü, das beim Aufklappen neu aufgebaut wird
// ---------------------------------------------------------------------

namespace {
void clearPane(FXMenuPane* pane, std::vector<FXMenuPane*>& subs) {
	while (FXWindow* c = pane->getFirst()) delete c;
	for (FXMenuPane* s : subs) delete s;
	subs.clear();
}
} // namespace

// Menü, in dem der unterstrichene Buchstabe allein genügt. FOX verlangt auch
// im offenen Menü Alt dazu.
struct Letter : FXMenuCaption {   // der unterstrichene Buchstabe ist in FOX nicht öffentlich
	static FXuint of(FXMenuCaption* c) { return (c->*(&Letter::hotkey)) & 0xffff; }
};

class Pane : public FXMenuPane {
public:
	Pane(FXWindow* owner) : FXMenuPane(owner) {}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		const FXuint type = FXSELTYPE(sel);
		if (type == SEL_KEYPRESS || type == SEL_KEYRELEASE) {
			FXEvent ev = *(FXEvent*)p;
			if (!(ev.state & (ALTMASK | CONTROLMASK)) && ev.code > ' ' && ev.code < 0x100) {
				// Mehrere Befehle mit demselben Buchstaben: wie unter Windows
				// nur weiterspringen, ausgelöst wird mit der Eingabetaste.
				std::vector<FXWindow*> same;
				for (FXWindow* w = getFirst(); w; w = w->getNext()) {
					FXMenuCaption* c = dynamic_cast<FXMenuCaption*>(w);
					if (c && c->shown() && c->isEnabled() && Letter::of(c) == (FXuint)(ev.code >= 'A' && ev.code <= 'Z' ? ev.code + 32 : ev.code)) same.push_back(w);
				}
				if (same.size() > 1) {
					if (type == SEL_KEYRELEASE) return 1;
					size_t next = 0;
					for (size_t i = 0; i < same.size(); i++) if (same[i] == getFocus()) next = (i + 1) % same.size();
					same[next]->setFocus();
					return 1;
				}
				ev.state |= ALTMASK;
				if (FXMenuPane::handle(s, sel, &ev)) return 1;
			}
		}
		return FXMenuPane::handle(s, sel, p);
	}
};

FXMenuPane* newMenuPane(FXWindow* owner) { return new Pane(owner); }

class DynamicPane : public Pane {
	Console* con;
	Console::Kind kind;
	std::vector<FXMenuPane*> subs;
public:
	DynamicPane(FXWindow* owner, Console* c, Console::Kind k) : Pane(owner), con(c), kind(k) {}
	virtual void popup(FXWindow* grabto, FXint x, FXint y, FXint w = 0, FXint h = 0) {
		con->sync();
		clearPane(this, subs);
		con->build(kind, this, subs);
		for (FXMenuPane* s : subs) s->create();
		create();
		FXMenuPane::popup(grabto, x, y, w, h);
	}
	virtual ~DynamicPane() { for (FXMenuPane* s : subs) delete s; }
};

// ---------------------------------------------------------------------
// Konsole
// ---------------------------------------------------------------------

Console::Console(FXMainWindow* window, FXSelector refreshSel_, FXSelector aboutSel_)
	: win(window), refreshSel(refreshSel_), aboutSel(aboutSel_) {
	action = new DynamicPane(win, this, ACTION);
	viewp = new DynamicPane(win, this, VIEW);
	FXAccelTable* at = win->getAccelTable();
	auto key = [&](FXuint code, FXuint mods, FXuint id) { at->addAccel(MKUINT(code, mods), this, FXSEL(SEL_COMMAND, id)); };
	key(KEY_F5, 0, ID_REFRESH);
	key(KEY_Delete, 0, ID_DELETE);
	key(KEY_KP_Delete, 0, ID_DELETE);
	key(KEY_F2, 0, ID_RENAME);
	key(KEY_Return, ALTMASK, ID_PROPERTIES);
	key(KEY_KP_Enter, ALTMASK, ID_PROPERTIES);
	key(KEY_Left, ALTMASK, ID_BACK);
	key(KEY_Right, ALTMASK, ID_FORWARD);
	key(KEY_BackSpace, 0, ID_UP);
	key(KEY_w, CONTROLMASK, ID_NEWWINDOW);   // wie in mmc.exe
	key(KEY_Menu, 0, ID_CONTEXTMENU);
	key(KEY_F10, SHIFTMASK, ID_CONTEXTMENU);
}

Console::~Console() {}

void Console::attach(FXTreeList* t, FXWindow* tf, List* l) {
	tree = t;
	treeFrame = tf;
	fixedList = l;
}

void Console::part(const char* name, FXWindow* w) { parts.push_back({ name, w }); }

List* Console::list() const { return activeList ? activeList() : fixedList; }

void Console::toolbar(FXComposite* bar) {
	auto button = [&](const char* tip, const unsigned char* icon, FXuint id) {
		new FXButton(bar, tip, new FXGIFIcon(win->getApp(), icon), this, id,
		             BUTTON_TOOLBAR | FRAME_RAISED | LAYOUT_CENTER_Y, 0,0,0,0, 2,2,2,2);
	};
	auto separator = [&]() { new FXVerticalSeparator(bar, SEPARATOR_GROOVE | LAYOUT_FILL_Y, 0,0,0,0, 3,2,2,2); };
	button("\tZurück", mmcicon_back, ID_BACK);
	button("\tVorwärts", mmcicon_forward, ID_FORWARD);
	separator();
	button("\tNach oben", mmcicon_up, ID_UP);
	button("\tKonsolenstruktur/Favoriten ein-/ausblenden", mmcicon_contree, ID_TREE);
	separator();
	button("\tLöschen", mmcicon_delete, ID_DELETE);
	button("\tEigenschaften", mmcicon_properties, ID_PROPERTIES);
	button("\tAktualisieren", mmcicon_refresh, ID_REFRESH);
	button("\tListe exportieren", mmcicon_export, ID_EXPORT);
	separator();
	button("\tHilfe", mmcicon_help, ID_ABOUT);
}

FXMenuPane* Console::submenu(FXMenuPane* parent, const char* label) {
	FXMenuPane* pane = new Pane(win);
	new FXMenuCascade(parent, label, NULL, pane);
	if (subs) subs->push_back(pane);
	return pane;
}

void Console::fillWindowMenu(FXMenuPane* pane) {
	new FXMenuCommand(pane, "N&eues Fenster\tStrg+W", NULL, this, ID_NEWWINDOW);
}

void Console::fillView(FXMenuPane* pane) {
	new FXMenuCommand(pane, "Spalten &wählen...", NULL, this, ID_COLUMNS);
	new FXMenuSeparator(pane);
	new FXMenuRadio(pane, "&Große Symbole", this, ID_VIEW_BIG);
	new FXMenuRadio(pane, "Kl&eine Symbole", this, ID_VIEW_SMALL);
	new FXMenuRadio(pane, "&Liste", this, ID_VIEW_LIST);
	new FXMenuRadio(pane, "&Details", this, ID_VIEW_DETAILS);
	new FXMenuSeparator(pane);
	if (viewMenu) {
		viewMenu(pane);
		new FXMenuSeparator(pane);
	}
	new FXMenuCommand(pane, "Anpa&ssen...", NULL, this, ID_CUSTOMIZE);
}

static FXString plain(const FXString& label) {
	FXString s = label;
	if (s.length() > 3 && s.right(3) == "...") s.trunc(s.length() - 3);
	return s;
}

int Console::verbOf(const FXString& label) const {
	const FXString s = plain(label);
	if (s == "Löschen") return V_DELETE;
	for (auto& n : deleteNames) if (s == n) return V_DELETE;
	if (s == "Umbenennen") return V_RENAME;
	if (s == "Eigenschaften") return V_PROPERTIES;
	return -1;
}

// Beschriftungen aus mmcndmgr.dll (deutsches Windows 2000 SP4), Texte
// 12469-12488 und 13458-13522.
//
// Kontextmenü bzw. "Vorgang" im Aufbau der MMC: erst die Befehle des
// Snap-Ins, dann Ansicht/Neues Fenster, dann Löschen, Umbenennen,
// Aktualisieren, Liste exportieren, zuletzt Eigenschaften und Hilfe.
void Console::buildAction(FXMenuPane* pane, bool forList) {
	const MenuBuilder& builder = forList ? listMenu : treeMenu;
	if (builder) builder(pane);

	struct Std { FXString text; FXIcon* icon; FXObject* target; FXSelector sel; bool enabled; };
	std::vector<Std> verb[V_COUNT];
	Std refresh = { "A&ktualisieren", NULL, this, ID_REFRESH, true };
	// Standardbefehle herausnehmen; überzählige Trennlinien fallen mit weg.
	bool lastSeparator = true;
	for (FXWindow *w = pane->getFirst(), *next; w; w = next) {
		next = w->getNext();
		if (dynamic_cast<FXMenuSeparator*>(w)) {
			if (lastSeparator) delete w;
			lastSeparator = true;
			continue;
		}
		FXMenuCommand* c = dynamic_cast<FXMenuCommand*>(w);
		int v = c ? verbOf(c->getText()) : -1;
		if (c && plain(c->getText()) == "Aktualisieren") {
			refresh.target = c->getTarget();
			refresh.sel = c->getSelector();
			delete c;
			continue;
		}
		if (v >= 0) {
			static const char* names[V_COUNT] = { "&Löschen", "&Umbenennen", "Eigens&chaften" };
			const FXString p = plain(c->getText());
			bool alias = false;
			for (auto& n : deleteNames) if (n == p) alias = true;
			verb[v].push_back({ alias ? c->getText() : FXString(names[v]), c->getIcon(), c->getTarget(), c->getSelector(), c->isEnabled() != 0 });
			delete c;
			continue;
		}
		lastSeparator = false;
	}
	if (lastSeparator && pane->getLast()) delete pane->getLast();

	auto separator = [&]() { if (pane->getLast()) new FXMenuSeparator(pane); };
	auto add = [&](const Std& s) {
		FXMenuCommand* c = new FXMenuCommand(pane, s.text, s.icon, s.target, s.sel);
		if (!s.enabled) c->disable();
	};
	if (!forList) {
		if (canConnect && tree && (!tree->getCurrentItem() || !tree->getCurrentItem()->getParent())) {
			separator();
			new FXMenuCommand(pane, "&Verbindung mit anderem Computer herstellen...", NULL, this, ID_CONNECT);
		}
		separator();
		if (list()) fillView(submenu(pane, "Ansic&ht"));
		new FXMenuCommand(pane, "N&eues Fenster", NULL, this, ID_NEWWINDOW_HERE);
	}
	separator();
	for (auto& s : verb[V_DELETE]) add(s);
	for (auto& s : verb[V_RENAME]) add(s);
	add(refresh);
	if (!forList && list()) new FXMenuCommand(pane, "Liste e&xportieren...", NULL, this, ID_EXPORT);
	if (!verb[V_PROPERTIES].empty()) {
		separator();
		for (auto& s : verb[V_PROPERTIES]) add(s);
	}
	separator();
	new FXMenuCommand(pane, "Hilfedatei an&zeigen", NULL, this, ID_ABOUT);
}

void Console::build(Kind kind, FXMenuPane* pane, std::vector<FXMenuPane*>& target) {
	std::vector<FXMenuPane*>* before = subs;
	subs = &target;
	if (kind == VIEW) fillView(pane);
	else buildAction(pane, listSide());
	subs = before;
}

// Welche Befehle gibt es gerade? Dazu das Menü auf Probe aufbauen.
Console::State Console::readState() {
	State s;
	FXMenuPane pane(win);
	std::vector<FXMenuPane*> tmp;
	std::vector<FXMenuPane*>* before = subs;
	subs = &tmp;
	const MenuBuilder& builder = listSide() ? listMenu : treeMenu;
	if (builder) builder(&pane);
	subs = before;
	for (FXWindow* w = pane.getFirst(); w; w = w->getNext()) {
		FXMenuCommand* c = dynamic_cast<FXMenuCommand*>(w);
		int v = c ? verbOf(c->getText()) : -1;
		if (v < 0 || s.verb[v].target) continue;
		s.verb[v].target = c->getTarget();
		s.verb[v].sel = c->getSelector();
		s.verb[v].enabled = c->isEnabled() != 0;
	}
	clearPane(&pane, tmp);
	return s;
}

const Console::State& Console::state() {
	// Während ein Dialog oder Menü offen ist, nichts auswerten: Das Programm
	// arbeitet dann gerade mit dem gewählten Eintrag.
	if (win->getApp()->getModalWindow() && cacheValid) return cached;
	FXTreeItem* item = tree ? tree->getCurrentItem() : NULL;
	const int row = listSide() ? list()->currentRow() : -1;
	const List* l = list();
	const unsigned gen = l ? l->generation() : 0;
	const FXint count = l ? l->getNumItems() : 0;
	if (!cacheValid || item != cacheItem || row != cacheRow || l != cacheList || gen != cacheGeneration || count != cacheCount) {
		cached = readState();
		cacheItem = item;
		cacheRow = row;
		cacheList = l;
		cacheGeneration = gen;
		cacheCount = count;
		cacheValid = true;
	}
	return cached;
}

bool Console::listSide() {
	List* l = list();
	return onList && l && l->currentRow() >= 0;
}

Console::Path Console::currentPath() const {
	Path p;
	for (FXTreeItem* i = tree ? tree->getCurrentItem() : NULL; i; i = i->getParent()) p.insert(p.begin(), i->getText().text());
	return p;
}

bool Console::navigate(const Path& path) {
	if (!tree) return false;
	FXTreeItem *item = NULL, *level = tree->getFirstItem();
	for (auto& name : path) {
		while (level && name != level->getText().text()) level = level->getNext();
		if (!level) return false;
		item = level;
		if (expandNode && &name != &path.back()) expandNode(item);
		level = item->getFirst();
	}
	if (!item) return false;
	for (FXTreeItem* p = item->getParent(); p; p = p->getParent()) tree->expandTree(p);
	// Das Programm muss die Liste auch dann neu füllen, wenn der Knoten schon
	// gewählt war (Aktualisieren) -- FOX meldet nur echte Wechsel.
	tree->setCurrentItem(item);
	tree->selectItem(item);
	tree->makeItemVisible(item);
	if (tree->getTarget()) tree->getTarget()->handle(tree, FXSEL(SEL_CHANGED, tree->getSelector()), item);
	return true;
}

void Console::restore(Path path) {
	while (!path.empty() && !navigate(path)) path.pop_back();
}

bool Console::openChild(const FXString& name) {
	Path p = currentPath();
	p.push_back(name.text());
	return navigate(p);
}

static const char* const START_PATH = "ICE2K_MMC_PATH";

void Console::sync() {
	if (!tree) return;
	if (!started && win->shown()) {
		started = true;
		if (remote::active()) win->setTitle(win->getTitle() + " auf " + remote::name().c_str());
		// "Neues Fenster hier öffnen": beim selben Knoten beginnen, notfalls
		// beim nächsthöheren.
		if (const char* env = getenv(START_PATH)) {
			Path p;
			std::string cur;
			for (const char* c = env; ; c++) {
				if (*c && *c != '\x1f') { cur += *c; continue; }
				p.push_back(cur);
				cur.clear();
				if (!*c) break;
			}
			unsetenv(START_PATH);
			restore(p);
		}
	}
	if (tree->hasFocus()) onList = false;
	else if (List* l = list()) {
		if (l->currentRow() < 0) onList = false;
		else if (l->hasFocus()) onList = true;
	}
	Path p = currentPath();
	if (p.empty() || (pos >= 0 && history[pos] == p)) return;
	history.resize(pos + 1);
	history.push_back(p);
	pos++;
}

void Console::popupAt(FXint x, FXint y) {
	Pane pane(win);
	std::vector<FXMenuPane*> tmp;
	build(ACTION, &pane, tmp);
	for (FXMenuPane* s : tmp) s->create();
	pane.create();
	pane.popup(NULL, x, y);
	// Ohne das verwirft FOX die Tasten, solange das Menü offen ist: weder
	// Escape noch Pfeiltasten oder unterstrichene Buchstaben wirkten.
	pane.grabKeyboard();
	win->getApp()->runModalWhileShown(&pane);
	pane.ungrabKeyboard();
	clearPane(&pane, tmp);
	cacheValid = false;
}

long Console::treeRightClick(void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	FXTreeItem* item = tree->getItemAt(ev->win_x, ev->win_y);
	if (!item) return 1;
	tree->setFocus();
	if (item != tree->getCurrentItem()) tree->setCurrentItem(item, TRUE);
	tree->selectItem(item);
	sync();
	onList = false;
	popupAt(ev->root_x, ev->root_y);
	return 1;
}

long Console::listRightClick(void* ptr) {
	FXEvent* ev = (FXEvent*)ptr;
	List* l = list();
	if (!l) return 1;
	int row = l->rowAt(ev->win_x, ev->win_y);
	l->setFocus();
	sync();
	// Rechtsklick ins Leere: das Menü des Knotens, wie im Original.
	// Bei Mehrfachauswahl gilt das Menü der ganzen Gruppe nur, wenn die Zeile
	// dazugehört; sonst wird sie allein markiert.
	const std::vector<int> was = l->selectedRows();
	if (row < 0 || std::find(was.begin(), was.end(), row) == was.end()) l->deselect();
	if (row >= 0) l->selectRow(row);
	onList = row >= 0;
	popupAt(ev->root_x, ev->root_y);
	return 1;
}

void Console::newWindow(bool here) {
	std::string joined;
	if (here) for (auto& s : currentPath()) joined += (joined.empty() ? "" : "\x1f") + s;
	std::vector<std::string> args;
	if (FILE* f = fopen("/proc/self/cmdline", "rb")) {
		std::string cur;
		for (int c; (c = fgetc(f)) != EOF; ) { if (c) cur += (char)c; else { args.push_back(cur); cur.clear(); } }
		fclose(f);
	}
	if (args.empty()) return;
	// Den echten Pfad starten, sonst hieße der Prozess "exe".
	char self[4096];
	ssize_t len = readlink("/proc/self/exe", self, sizeof(self) - 1);
	if (len <= 0) return;
	self[len] = 0;
	std::vector<char*> argv;
	for (auto& a : args) argv.push_back(&a[0]);
	argv.push_back(NULL);
	pid_t pid = fork();
	if (pid == 0) {
		setsid();
		if (fork() == 0) {
			for (int fd = 3; fd < 256; fd++) if (fd != remote::state().password) close(fd);
			remote::exportEnv();
			if (here) setenv(START_PATH, joined.c_str(), 1);
			execv(self, argv.data());
			_exit(127);
		}
		_exit(0);
	}
	if (pid > 0) waitpid(pid, NULL, 0);
}

void Console::connectComputer() { remote::switchComputer(win); }

void Console::exportList() {
	List* l = list();
	if (!l) return;
	FXFileDialog dlg(win, "Liste exportieren");
	dlg.setPatternList("Text (Tabstopp-getrennt) (*.txt)\nText (kommagetrennt) (*.csv)");
	dlg.setFilename("Liste.txt");
	dlg.setSelectMode(SELECTFILE_ANY);
	if (!dlg.execute(PLACEMENT_OWNER) || dlg.getFilename().empty()) return;
	FXString file = dlg.getFilename();
	const bool csv = dlg.getCurrentPattern() == 1 || comparecase(FXPath::extension(file), "csv") == 0;
	if (FXPath::extension(file).empty()) file += csv ? ".csv" : ".txt";
	else if (csv && comparecase(FXPath::extension(file), "txt") == 0) file = FXPath::stripExtension(file) + ".csv";
	if (FXStat::exists(file) && ice2kui::question(win, MBOX_YES_NO, "Liste exportieren",
	        "%s ist bereits vorhanden.\nMöchten Sie die Datei ersetzen?", file.text()) != MBOX_CLICKED_YES) return;
	const std::string out = l->exportText(csv);
	FILE* f = fopen(file.text(), "wb");
	bool ok = f && fwrite(out.data(), 1, out.size(), f) == out.size();
	if (f && fclose(f) != 0) ok = false;
	if (!ok) ice2kui::error(win, MBOX_OK, "Liste exportieren", "Die Datei %s konnte nicht geschrieben werden.", file.text());
}

namespace {
const FXuint DLG_BUTTON = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK;

// Dialog 1070 aus mmcndmgr.dll.
class ColumnsDialog : public FXDialogBox {
	FXList *hidden, *shown;
	List* list;
	enum { ID_ADD = FXDialogBox::ID_LAST, ID_REMOVE, ID_RESET, ID_MOVEUP, ID_MOVEDOWN };

	static int columnOf(FXList* l, FXint i) { return (int)(FXival)l->getItemData(i); }
	void put(FXList* l, int col) { l->appendItem(list->columnName(col), NULL, (void*)(FXival)col); }
	void mark(FXList* l, FXint i) {
		if (i >= l->getNumItems()) i = l->getNumItems() - 1;
		if (i < 0) return;
		l->setCurrentItem(i);
		l->selectItem(i);
	}
	void transfer(FXList* from, FXList* to) {
		FXint i = from->getCurrentItem();
		if (i < 0 || i >= from->getNumItems()) return;
		int col = columnOf(from, i);
		if (from == shown && col == 0) return;   // die Namensspalte bleibt
		from->removeItem(i);
		put(to, col);
		mark(from, i);
		mark(to, to->getNumItems() - 1);
	}
	void shift(int by) {
		FXint i = shown->getCurrentItem(), j = i + by;
		if (i < 0 || j < 0 || j >= shown->getNumItems()) return;
		shown->moveItem(j, i);
		mark(shown, j);
	}
public:
	ColumnsDialog(FXWindow* owner, List* l)
		: FXDialogBox(owner, "Spalten aktualisieren", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 10,10,10,10, 8,8), list(l) {
		FXHorizontalFrame* btns = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 8,0);
		new FXButton(btns, "OK", NULL, this, ID_ACCEPT, DLG_BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL, 0,0,0,0, 16,16,3,3);
		new FXButton(btns, "Abbrechen", NULL, this, ID_CANCEL, DLG_BUTTON, 0,0,0,0, 16,16,3,3);
		new FXHorizontalSeparator(this, SEPARATOR_GROOVE | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X);
		FXHorizontalFrame* body = new FXHorizontalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 10,0);
		auto column = [&](const char* title, FXuint sel) {
			FXVerticalFrame* v = new FXVerticalFrame(body, LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,3);
			new FXLabel(v, title, NULL, JUSTIFY_LEFT);
			FXPacker* p = new FXPacker(v, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,150,180, 0,0,0,0);
			return new FXList(p, this, sel, LIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		};
		auto button = [&](FXComposite* p, const char* text, FXuint sel, FXuint opts = 0) {
			new FXButton(p, text, NULL, this, sel, DLG_BUTTON | opts, 0,0,0,0, 8,8,3,3);
		};
		hidden = column("&Ausgeblendete Spalten:", ID_ADD);
		FXVerticalFrame* mid = new FXVerticalFrame(body, LAYOUT_FILL_Y | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,55,0, 0,6);
		button(mid, "&Hinzufügen ->", ID_ADD);
		button(mid, "<- &Entfernen", ID_REMOVE);
		button(mid, "&Zurücksetzen", ID_RESET, LAYOUT_BOTTOM);
		shown = column("Eingeblendete &Spalten:", ID_REMOVE);
		FXVerticalFrame* right = new FXVerticalFrame(body, LAYOUT_FILL_Y | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,55,0, 0,6);
		button(right, "&Nach oben", ID_MOVEUP);
		button(right, "Nach &unten", ID_MOVEDOWN);
		for (int c : list->shownColumns()) put(shown, c);
		for (int c = 0; c < list->columnCount(); c++) if (!list->columnShown(c)) put(hidden, c);
	}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		const FXuint id = FXSELID(sel), type = FXSELTYPE(sel);
		if ((type == SEL_COMMAND && s != hidden && s != shown) || type == SEL_DOUBLECLICKED) {
			switch (id) {
			case ID_ADD: transfer(hidden, shown); return 1;
			case ID_REMOVE: transfer(shown, hidden); return 1;
			case ID_MOVEUP: shift(-1); return 1;
			case ID_MOVEDOWN: shift(1); return 1;
			case ID_RESET:
				hidden->clearItems();
				shown->clearItems();
				for (int c = 0; c < list->columnCount(); c++) put(shown, c);
				return 1;
			}
		}
		return FXDialogBox::handle(s, sel, p);
	}
	std::vector<int> columns() const {
		std::vector<int> r;
		for (FXint i = 0; i < shown->getNumItems(); i++) r.push_back(columnOf(shown, i));
		return r;
	}
};
} // namespace

void Console::columnsDialog() {
	List* l = list();
	if (!l || l->getNumHeaders() == 0) return;
	ColumnsDialog dlg(win, l);
	if (!dlg.execute(PLACEMENT_OWNER)) return;
	l->setShownColumns(dlg.columns());
}

namespace {
// Dialog 1086 aus mmcndmgr.dll. Wie dort wirkt jeder Haken sofort, und es
// gibt nur "OK". Die Beschreibungsleiste und Taskpads kennt ice2k nicht.
class CustomizeDialog : public FXDialogBox {
	std::vector<FXWindow*> windows;
	enum { ID_FIRST = FXDialogBox::ID_LAST };
public:
	CustomizeDialog(FXWindow* owner, const std::vector<std::pair<FXString, FXWindow*> >& parts)
		: FXDialogBox(owner, "Ansicht anpassen", DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, 12,12,10,10, 8,8) {
		new FXLabel(this, "Ändern Sie die Optionen zum Ein- und Ausblenden dieser Elemente.", NULL, JUSTIFY_LEFT);
		FXGroupBox* box = new FXGroupBox(this, "MMC", GROUPBOX_NORMAL | FRAME_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 8,8,4,6, 0,4);
		for (auto& p : parts) {
			FXCheckButton* b = new FXCheckButton(box, p.first, this, ID_FIRST + windows.size(), CHECKBUTTON_NORMAL);
			b->setCheck(p.second->shown());
			windows.push_back(p.second);
		}
		new FXButton(this, "OK", NULL, this, ID_ACCEPT, DLG_BUTTON | BUTTON_DEFAULT | BUTTON_INITIAL | LAYOUT_RIGHT, 0,0,0,0, 24,24,3,3);
	}
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		const FXuint id = FXSELID(sel);
		if (FXSELTYPE(sel) == SEL_COMMAND && id >= ID_FIRST && id < ID_FIRST + windows.size()) {
			FXWindow* w = windows[id - ID_FIRST];
			if (p) w->show(); else w->hide();
			w->getParent()->recalc();
			return 1;
		}
		return FXDialogBox::handle(s, sel, p);
	}
};
} // namespace

void Console::customizeDialog() {
	std::vector<std::pair<FXString, FXWindow*> > all;
	if (treeFrame) all.push_back({ "&Konsolenstruktur", treeFrame });
	all.insert(all.end(), parts.begin(), parts.end());
	CustomizeDialog(win, all).execute(PLACEMENT_OWNER);
}

long Console::handle(FXObject* sender, FXSelector sel, void* ptr) {
	const FXuint id = FXSELID(sel);
	auto enable = [&](bool on) {
		sender->handle(this, FXSEL(SEL_COMMAND, on ? FXWindow::ID_ENABLE : FXWindow::ID_DISABLE), NULL);
		return 1L;
	};
	List* l = list();
	if (FXSELTYPE(sel) == SEL_UPDATE) {
		if (id == ID_BACK) sync();   // einmal je Durchgang genügt
		switch (id) {
		case ID_BACK: return enable(pos > 0);
		case ID_FORWARD: return enable(pos + 1 < (int)history.size());
		case ID_UP: return enable(tree && tree->getCurrentItem() && tree->getCurrentItem()->getParent());
		case ID_TREE: return enable(treeFrame != NULL);
		case ID_DELETE: return enable(state().verb[V_DELETE].enabled);
		case ID_PROPERTIES: return enable(state().verb[V_PROPERTIES].enabled);
		case ID_EXPORT:
		case ID_COLUMNS: return enable(l && l->getNumHeaders() > 0);
		case ID_VIEW_BIG: case ID_VIEW_SMALL: case ID_VIEW_LIST: case ID_VIEW_DETAILS:
			enable(l != NULL);
			sender->handle(this, FXSEL(SEL_COMMAND, l && l->viewMode() == (int)(id - ID_VIEW_BIG) ? FXWindow::ID_CHECK : FXWindow::ID_UNCHECK), NULL);
			return 1;
		}
		return 0;
	}
	if (FXSELTYPE(sel) != SEL_COMMAND) return FXObject::handle(sender, sel, ptr);

	sync();
	auto verb = [&](Verb v) {
		Command c = readState().verb[v];   // frisch, nicht aus dem Zwischenspeicher
		if (c.target && c.enabled) c.target->handle(this, FXSEL(SEL_COMMAND, c.sel), NULL);
		cacheValid = false;
		return 1L;
	};
	switch (id) {
	case ID_BACK:
	case ID_FORWARD: {
		// Knoten, die es nicht mehr gibt, überspringen.
		const int step = id == ID_BACK ? -1 : 1;
		for (int p = pos + step; p >= 0 && p < (int)history.size(); p += step) {
			const int before = pos;
			pos = p;
			if (navigate(history[p])) break;
			pos = before;
		}
		return 1;
	}
	case ID_UP:
		if (tree && tree->getCurrentItem() && tree->getCurrentItem()->getParent()) {
			Path p = currentPath();
			p.pop_back();
			navigate(p);
		}
		return 1;
	case ID_TREE:
		if (treeFrame) {
			if (treeFrame->shown()) treeFrame->hide(); else treeFrame->show();
			treeFrame->getParent()->recalc();
		}
		return 1;
	case ID_DELETE: return verb(V_DELETE);
	case ID_RENAME: return verb(V_RENAME);
	case ID_PROPERTIES: return verb(V_PROPERTIES);
	case ID_REFRESH: win->handle(this, FXSEL(SEL_COMMAND, refreshSel), NULL); cacheValid = false; return 1;
	case ID_ABOUT: return win->handle(this, FXSEL(SEL_COMMAND, aboutSel), NULL);
	case ID_EXPORT: exportList(); return 1;
	case ID_COLUMNS: columnsDialog(); return 1;
	case ID_CUSTOMIZE: customizeDialog(); return 1;
	case ID_CONNECT: connectComputer(); return 1;
	case ID_NEWWINDOW: newWindow(false); return 1;
	case ID_NEWWINDOW_HERE: newWindow(true); return 1;
	case ID_CONTEXTMENU: {
		FXWindow* w = listSide() ? (FXWindow*)l : tree ? (FXWindow*)tree : (FXWindow*)win;
		FXint x = 0, y = 0;
		w->translateCoordinatesTo(x, y, win->getApp()->getRootWindow(), 40, 40);
		popupAt(x, y);
		return 1;
	}
	case ID_VIEW_BIG: case ID_VIEW_SMALL: case ID_VIEW_LIST: case ID_VIEW_DETAILS:
		if (l) l->setViewMode((List::ViewMode)(id - ID_VIEW_BIG));
		return 1;
	}
	return 0;
}

} // namespace mmc
