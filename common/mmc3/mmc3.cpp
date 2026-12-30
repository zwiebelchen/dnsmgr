// mmc3.cpp -- siehe mmc3.h
#include "mmc3.h"
#include "../ui/wizard08.h"
#include "../remote/connect.h"

#include <FXPNGIcon.h>
#include <atomic>
#include <sstream>
#include <thread>
#include <unistd.h>

namespace mmc3 {

using namespace ice2kui;

static const FXColor WHITE = FXRGB(255, 255, 255), HEAD = FXRGB(200, 214, 232), BAR = FXRGB(224, 233, 245);

FXIcon* pngIcon(const unsigned char* png) {
	static std::map<const unsigned char*, FXIcon*> all;
	if (!png) return NULL;
	FXIcon*& i = all[png];
	if (!i) { i = new FXPNGIcon(FXApp::instance(), png, 0, IMAGE_NEAREST); i->create(); }
	return i;
}

FXString wrap(const std::string& text, int width, FXFont* font) {
	if (!font) font = FXApp::instance()->getNormalFont();
	FXString out;
	std::istringstream in(text);
	bool first = true;
	for (std::string line; std::getline(in, line); first = false) {
		if (!first) out += '\n';
		std::istringstream w(line);
		// Einrückung am Zeilenanfang bleibt
		FXString cur = fx(line.substr(0, line.find_first_not_of(' ') == std::string::npos ? 0 : line.find_first_not_of(' ')));
		bool start = true;
		for (std::string word; w >> word; ) {
			const FXString t = start ? cur + fx(word) : cur + " " + fx(word);
			if (!start && font->getTextWidth(t) > width) { out += cur + "\n"; cur = fx(word); } else cur = t;
			start = false;
		}
		out += cur;
	}
	return out;
}

void work(FXWindow* owner, const std::string& what, std::function<void()> fn) {
	FXApp* app = owner->getApp();
	std::atomic<bool> done(false);
	std::thread t([&] { fn(); done = true; });
	app->beginWaitCursor();
	for (int i = 0; i < 20 && !done; i++) usleep(20000);
	if (!done) {
		Dlg d(owner, "Bitte warten");
		ice2kui::text(&d, wrap(what, 380));
		FXProgressBar* bar = new FXProgressBar(&d, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,380,18);
		bar->setTotal(100);
		d.create();
		d.show(PLACEMENT_OWNER);
		for (int p = 0; !done; ) { app->runModalWhileEvents(&d); bar->setProgress(p = (p + 2) % 102); app->flush(); usleep(40000); }
		d.hide();
	}
	t.join();
	app->endWaitCursor();
}

// ---------------------------------------------------------------------
// Abfragen
// ---------------------------------------------------------------------
void Fields::build(FXComposite* parent, const std::vector<Field>& fields, int labelWidth) {
	FXMatrix* m = new FXMatrix(parent, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 10,6);
	for (auto& f : fields) {
		FXWindow* w;
		if (f.kind == Field::CHECK) {
			new FXFrame(m, FRAME_NONE, 0,0,0,0, 0,0,0,0);
			FXCheckButton* c = new FXCheckButton(m, wrap(f.label, dynamic_cast<ice2kui::Wizard08*>(parent->getShell()) ? 260 : 420), NULL, 0, CHECKBUTTON_NORMAL | JUSTIFY_LEFT);
			c->setCheck(!f.value.empty());
			items.push_back({ f, c });
			continue;
		}
		new FXLabel(m, wrap(f.label, 210), NULL, JUSTIFY_LEFT | (f.kind == Field::LINES ? LAYOUT_TOP : LAYOUT_CENTER_Y) | (labelWidth ? LAYOUT_FIX_WIDTH : 0), 0,0,labelWidth,0, 0,0,1,1);
		if (f.kind == Field::CHOICE) {
			FXListBox* b = new FXListBox(m, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN);
			for (auto& c : f.choices) b->appendItem(fx(c.second));
			for (int i = 0; i < (int)f.choices.size(); i++) if (f.choices[i].first == f.value) b->setCurrentItem(i);
			b->setNumVisible(std::min(12, std::max(1, (int)f.choices.size())));
			w = b;
		} else if (f.kind == Field::FIXED) {
			w = new FXLabel(m, fx(f.value), NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y, 0,0,0,0, 0,0,3,3);
		} else if (f.kind == Field::LINES) {
			FXPacker* p = new FXPacker(m, FIELD | LAYOUT_FILL_X | LAYOUT_FILL_COLUMN | LAYOUT_FIX_HEIGHT, 0,0,0,74, 0,0,0,0);
			FXText* t = new FXText(p, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y | TEXT_SHOWACTIVE);
			t->setText(fx(f.value));
			w = t;
		} else {
			FXHorizontalFrame* r = new FXHorizontalFrame(m, LAYOUT_FILL_X | LAYOUT_FILL_COLUMN, 0,0,0,0, 0,0,0,0, 6,0);
			FXTextField* t = new FXTextField(r, 32, NULL, 0, FIELD | LAYOUT_FILL_X | LAYOUT_CENTER_Y | (f.kind == Field::SECRET ? TEXTFIELD_PASSWD : 0));
			t->setText(fx(f.value));
			if (f.kind == Field::FILE) {
				acts.emplace_back(new ice2kui::Act([t] { const FXString n = FXFileDialog::getOpenFilename(t->getShell(), "Öffnen", t->getText()); if (!n.empty()) t->setText(n); }, SEL_COMMAND));
				new FXButton(r, "&Durchsuchen...", NULL, acts.back().get(), 0, BUTTON | LAYOUT_CENTER_Y, 0,0,0,0, 8,8,2,2);
			}
			w = t;
		}
		items.push_back({ f, w });
	}
}
FXWindow* Fields::widget(const std::string& key) const { for (auto& i : items) if (i.f.key == key) return i.w; return NULL; }
std::string Fields::get(const std::string& key) const {
	for (auto& i : items) if (i.f.key == key) switch (i.f.kind) {
	case Field::CHECK: return ((FXCheckButton*)i.w)->getCheck() ? "1" : "";
	case Field::CHOICE: { const int n = ((FXListBox*)i.w)->getCurrentItem(); return n >= 0 && n < (int)i.f.choices.size() ? i.f.choices[n].first : ""; }
	case Field::FIXED: return i.f.value;
	case Field::LINES: return ((FXText*)i.w)->getText().text();
	case Field::SECRET: return ((FXTextField*)i.w)->getText().text();      // Leerzeichen zählen
	default: return trimmed(((FXTextField*)i.w)->getText());
	}
	return "";
}
void Fields::set(const std::string& key, const std::string& value) {
	for (auto& i : items) if (i.f.key == key) switch (i.f.kind) {
	case Field::CHECK: ((FXCheckButton*)i.w)->setCheck(!value.empty()); break;
	case Field::CHOICE: for (int n = 0; n < (int)i.f.choices.size(); n++) if (i.f.choices[n].first == value) ((FXListBox*)i.w)->setCurrentItem(n); break;
	case Field::FIXED: i.f.value = value; ((FXLabel*)i.w)->setText(fx(value)); break;
	case Field::LINES: ((FXText*)i.w)->setText(fx(value)); break;
	default: ((FXTextField*)i.w)->setText(fx(value));
	}
}
Values Fields::read() const { Values v; for (auto& i : items) v[i.f.key] = get(i.f.key); return v; }

bool form(FXWindow* owner, const std::string& title, const std::string& intro, const std::vector<Field>& fields, Values& out, std::function<std::string(const Values&)> check) {
	Dlg d(owner, fx(title));
	Fields f;
	d.okCancel([&] {
		const Values v = f.read();
		if (check && !d.fail(check(v))) return false;
		out = v;
		return true;
	});
	if (!intro.empty()) ice2kui::text(&d, wrap(intro, 500));
	f.build(&d, fields);
	for (auto& x : fields) if (x.kind == Field::TEXT || x.kind == Field::SECRET || x.kind == Field::FILE || x.kind == Field::CHECK) { d.focus(f.widget(x.key)); break; }
	return d.execute(PLACEMENT_OWNER);
}
bool ask(FXWindow* o, const std::string& t, const std::string& q) { return ice2kui::question(o, MBOX_YES_NO, t.c_str(), "%s", wrap(q, 480).text()) == MBOX_CLICKED_YES; }
void tell(FXWindow* o, const std::string& t, const std::string& s) { ice2kui::information(o, MBOX_OK, t.c_str(), "%s", wrap(s, 480).text()); }
void fail(FXWindow* o, const std::string& t, const std::string& s) { ice2kui::error(o, MBOX_OK, t.c_str(), "%s", wrap(s, 480).text()); }

bool typed(FXWindow* owner, const std::string& title, const std::string& warning, const std::string& expected) {
	Values v;
	const Field name = { "name", "&Name:", "", Field::TEXT, {} };
	return form(owner, title, warning + "\n\nGeben Sie zur Bestätigung \"" + expected + "\" ein.", { name }, v,
	            [&](const Values& x) { return x.at("name") == expected ? std::string() : "Der eingegebene Name stimmt nicht mit \"" + expected + "\" überein."; });
}

bool report(FXWindow* owner, const std::string& title, const std::string& intro, const std::string& body, const char* okText) {
	Dlg d(owner, fx(title));
	FXHorizontalFrame* b = d.buttons();
	if (okText) d.button(b, okText, [&] { d.finish(true); }, BUTTON_DEFAULT);
	d.button(b, okText ? "Abbrechen" : "Schließen", [&] { d.finish(false); }, okText ? 0 : BUTTON_DEFAULT | BUTTON_INITIAL);
	if (!intro.empty()) ice2kui::text(&d, wrap(intro, 640));
	FXPacker* p = new FXPacker(&d, FIELD | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,660,340, 0,0,0,0);
	FXText* t = new FXText(p, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	t->setText(fx(body));
	return d.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Eintrag im Aktionsbereich, Verweis auf einer Übersichtsseite
// ---------------------------------------------------------------------
class ActionLink : public FXLabel {
	std::function<void(FXWindow*)> act;
	FXColor normal, hover;
public:
	ActionLink(FXComposite* p, const Act& a, std::function<void(FXWindow*)> f, bool asLink)
		: FXLabel(p, "", pngIcon(a.icon), ICON_BEFORE_TEXT | JUSTIFY_LEFT | (asLink ? 0 : LAYOUT_FILL_X), 0,0,0,0, asLink ? 0 : a.icon ? 6 : 26, 4, 2, 2), act(f) {
		std::string t;
		for (char c : a.text) if (c != '&') t += c;
		setText((asLink ? fx(t) : wrap(t, 178)) + (a.sub.empty() ? "" : "  >"));
		setBackColor(WHITE);
		normal = asLink ? FXRGB(0, 51, 153) : getApp()->getForeColor();
		hover = asLink ? FXRGB(0, 102, 204) : FXRGB(0, 0, 200);
		setTextColor(normal);
		if (!a.on) disable();
	}
	virtual void create() { FXLabel::create(); setDefaultCursor(getApp()->getDefaultCursor(DEF_HAND_CURSOR)); }
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (isEnabled()) switch (FXSELTYPE(sel)) {
		case SEL_ENTER: setTextColor(hover); break;
		case SEL_LEAVE: setTextColor(normal); break;
		case SEL_LEFTBUTTONRELEASE:
			FXLabel::handle(s, sel, p);       // gibt den Mauszeiger wieder frei
			setTextColor(normal);
			// Nach der Aktion kann es diesen Eintrag nicht mehr geben
			if (underCursor()) { auto f = act; f(this); }
			return 1;
		}
		return FXLabel::handle(s, sel, p);
	}
};

// ---------------------------------------------------------------------
// Hauptfenster
// ---------------------------------------------------------------------
FXDEFMAP(Window) WindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, Window::ID_TREE, Window::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, Window::ID_TREE, Window::onTreeMenu),
	FXMAPFUNC(SEL_CHANGED, Window::ID_LIST, Window::onList),
	FXMAPFUNC(SEL_SELECTED, Window::ID_LIST, Window::onList),
	FXMAPFUNC(SEL_COMMAND, Window::ID_LIST, Window::onList),
	FXMAPFUNC(SEL_DOUBLECLICKED, Window::ID_LIST, Window::onOpen),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, Window::ID_LIST, Window::onListMenu),
	FXMAPFUNC(SEL_CHORE, Window::ID_BUILD, Window::onBuild),
	FXMAPFUNC(SEL_COMMAND, Window::ID_REFRESH, Window::onRefresh),
	FXMAPFUNC(SEL_COMMAND, Window::ID_ABOUT, Window::onAbout),
	FXMAPFUNC(SEL_CLOSE, 0, Window::onClose),
	FXMAPFUNC(SEL_COMMAND, FXMainWindow::ID_CLOSE, Window::onClose),
	FXMAPFUNCS(SEL_COMMAND, Window::ID_TREEACT, Window::ID_END, Window::onAct),
};
FXIMPLEMENT(Window, FXMainWindow, WindowMap, ARRAYNUMBER(WindowMap))

