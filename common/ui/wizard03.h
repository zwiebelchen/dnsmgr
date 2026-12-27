// wizard03.h -- Bausteine für Fenster und Assistenten im Stil von
// Windows Server 2003: Verweise, Kopfleiste mit Titel, Untertitel und
// Symbol, laufender Balken. Maße aus Bildschirmfotos (deutsches 2003 R2).
// Header-only, von srvcfg und dcpromo benutzt.
#pragma once
#include <fx.h>
#include <fxkeys.h>
#include <cstring>

namespace wiz03 {

static const FXColor WHITE = FXRGB(255,255,255);
static const FXColor NAVY  = FXRGB(10,36,106);
static const FXColor LINK  = FXRGB(0,0,128);

// Schrift aus der Normalschrift abgeleitet (Größe in Zehntelpunkt).
inline FXFont* font(FXApp* app, int decipoints, bool bold) {
	FXFontDesc d;
	app->getNormalFont()->getFontDesc(d);
	strncpy(d.face, "Tahoma", sizeof(d.face) - 1);
	d.size = decipoints;
	d.weight = bold ? FXFont::Bold : FXFont::Normal;
	return new FXFont(app, d);
}

// Text an fester Stelle auf einem Untergrund.
inline FXLabel* text(FXComposite* p, const FXString& t, int x, int y, FXColor bg, FXFont* f = NULL) {
	FXLabel* l = new FXLabel(p, t, NULL, LAYOUT_FIX_X | LAYOUT_FIX_Y | JUSTIFY_LEFT, x, y, 0, 0, 0,0,0,0);
	l->setBackColor(bg);
	if (f) l->setFont(f);
	return l;
}

// Große fette Überschrift. Die freie Tahoma Bold (Wine, auch in ice2k) ist
// nur in kleinen Größen wirklich fett, die Umrisse darüber nicht -- deshalb
// zweimal mit einem Pixel Versatz gezeichnet.
class Heading : public FXLabel {
public:
	Heading(FXComposite* p, const FXString& t, int x, int y, FXColor bg, FXColor fg, FXFont* f)
		: FXLabel(p, t, NULL, LAYOUT_FIX_X | LAYOUT_FIX_Y | JUSTIFY_LEFT, x, y, 0, 0, 0,2,0,0) {
		setBackColor(bg);
		setTextColor(fg);
		setFont(f);
	}
	virtual long handle(FXObject* s, FXSelector sel, void* ptr) {
		if (FXSELTYPE(sel) != SEL_PAINT) return FXLabel::handle(s, sel, ptr);
		FXDCWindow dc(this, (FXEvent*)ptr);
		dc.setForeground(backColor);
		dc.fillRectangle(0, 0, width, height);
		dc.setForeground(textColor);
		dc.setFont(font);
		const FXString t = getText();
		int y = font->getFontAscent();
		for (int i = 0; i <= t.contains('\n'); i++) {
			const FXString l = t.section('\n', i);
			dc.drawText(0, y, l.text(), l.length());
			dc.drawText(1, y, l.text(), l.length());
			y += font->getFontHeight();
		}
		return 1;
	}
};

// Verweis: Mauszeiger Hand, unterstrichen beim Überfahren (Serververwaltung)
// oder immer (Assistent). Sendet SEL_COMMAND.
class Link : public FXLabel {
	FXDECLARE(Link)
	bool always = false, over = false;
protected:
	Link() {}
public:
	Link(FXComposite* p, const FXString& t, int x, int y, FXObject* tgt, FXSelector sel, FXColor bg, FXColor fg, bool underline)
		: FXLabel(p, t, NULL, LAYOUT_FIX_X | LAYOUT_FIX_Y | JUSTIFY_LEFT, x, y, 0, 0, 0,0,0,1), always(underline) {
		flags |= FLAG_ENABLED;
		setTarget(tgt);
		setSelector(sel);
		setBackColor(bg);
		setTextColor(fg);
		setDefaultCursor(getApp()->getDefaultCursor(DEF_HAND_CURSOR));
	}
	virtual bool canFocus() const { return true; }
	long onPaint(FXObject* s, FXSelector sel, void* ptr) {
		FXLabel::onPaint(s, sel, ptr);
		FXDCWindow dc(this);
		if (always || over) {
			dc.setForeground(textColor);
			int y = padtop + font->getFontAscent() + 1;
			const FXString& t = getText();
			for (int from = 0; from <= t.length(); ) {
				int nl = t.find('\n', from);
				if (nl < 0) nl = t.length();
				dc.drawLine(padleft, y, padleft + font->getTextWidth(t.mid(from, nl - from)) - 1, y);
				y += font->getFontHeight();
				from = nl + 1;
			}
		}
		if (hasFocus()) dc.drawFocusRectangle(0, 0, width, height);
		return 1;
	}
	long onEnter(FXObject* s, FXSelector sel, void* p) { FXLabel::onEnter(s, sel, p); over = true; update(); return 1; }
	long onLeave(FXObject* s, FXSelector sel, void* p) { FXLabel::onLeave(s, sel, p); over = false; update(); return 1; }
	long onFocusChange(FXObject* s, FXSelector sel, void* p) {
		if (FXSELTYPE(sel) == SEL_FOCUSIN) FXLabel::onFocusIn(s, sel, p); else FXLabel::onFocusOut(s, sel, p);
		update();
		return 1;
	}
	long onPress(FXObject*, FXSelector, void*) { return 1; }
	long onRelease(FXObject*, FXSelector, void*) {
		if (isEnabled() && target) target->tryHandle(this, FXSEL(SEL_COMMAND, message), NULL);
		return 1;
	}
	long onKey(FXObject* s, FXSelector sel, void* p) {
		FXEvent* e = (FXEvent*)p;
		if (e->code == KEY_Return || e->code == KEY_KP_Enter || e->code == KEY_space) return onRelease(s, sel, p);
		return FXLabel::onKeyPress(s, sel, p);
	}
};
FXDEFMAP(Link) LinkMap[] = {
	FXMAPFUNC(SEL_PAINT, 0, Link::onPaint),
	FXMAPFUNC(SEL_ENTER, 0, Link::onEnter),
	FXMAPFUNC(SEL_LEAVE, 0, Link::onLeave),
	FXMAPFUNC(SEL_FOCUSIN, 0, Link::onFocusChange),
	FXMAPFUNC(SEL_FOCUSOUT, 0, Link::onFocusChange),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, 0, Link::onPress),
	FXMAPFUNC(SEL_LEFTBUTTONRELEASE, 0, Link::onRelease),
	FXMAPFUNC(SEL_KEYPRESS, 0, Link::onKey),
};
FXIMPLEMENT(Link, FXLabel, LinkMap, ARRAYNUMBER(LinkMap))

