// wizard08.h -- Assistent im Stil von Windows Server 2008: links die Schritte,
// oben ein weißer Kopf. "Fertig stellen" geht jederzeit; was fehlt, prüfen die
// Seiten der Reihe nach.
//
//   Wizard08 w(this, "Assistent ...", icon);
//   FXVerticalFrame* p = w.page("Name angeben");
//   w.leave([&] { return pruefen(); }, feld);
//   w.finishing([&] { return ausfuehren(); });
//   w.execute(PLACEMENT_OWNER);
#pragma once

#include "dlg.h"

namespace ice2kui {

class Wizard08 : public Dlg {
	struct Page { FXString title; FXLabel* step; std::function<bool()> leave; FXWindow* focus = NULL; std::function<void()> enter; };
	std::vector<Page> list;
	FXVerticalFrame* steps;
	FXSwitcher* pages;
	FXLabel* head;
	FXButton *back, *next, *done;
	FXFont *bold;
	std::function<bool()> action;
	int current = 0;

	bool leavePage() {
		if (!list[current].leave || list[current].leave()) return true;
		if (list[current].focus) list[current].focus->setFocus();
		return false;
	}
	void showPage(int n) {
		current = n;
		if (list[n].enter) list[n].enter();
		pages->setCurrent(n);
		head->setText(list[n].title);
		for (int i = 0; i < (int)list.size(); i++) {
			const bool on = i == n;
			list[i].step->setBackColor(on ? getApp()->getSelbackColor() : FXRGB(255, 255, 255));
			list[i].step->setTextColor(on ? getApp()->getSelforeColor() : getApp()->getForeColor());
		}
		const bool last = n == (int)list.size() - 1;
		setOn(back, n > 0);
		setOn(next, !last);
		setOn(done, last || !onlyAtEnd);
		next->setButtonStyle(last ? 0 : BUTTON_DEFAULT);
		done->setButtonStyle(last ? BUTTON_DEFAULT : 0);
		FXWindow* f = list[n].focus && list[n].focus->isEnabled() ? list[n].focus : last ? done : next;
		if (f->id()) f->setFocus();
	}
public:
	// "Fertig stellen" erst auf der letzten Seite, wo die Zusammenfassung steht
	bool onlyAtEnd = false;

	Wizard08(FXWindow* owner, const FXString& title, FXIcon* icon, int width = 690, int height = 430) : Dlg(owner, title, 0) {
		FXFontDesc fd;
		getApp()->getNormalFont()->getFontDesc(fd);
		fd.size = fd.size * 14 / 10;
		bold = new FXFont(getApp(), fd);
		FXVerticalFrame* m = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		FXHorizontalFrame* h = new FXHorizontalFrame(m, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,56, 14,8,0,0, 12,0);
		h->setBackColor(FXRGB(255, 255, 255));
		(new FXLabel(h, "", icon, LAYOUT_CENTER_Y))->setBackColor(FXRGB(255, 255, 255));
		head = new FXLabel(h, title, NULL, LAYOUT_CENTER_Y | JUSTIFY_LEFT);
		head->setBackColor(FXRGB(255, 255, 255));
		head->setFont(bold);
		new FXHorizontalSeparator(m, SEPARATOR_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		FXHorizontalFrame* c = new FXHorizontalFrame(m, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,width,height, 0,0,0,0, 0,0);
		steps = new FXVerticalFrame(c, LAYOUT_FIX_WIDTH | LAYOUT_FILL_Y, 0,0,196,0, 0,0,10,0, 0,2);
		steps->setBackColor(FXRGB(255, 255, 255));
		pages = new FXSwitcher(c, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
		new FXHorizontalSeparator(m, SEPARATOR_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		FXHorizontalFrame* b = new FXHorizontalFrame(m, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 10,10,10,10, 6,0);
		back = button(b, "< &Zurück", [this] { showPage(current - 1); });
		enter = [this] { if (current == (int)list.size() - 1) finishNow(); else if (leavePage()) showPage(current + 1); };
		next = button(b, "&Weiter >", enter, BUTTON_DEFAULT | BUTTON_INITIAL);
		done = button(b, "&Fertig stellen", [this] { finishNow(); });
		button(b, "Abbrechen", [this] { finish(false); });
	}
	virtual ~Wizard08() { delete bold; }

	void finishNow() {
		if (onlyAtEnd && current < (int)list.size() - 1) return;
		while (current < (int)list.size() - 1) { if (!leavePage()) return; showPage(current + 1); }
		if (leavePage() && (!action || action())) finish(true);
	}
	FXVerticalFrame* page(const FXString& title) {
		Page p;
		p.title = title;
		p.step = new FXLabel(steps, title, NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 12,4,3,3);
		p.step->setBackColor(FXRGB(255, 255, 255));
		list.push_back(p);
		return new FXVerticalFrame(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 18,18,14,8, 0,8);
	}
	// Gelten für die zuletzt angelegte Seite.
	void leave(std::function<bool()> f, FXWindow* focus = NULL) { list.back().leave = f; list.back().focus = focus; }
	void entering(std::function<void()> f) { list.back().enter = f; }
	void finishing(std::function<bool()> f) { action = f; }
	virtual void create() { Dlg::create(); showPage(0); }
};

} // namespace ice2kui