Window::Window(FXApp* a, const FXString& title, const unsigned char* icon32, const unsigned char* icon16, int w, int h) : FXMainWindow(a, title, NULL, NULL, DECOR_ALL, 0,0,w,h) {
	if (icon32) setIcon(new FXPNGIcon(a, icon32, 0, IMAGE_NEAREST));
	if (icon16) setMiniIcon(new FXPNGIcon(a, icon16, 0, IMAGE_NEAREST));
	FXFontDesc fd;
	a->getNormalFont()->getFontDesc(fd);
	fd.weight = FXFont::Bold;
	bold = new FXFont(a, fd);
	fd.weight = FXFont::Normal;
	fd.size = fd.size * 15 / 10;
	big = new FXFont(a, fd);

	FXMenuBar* menubar = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
	FXMenuPane* file = mmc::newMenuPane(this);
	new FXMenuTitle(menubar, "&Datei", NULL, file);
	new FXMenuCommand(file, "&Beenden", NULL, this, ID_CLOSE);
	console = new mmc::Console(this, ID_REFRESH, ID_ABOUT);
	new FXMenuTitle(menubar, "&Aktion", NULL, console->actionMenu());
	new FXMenuTitle(menubar, "A&nsicht", NULL, console->viewPane());
	FXMenuPane* help = mmc::newMenuPane(this);
	new FXMenuTitle(menubar, "&?", NULL, help);
	new FXMenuCommand(help, "&Info...", NULL, this, ID_ABOUT);
	FXToolBar* bar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED);
	console->toolbar(bar);
	new FXToolTip(a);
	state = new FXLabel(this, " ", NULL, FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);

	FXSplitter* sp = new FXSplitter(this, SPLITTER_HORIZONTAL | SPLITTER_TRACKING | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXPacker* tf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,240,0, 0,0,0,0);
	tree = new FXTreeList(tf, this, ID_TREE, TREELIST_BROWSESELECT | TREELIST_SHOWS_LINES | TREELIST_SHOWS_BOXES | TREELIST_ROOT_BOXES | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	middle = new FXSwitcher(sp, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,w - 240 - 220 - 12,0, 0,0,0,0);

	// 0: Liste, darunter Einzelheiten
	FXVerticalFrame* lf = new FXVerticalFrame(middle, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
	heading = new FXLabel(lf, " ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 6,4,3,3);
	heading->setBackColor(HEAD);
	heading->setFont(bold);
	intro = new FXLabel(lf, " ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 6,6,5,5);
	intro->setBackColor(WHITE);
	FXPacker* p = new FXPacker(lf, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	list = new mmc::List(p, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	lower = new FXVerticalFrame(lf, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,190, 0,0,0,0, 0,0);
	lowerHead = new FXLabel(lower, " ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 6,4,3,3);
	lowerHead->setBackColor(HEAD);
	lowerHead->setFont(bold);
	FXPacker* lp = new FXPacker(lower, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	FXScrollWindow* ls = new FXScrollWindow(lp, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	ls->setBackColor(WHITE);
	lowerFacts = new FXMatrix(ls, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,6,6, 16,4);
	lowerFacts->setBackColor(WHITE);

	// 1: Übersichtsseite
	FXPacker* pp = new FXPacker(middle, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	pageScroll = new FXScrollWindow(pp, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	pageScroll->setBackColor(WHITE);
	pageBox = new FXVerticalFrame(pageScroll, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 12,12,10,12, 0,8);
	pageBox->setBackColor(WHITE);

	FXVerticalFrame* af = new FXVerticalFrame(sp, LAYOUT_FILL_Y | LAYOUT_FILL_X, 0,0,220,0, 0,0,0,0, 0,0);
	new FXLabel(af, "Aktionen", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X | FRAME_RAISED, 0,0,0,0, 6,4,2,2);
	FXPacker* as = new FXPacker(af, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	actionScroll = new FXScrollWindow(as, HSCROLLER_NEVER | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	actionScroll->setBackColor(WHITE);
	actions = new FXVerticalFrame(actionScroll, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
	actions->setBackColor(WHITE);

	frame = { menubar, bar, tf, af };
	console->attach(tree, tf, list);
	console->part("Standardsym&bolleiste", bar);
	console->part("&Statusleiste", state);
	console->part("&Aktionsbereich", af);
	console->treeMenu = [this](FXMenuPane* m) { FXuint id = ID_TREEACT; menu(m, nodeActs(), id); };
	console->listMenu = [this](FXMenuPane* m) { FXuint id = ID_ROWACT; menu(m, listActs(), id); };
}
Window::~Window() { getApp()->removeChore(this, ID_BUILD); popup.reset(); delete console; delete bold; delete big; }

void Window::create() {
	FXMainWindow::create();
	bold->create();
	big->create();
	FXMainWindow::show(PLACEMENT_SCREEN);
	tree->setFocus();
	if (reload) { getApp()->flush(); reload(); }
	show();
}

int Window::add(int parent, const std::string& text, const unsigned char* png, std::function<void()> f, std::function<Acts()> acts) {
	FXIcon* i = pngIcon(png);
	auto p = nodes.find(parent);
	const int n = ++next;
	nodes[n] = { parent, tree->appendItem(p == nodes.end() ? NULL : p->second.item, fx(text), i, i), f, acts };
	if (p != nodes.end()) tree->expandTree(p->second.item);
	if (nodes.size() == 1) { tree->setCurrentItem(nodes[n].item); tree->selectItem(nodes[n].item); }
	return n;
}
void Window::rename(int n, const std::string& t) { auto i = nodes.find(n); if (i != nodes.end() && tree->getItemText(i->second.item) != fx(t)) tree->setItemText(i->second.item, fx(t)); }
void Window::expand(int n) { auto i = nodes.find(n); if (i != nodes.end()) tree->expandTree(i->second.item); }
std::string Window::label(int n) const { auto i = nodes.find(n); return i == nodes.end() ? "" : tree->getItemText(i->second.item).text(); }
void Window::clear(int n) {
	std::vector<int> kids;
	for (auto& x : nodes) if (x.second.parent == n) kids.push_back(x.first);
	const bool inside = [&] { for (int c = current(); c; c = nodes[c].parent) if (c != n && nodes[c].parent == n) return true; return false; }();
	for (int k : kids) { clear(k); tree->removeItem(nodes[k].item); nodes.erase(k); }
	if (inside) choose(n);
}
void Window::choose(int n) {
	auto i = nodes.find(n);
	if (i == nodes.end()) return;
	tree->killSelection();
	tree->setCurrentItem(i->second.item);
	tree->selectItem(i->second.item);
	tree->makeItemVisible(i->second.item);
}
int Window::current() const { FXTreeItem* i = tree->getCurrentItem(); for (auto& n : nodes) if (n.second.item == i) return n.first; return 0; }

void Window::plain() { for (FXWindow* x : frame) x->hide(); }
void Window::status(const std::string& t) { state->setText(t.empty() ? FXString(" ") : fx(t)); }

void Window::show() {
	if (building) return;
	building = true;
	const int n = current();
	const int keep = n == shown ? list->currentRow() : -1;
	shown = n;
	rowActs = nullptr; rowName = nullptr; rowOpen = nullptr; rowFacts = nullptr;
	list->clearItems();
	rows = 0;
	lower->hide();
	intro->hide();
	while (pageBox->getFirst()) delete pageBox->getFirst();
	auto i = nodes.find(n);
	if (i != nodes.end() && i->second.show) { auto f = i->second.show; f(); }
	if (keep >= 0 && keep < rows) list->selectRow(keep); else list->deselect();
	if (id()) {
		pageBox->create();
		pageBox->recalc();
		pageScroll->recalc();
		pageScroll->setPosition(0, 0);
		middle->recalc();
	}
	building = false;
	onList(NULL, 0, NULL);
}
void Window::refreshActions() { drawn++; getApp()->addChore(this, ID_BUILD); }

mmc::List* Window::table(const std::string& t, const Columns& cols, const std::string& note) {
	middle->setCurrent(0);
	heading->setText(fx(t));
	if (note.empty()) intro->hide(); else { intro->setText(wrap(note, 540)); intro->show(); }
	list->clearItems();
	while (list->getNumHeaders()) list->removeHeader(0);
	for (auto& c : cols) list->appendHeader(c.first, NULL, c.second);
	rows = 0;
	heading->getParent()->recalc();
	return list;
}
int Window::row(const std::vector<std::string>& cells, const unsigned char* png) {
	std::string t;
	for (size_t i = 0; i < cells.size(); i++) { std::string c = cells[i]; for (char& x : c) if (x == '\t' || x == '\n') x = ' '; t += (i ? "\t" : "") + c; }
	FXIcon* i = pngIcon(png);
	list->appendItem(fx(t), i, i);
	return rows++;
}
int Window::selected() const { return middle->getCurrent() == 0 ? list->currentRow() : -1; }

void Window::factGrid(FXMatrix* m, const Facts& f, FXColor back, int width) {
	for (auto& x : f) {
		FXLabel* a = new FXLabel(m, fx(x.first), NULL, JUSTIFY_LEFT | LAYOUT_TOP, 0,0,0,0, 0,0,0,0);
		FXLabel* b = new FXLabel(m, wrap(x.second.empty() ? "-" : x.second, width), NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
		a->setBackColor(back);
		b->setBackColor(back);
	}
}
void Window::facts(const std::string& t, const Facts& f) {
	lowerHead->setText(fx(t));
	while (lowerFacts->getFirst()) delete lowerFacts->getFirst();
	factGrid(lowerFacts, f, WHITE, 380);
	if (id()) lowerFacts->create();
	lowerFacts->recalc();
	if (!lower->shown()) { lower->show(); lower->getParent()->recalc(); }
}

void Window::page(const std::string& t, const std::string& note, const unsigned char* png32) {
	middle->setCurrent(1);
	FXHorizontalFrame* h = new FXHorizontalFrame(pageBox, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 10,0);
	h->setBackColor(WHITE);
	if (png32) (new FXLabel(h, "", pngIcon(png32), LAYOUT_CENTER_Y, 0,0,0,0, 0,0,0,0))->setBackColor(WHITE);
	FXVerticalFrame* v = new FXVerticalFrame(h, LAYOUT_FILL_X | LAYOUT_CENTER_Y, 0,0,0,0, 0,0,0,0, 0,3);
	v->setBackColor(WHITE);
	FXLabel* l = new FXLabel(v, fx(t), NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
	l->setBackColor(WHITE);
	l->setFont(big);
	l->setTextColor(FXRGB(0, 51, 153));
	if (!note.empty()) this->note(v, note);
}
FXVerticalFrame* Window::section(const std::string& t, const Acts& links) {
	FXVerticalFrame* o = new FXVerticalFrame(pageBox, FRAME_LINE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,0);
	o->setBorderColor(FXRGB(160, 180, 208));
	FXLabel* h = new FXLabel(o, fx(t), NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 8,4,3,3);
	h->setBackColor(BAR);
	h->setFont(bold);
	FXHorizontalFrame* c = new FXHorizontalFrame(o, LAYOUT_FILL_X, 0,0,0,0, 10,8,8,8, 12,0);
	c->setBackColor(WHITE);
	FXVerticalFrame* v = new FXVerticalFrame(c, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,6);
	v->setBackColor(WHITE);
	if (!links.empty()) {
		FXVerticalFrame* r = new FXVerticalFrame(c, LAYOUT_RIGHT | LAYOUT_FIX_WIDTH, 0,0,170,0, 0,0,0,0, 0,2);
		r->setBackColor(WHITE);
		for (auto& a : links) link(r, a);
	}
	return v;
}
void Window::link(FXComposite* p, const Act& a) {
	Act x = a;
	x.text = wrap(a.text, 160).text();
	new ActionLink(p, x, [a](FXWindow*) { if (a.run) a.run(); }, true);
}
void Window::lines(FXComposite* p, const Facts& f) {
	FXMatrix* m = new FXMatrix(p, 2, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 16,4);
	m->setBackColor(WHITE);
	factGrid(m, f, WHITE, 190);
}
void Window::note(FXComposite* p, const std::string& t, bool warning) {
	FXLabel* l = new FXLabel(p, wrap(t, p->getParent()->getParent() == pageBox ? 460 : p->getParent()->numChildren() > 1 ? 300 : 490), NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
	l->setBackColor(WHITE);
	if (warning) l->setTextColor(FXRGB(176, 32, 0));
}
void Window::output(FXComposite* p, const std::string& t, int height) {
	FXPacker* f = new FXPacker(p, FIELD | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,height, 0,0,0,0);
	FXText* x = new FXText(f, NULL, 0, TEXT_READONLY | TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	x->setText(fx(t));
}

// --- Aktionen --------------------------------------------------------
Acts Window::nodeActs() const { auto i = nodes.find(current()); return i != nodes.end() && i->second.acts ? i->second.acts() : Acts(); }
Acts Window::listActs() const { const int r = selected(); return r >= 0 && rowActs ? rowActs(r) : Acts(); }

// Die Nummer steht für die Stelle in der Liste. Beim Ausführen wird die Liste
// neu gebildet, damit kein veralteter Befehl ausgeführt wird.
void Window::menu(FXMenuPane* m, const Acts& a, FXuint& id) {
	for (auto& x : a) {
		if (x.text == "-") { new FXMenuSeparator(m); continue; }
		if (!x.sub.empty()) { menu(console->submenu(m, x.text.c_str()), x.sub, id); continue; }
		FXMenuCommand* c = new FXMenuCommand(m, fx(x.text), pngIcon(x.icon), this, id++);
		if (!x.on) c->disable();
	}
}
bool Window::find(const Acts& a, int& n, Act& out) const {
	for (auto& x : a) {
		if (x.text == "-") continue;
		if (!x.sub.empty()) { if (find(x.sub, n, out)) return true; continue; }
		if (n-- == 0) { out = x; return true; }
	}
	return false;
}
long Window::onAct(FXObject*, FXSelector sel, void*) {
	int n = FXSELID(sel);
	const bool row = n >= ID_ROWACT;
	n -= row ? ID_ROWACT : ID_TREEACT;
	Act a;
	if (find(row ? listActs() : nodeActs(), n, a) && a.on && a.run) a.run();
	return 1;
}
long Window::onBuild(FXObject*, FXSelector, void*) {
	while (actions->getFirst()) delete actions->getFirst();
	auto part = [&](const std::string& title, const Acts& a) {
		FXLabel* h = new FXLabel(actions, fx(title.size() > 34 ? title.substr(0, 31) + "..." : title), NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 6,4,3,3);
		h->setBackColor(HEAD);
		h->setFont(bold);
		for (auto& x : a) {
			if (x.text == "-") { new FXHorizontalSeparator(actions, SEPARATOR_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 6,6,2,2); continue; }
			new ActionLink(actions, x, [this, x](FXWindow* w) {
				if (x.sub.empty()) { if (x.run) x.run(); return; }
				popup.reset(mmc::newMenuPane(this));
				kept.clear();
				for (auto& s : x.sub) {
					if (s.text == "-") { new FXMenuSeparator(popup.get()); continue; }
					kept.emplace_back(new ice2kui::Act([s] { if (s.run) s.run(); }, SEL_COMMAND));
					FXMenuCommand* c = new FXMenuCommand(popup.get(), fx(s.text), pngIcon(s.icon), kept.back().get(), 0);
					if (!s.on) c->disable();
				}
				popup->create();
				FXint px, py;
				w->translateCoordinatesTo(px, py, getRoot(), 0, w->getHeight());
				popup->popup(NULL, px + 20, py);
			}, false);
		}
	};
	Acts a = nodeActs();
	if (!a.empty()) a.push_back({ "-", nullptr });
	a.push_back({ "Aktualisieren", [this] { onRefresh(NULL, 0, NULL); } });
	a.push_back({ "Hilfe", [this] { onAbout(NULL, 0, NULL); } });
	part(label(current()), a);
	const Acts r = listActs();
	if (!r.empty()) part(rowName ? rowName(selected()) : std::string("Ausgewähltes Element"), r);
	actions->create();
	actions->recalc();
	actionScroll->recalc();
	return 1;
}

// --- Ereignisse ------------------------------------------------------
long Window::onTree(FXObject*, FXSelector, void*) { show(); return 1; }
long Window::onTreeMenu(FXObject*, FXSelector, void* p) { return console->treeRightClick(p); }
long Window::onListMenu(FXObject*, FXSelector, void* p) { return console->listRightClick(p); }
long Window::onList(FXObject*, FXSelector, void*) {
	if (building) return 1;
	const int r = selected();
	if (r >= 0 && rowFacts) facts(rowName ? rowName(r) : "Details", rowFacts(r));
	else if (lower->shown() && rowFacts) { lower->hide(); lower->getParent()->recalc(); }
	refreshActions();
	return 1;
}
long Window::onOpen(FXObject*, FXSelector, void*) {
	const int r = selected();
	if (r < 0) return 1;
	if (rowOpen) { auto f = rowOpen; f(r); return 1; }
	for (auto& a : listActs()) if (a.text.find("Eigens") != std::string::npos && a.on && a.run) { auto f = a.run; f(); break; }
	return 1;
}
long Window::onRefresh(FXObject*, FXSelector, void*) { if (reload) { auto f = reload; f(); } show(); return 1; }
long Window::onAbout(FXObject*, FXSelector, void*) { tell(this, getTitle().text(), about.empty() ? getTitle().text() : about); return 1; }
long Window::onClose(FXObject* s, FXSelector sel, void* p) { if (mayClose && !mayClose()) return 1; if (secondary) { hide(); return 1; } getApp()->exit(0); return 1; }

} // namespace mmc3