// Kopfleiste eines Assistenten: weiß, fetter Titel, Untertitel, Symbol
// rechts, darunter eine Trennlinie.
class Header : public FXPacker {
	FXLabel *title, *sub;
public:
	Header(FXComposite* p, FXIcon* icon, int w, int h, int tx, int sx)
		: FXPacker(p, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,w,h, 0,0,0,0, 0,0) {
		setBackColor(WHITE);
		title = text(this, "", tx, 10, WHITE, font(getApp(), 80, true));
		sub = text(this, "", sx, 25, WHITE);
		FXLabel* ic = new FXLabel(this, "", icon, LAYOUT_FIX_X | LAYOUT_FIX_Y, w - 56, 5, 0, 0, 0,0,0,0);
		ic->setBackColor(WHITE);
	}
	void set(const FXString& t, const FXString& s) { title->setText(t); sub->setText(s); }
};

// Balken aus Blöcken, der hin und her läuft, solange gewartet wird.
class Marquee : public FXFrame {
	FXDECLARE(Marquee)
	int pos = 0, dir = 1;
protected:
	Marquee() {}
public:
	enum { ID_STEP = FXFrame::ID_LAST, ID_LAST };
	Marquee(FXComposite* p, int x, int y, int w)
		: FXFrame(p, FRAME_NONE | LAYOUT_FIX_X | LAYOUT_FIX_Y | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, x, y, w, 12, 0,0,0,0) {}
	virtual ~Marquee() { getApp()->removeTimeout(this, ID_STEP); }
	void start() { getApp()->addTimeout(this, ID_STEP, 80); }
	void stop() { getApp()->removeTimeout(this, ID_STEP); }
	long onStep(FXObject*, FXSelector, void*) {
		const int n = width / 8 - 3;
		pos += dir;
		if (pos >= n || pos <= 0) dir = -dir;
		update();
		getApp()->addTimeout(this, ID_STEP, 80);
		return 1;
	}
	long onPaint(FXObject*, FXSelector, void* ptr) {
		FXDCWindow dc(this, (FXEvent*)ptr);
		dc.setForeground(getApp()->getBaseColor());
		dc.fillRectangle(0, 0, width, height);
		dc.setForeground(NAVY);
		for (int i = 0; i < 3; i++) dc.fillRectangle((pos + i) * 8 + 1, 2, 6, height - 4);
		return 1;
	}
};
FXDEFMAP(Marquee) MarqueeMap[] = {
	FXMAPFUNC(SEL_PAINT, 0, Marquee::onPaint),
	FXMAPFUNC(SEL_TIMEOUT, Marquee::ID_STEP, Marquee::onStep),
};
FXIMPLEMENT(Marquee, FXFrame, MarqueeMap, ARRAYNUMBER(MarqueeMap))

} // namespace wiz03
