// dlg.h -- Bausteine für Dialoge: Schaltflächen und Felder rufen Funktionen
// auf, Eingabetaste und unterstrichene Buchstaben verhalten sich wie unter
// Windows. Dazu Kurzformen für Zeilen, Gruppen und Listen.
#pragma once

#include <fx.h>
#include <fxkeys.h>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "msgbox.h"
#include "../mmc/mmc.h"
#include "../remote/remote.h"

namespace ice2kui {

const FXuint BUTTON = BUTTON_NORMAL | FRAME_RAISED | FRAME_THICK;
const FXuint FIELD = FRAME_SUNKEN | FRAME_THICK;

// Titel der Meldungen; setzt das Programm beim Start.
inline FXString& dialogTitle() { static FXString t; return t; }

inline std::string trimmed(const FXString& f) { FXString t = f; return t.trim().text(); }

inline FXString fx(const std::string& s) { return FXString(s.c_str()); }

inline std::string joined(const std::vector<std::string>& v, const char* sep) {
	std::string o;
	for (auto& s : v) o += (o.empty() ? "" : sep) + s;
	return o;
}

inline std::vector<std::string> words(const std::string& s) {
	std::vector<std::string> o;
	std::string cur;
	for (char c : s) if (strchr(" ,;\t\n", c)) { if (!cur.empty()) o.push_back(cur); cur.clear(); } else cur += c;
	if (!cur.empty()) o.push_back(cur);
	return o;
}

// ---------------------------------------------------------------------
// Dialoge: Schaltflächen und Felder rufen Funktionen auf
// ---------------------------------------------------------------------
class Act : public FXObject {
	std::function<void()> f;
	FXuint type;
public:
	Act(std::function<void()> fn, FXuint t) : f(fn), type(t) {}
	virtual long handle(FXObject*, FXSelector sel, void*) { if (FXSELTYPE(sel) != type) return 0; f(); return 1; }
};

// Unterstrichene Buchstaben: FOX löst sie auch auf verdeckten Registern und
// Assistentenseiten aus, wenn dort derselbe Buchstabe vorkommt. Hier zählen
// nur sichtbare Elemente.
struct HotKey : public FXLabel {
	static FXLabel* find(FXWindow* w, FXHotKey key, bool hidden = false) {
		for (FXWindow* c = w->getFirst(); c; c = c->getNext()) {
			if (!hidden && !c->shown()) continue;
			FXLabel* l = dynamic_cast<FXLabel*>(c);
			if (l && l->isEnabled() && l->*(&HotKey::hotkey) == key) return l;
			if ((l = find(c, key, hidden))) return l;
		}
		return NULL;
	}
};

class Dlg : public FXDialogBox {
	std::vector<std::unique_ptr<Act> > acts;
	FXWindow* first = NULL;
protected:
	std::function<void()> enter;
public:
	Dlg(FXWindow* owner, const FXString& title, FXint pad = 12) : FXDialogBox(owner, title, DECOR_TITLE | DECOR_BORDER | DECOR_CLOSE, 0,0,0,0, pad,pad,pad,pad, 0,8) {}
	virtual void create() { FXDialogBox::create(); if (first) (dynamic_cast<FXComboBox*>(first) ? first->getFirst() : first)->setFocus(); }
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (sel == FXSEL(SEL_KEYPRESS, 0)) {
			const FXEvent* e = (const FXEvent*)p;
			// Eingabetaste in einem Feld: wie die Standardschaltfläche
			FXWindow* now = getApp()->getFocusWindow();
			if ((e->code == KEY_Return || e->code == KEY_KP_Enter) && enter && (dynamic_cast<FXTextField*>(now) || dynamic_cast<FXCheckButton*>(now) || dynamic_cast<FXRadioButton*>(now))) { enter(); return 1; }
			if ((e->state & (ALTMASK | CONTROLMASK)) == ALTMASK) {
			  if (FXLabel* l = HotKey::find(this, MKUINT(e->code, ALTMASK))) {
				l->handle(this, FXSEL(SEL_KEYPRESS, ID_HOTKEY), p);
				l->handle(this, FXSEL(SEL_KEYRELEASE, ID_HOTKEY), p);
				return 1;
			  }
			  if (HotKey::find(this, MKUINT(e->code, ALTMASK), true)) return 1;
			}
			// Strg+Tab blättert durch die Register
			if ((e->state & CONTROLMASK) && (e->code == KEY_Tab || e->code == KEY_ISO_Left_Tab)) for (FXWindow* c = getFirst(); c; c = c->getNext()) if (FXTabBook* t = dynamic_cast<FXTabBook*>(c)) {
				const FXint n = t->numChildren() / 2;
				t->setCurrent((t->getCurrent() + (e->state & SHIFTMASK ? n - 1 : 1)) % n);
				return 1;
			}
		}
		return FXDialogBox::handle(s, sel, p);
	}
	void focus(FXWindow* w) { first = w; }
	Act* on(std::function<void()> f, FXuint type = SEL_COMMAND) { acts.emplace_back(new Act(f, type)); return acts.back().get(); }

