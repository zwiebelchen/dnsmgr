// wizard2k.h -- Assistent im Stil von Windows 2000: Willkommens- und
// Abschlussseite mit Bild links, dazwischen Seiten mit weißem Kopf.
//
// Seiten der Reihe nach mit outer()/inner() anlegen; leave() nach einer
// Seite legt fest, was "Weiter" prüft und welches Feld den Fokus bekommt.
#pragma once

#include <FXPNGImage.h>
#include "dlg.h"

namespace ice2kui {

class Wizard : public Dlg {
	struct Page { std::function<bool()> leave; FXWindow* focus = NULL; std::function<void()> enter; };
	std::vector<Page> list;
	FXSwitcher* pages;
	FXButton *back, *next;
	FXImage *mark, *head;
	FXFont* bold;
	int page = 0;

	FXLabel* white(FXComposite* p, const FXString& t, FXFont* f = NULL) {
		FXLabel* l = text(p, t);
		l->setBackColor(FXRGB(255, 255, 255));
		if (f) l->setFont(f);
		return l;
	}
	void showPage(int n) {
		const bool last = n == (int)list.size() - 1;
		page = n;
		if (list[n].enter) list[n].enter();
		pages->setCurrent(n);
		setOn(back, n > 0 && (!last || pending));
		next->setText(last ? "&Fertig stellen" : "&Weiter >");
		FXWindow* f = list[n].focus ? list[n].focus : next;
		if (f->id()) f->setFocus();
	}
public:
	// Die Arbeit beginnt erst nach "Fertig stellen": Auf der letzten Seite gehen
	// dann "Zurück" und "Abbrechen" noch. Sonst ist dort schon alles getan.
	bool pending = false;

	Wizard(FXWindow* owner, const FXString& title, const unsigned char* markPng, const unsigned char* headPng) : Dlg(owner, title, 0) {
		mark = new FXPNGImage(getApp(), markPng, IMAGE_NEAREST);
		head = new FXPNGImage(getApp(), headPng, IMAGE_NEAREST);
		FXFontDesc fd;
		getApp()->getNormalFont()->getFontDesc(fd);
		fd.weight = FXFont::Bold;
		bold = new FXFont(getApp(), fd);
		FXVerticalFrame* m = new FXVerticalFrame(this, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		pages = new FXSwitcher(m, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,503,314, 0,0,0,0);
		new FXHorizontalSeparator(m, SEPARATOR_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		FXHorizontalFrame* b = new FXHorizontalFrame(m, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH, 0,0,0,0, 10,10,10,10, 0,0);
		back = button(b, "< &Zurück", [this] { showPage(page - 1); });
		enter = [this] {
			if (list[page].leave && !list[page].leave()) { if (list[page].focus) list[page].focus->setFocus(); return; }
			if (page == (int)list.size() - 1) finish(true); else showPage(page + 1);
		};
		next = button(b, "&Weiter >", enter, BUTTON_DEFAULT | BUTTON_INITIAL);
		new FXFrame(b, LAYOUT_FIX_WIDTH, 0,0,10,0);
		button(b, "Abbrechen", [this] { finish(!pending && page == (int)list.size() - 1); });
	}
	virtual ~Wizard() { delete mark; delete head; delete bold; }

	// Liefert den Textrahmen, falls die Seite mehr als den Text zeigt.
	FXVerticalFrame* outer(const FXString& title, const FXString& body) {
		FXHorizontalFrame* p = new FXHorizontalFrame(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		p->setBackColor(FXRGB(255, 255, 255));
		new FXImageFrame(p, mark, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,165,314, 0,0,0,0);
		FXVerticalFrame* t = new FXVerticalFrame(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 14,10,16,0, 0,14);
		t->setBackColor(FXRGB(255, 255, 255));
		white(t, title, bold);
		white(t, body);
		list.push_back(Page());
		return t;
	}
	FXVerticalFrame* inner(const FXString& title, const FXString& sub) {
		FXVerticalFrame* p = new FXVerticalFrame(pages, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
		FXHorizontalFrame* h = new FXHorizontalFrame(p, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,59, 0,8,0,0, 0,0);
		h->setBackColor(FXRGB(255, 255, 255));
		FXVerticalFrame* t = new FXVerticalFrame(h, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 15,0,9,0, 0,2);
		t->setBackColor(FXRGB(255, 255, 255));
		white(t, title, bold);
		white(t, sub)->setPadLeft(16);
		new FXImageFrame(h, head, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT | LAYOUT_CENTER_Y | LAYOUT_RIGHT, 0,0,32,32, 0,0,0,0);
		new FXHorizontalSeparator(p, SEPARATOR_GROOVE | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
		list.push_back(Page());
		return new FXVerticalFrame(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 40,40,16,8, 0,6);
	}
	// Gelten für die zuletzt angelegte Seite.
	void leave(std::function<bool()> f, FXWindow* focus = NULL) { list.back().leave = f; list.back().focus = focus; }
	void entering(std::function<void()> f) { list.back().enter = f; }
	virtual void create() { Dlg::create(); showPage(0); }
};

} // namespace ice2kui