	FXHorizontalFrame* buttons() { return new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,4,0, 6,0); }
	FXButton* button(FXComposite* p, const char* text, std::function<void()> f, FXuint opts = 0) { return new FXButton(p, text, NULL, on(f), 0, BUTTON | opts, 0,0,0,0, 12,12,3,3); }
	void okCancel(std::function<bool()> ok) {
		FXHorizontalFrame* b = buttons();
		enter = [this, ok] { if (ok()) finish(true); };
		button(b, "OK", enter, BUTTON_DEFAULT | BUTTON_INITIAL);
		button(b, "Abbrechen", [this] { finish(false); });
	}
	void finish(bool ok) { handle(this, FXSEL(SEL_COMMAND, ok ? ID_ACCEPT : ID_CANCEL), NULL); }
	bool fail(const std::string& text) { if (!text.empty()) ice2kui::error(this, MBOX_OK, dialogTitle().empty() ? getTitle().text() : dialogTitle().text(), "%s", text.c_str()); return text.empty(); }

	// Eine Auswahl aus mehreren Optionsfeldern
	void radios(std::vector<FXRadioButton*> r, std::function<void()> changed = nullptr) {
		for (FXRadioButton* b : r) {
			b->setTarget(on([=] { for (FXRadioButton* x : r) x->setCheck(x == b); if (changed) changed(); }));
			b->setSelector(0);
		}
	}
};

inline FXHorizontalFrame* row(FXComposite* p, FXuint opts = LAYOUT_FILL_X) { return new FXHorizontalFrame(p, opts, 0,0,0,0, 0,0,0,0, 6,0); }
inline FXLabel* label(FXComposite* p, const FXString& t, FXint width = 0) {
	return new FXLabel(p, t, NULL, JUSTIFY_LEFT | LAYOUT_CENTER_Y | (width ? LAYOUT_FIX_WIDTH : 0), 0,0,width,0, 0,0,1,1);
}
inline FXLabel* text(FXComposite* p, const FXString& t) { return new FXLabel(p, t, NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,1,1); }
inline FXTextField* field(FXComposite* p, const std::string& v, FXint cols = 0) {
	FXTextField* f = new FXTextField(p, cols ? cols : 20, NULL, 0, FIELD | (dynamic_cast<FXHorizontalFrame*>(p) ? LAYOUT_CENTER_Y : 0) | (cols ? 0 : LAYOUT_FILL_X));
	f->setText(fx(v));
	return f;
}
inline FXVerticalFrame* group(FXComposite* p, const char* title, FXuint opts = LAYOUT_FILL_X) {
	FXGroupBox* g = new FXGroupBox(p, title, GROUPBOX_TITLE_LEFT | FRAME_GROOVE | opts, 0,0,0,0, 8,8,4,8);
	return new FXVerticalFrame(g, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,4);
}
inline mmc::List* listBox(FXComposite* p, FXint height, std::vector<std::pair<const char*, int> > cols, FXuint opts = 0) {
	FXPacker* f = new FXPacker(p, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | (height ? LAYOUT_FIX_HEIGHT : LAYOUT_FILL_Y) | opts, 0,0,0,height, 0,0,0,0);
	mmc::List* l = new mmc::List(f, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	for (auto& c : cols) l->appendHeader(c.first, NULL, c.second);
	return l;
}
inline void setOn(FXWindow* w, bool on) {
	if (on) w->enable(); else w->disable();
	for (FXWindow* c = w->getFirst(); c; c = c->getNext()) setOn(c, on);
}
inline bool browseDir(FXWindow* owner, FXTextField* f) {
	if (remote::active()) {
		information(owner, MBOX_OK, "Ordner suchen", "Die Ordner von %s lassen sich hier nicht durchsuchen.\n\nGeben Sie den Pfad direkt ein.", remote::name().c_str());
		return false;
	}
	const FXString d = FXDirDialog::getOpenDirectory(owner, "Ordner suchen", f->getText().empty() ? FXString("/var/www") : f->getText());
	if (!d.empty()) f->setText(d);
	return !d.empty();
}

} // namespace ice2kui
