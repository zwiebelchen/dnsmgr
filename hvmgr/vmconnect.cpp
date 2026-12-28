// vmconnect.cpp -- "Verbindung mit virtuellem Computer"
//
// Eigener Prozess (hvmgr --connect=KENNUNG), wie vmconnect.exe im Original.
// Das Bild kommt über VNC. QEMU lauscht damit nur auf 127.0.0.1 des Servers;
// zu einem anderen Server führt ein Tunnel durch die SSH-Verbindung.
#include "hvdialogs.h"
#include "res/foxres.h"
#include "../common/mmc/mmc.h"
#include "../common/remote/connect.h"
#include "../common/ui/dlg.h"

#include <FXPNGIcon.h>
#include <arpa/inet.h>
#include <cstring>
#include <ctime>
#include <rfb/rfbclient.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace ice2kui;

class VmWindow : public FXMainWindow {
	FXDECLARE(VmWindow)
	VmWindow() {}
	hv::Libvirt* virt = NULL;
	hv::Vm vm;
	bool found = false;
	FXScrollArea* area = NULL;
	FXCanvas* canvas;
	FXLabel *left, *rightText;
	FXToolBar* bar;
	FXComposite* strip;
	FXFont* big = NULL;
	FXImage* image = NULL;
	rfbClient* c = NULL;
	FXInputHandle watched = -1;
	std::string password, tunnel, problem;
	std::vector<FXColor> pixels;
	bool dirty = false, fresh = false;
	int buttons = 0;
	std::vector<FXuint> down;                 // gedrückte Tasten im Gast
	time_t retry = 0;
	std::vector<FXButton*> tools;

	static char TAG;
	static VmWindow* self(rfbClient* c) { return (VmWindow*)rfbClientGetClientData(c, &TAG); }
	static rfbBool resize(rfbClient* c) {
		VmWindow* w = self(c);
		if (c->width < 1 || c->height < 1 || c->width > 8192 || c->height > 8192) return FALSE;
		w->pixels.assign((size_t)c->width * c->height, FXRGB(0, 0, 0));
		c->frameBuffer = (uint8_t*)w->pixels.data();
		w->fresh = true;
		return TRUE;
	}
	static char* secret(rfbClient* c) { return strdup(self(c)->password.c_str()); }
	static void update(rfbClient* c, int, int, int, int) { self(c)->dirty = true; }
public:
	enum { ID_TICK = FXMainWindow::ID_LAST, ID_VNC, ID_CANVAS, ID_CAD, ID_TYPE, ID_SHOT, ID_DVD, ID_EJECT, ID_SETTINGS, ID_ABOUT, ID_SNAPSHOT, ID_POWER, ID_POWER_LAST = ID_POWER + 10 };

	VmWindow(FXApp* a, hv::Libvirt* v, const hv::Vm& m) : FXMainWindow(a, "", NULL, NULL, DECOR_ALL, 0,0, 740,560), virt(v), vm(m), found(true) {
		setMiniIcon(new FXPNGIcon(a, resico_hv_vm, 0, IMAGE_NEAREST));
		FXMenuBar* menu = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
		auto ic = [&](const unsigned char* d) { return new FXPNGIcon(a, d, 0, IMAGE_NEAREST); };
		auto pane = [&](const char* t) { FXMenuPane* p = mmc::newMenuPane(this); new FXMenuTitle(menu, t, NULL, p); return p; };
		FXMenuPane* p = pane("&Datei");
		new FXMenuCommand(p, "&Einstellungen...", ic(resico_hv_settings), this, ID_SETTINGS);
		new FXMenuSeparator(p);
		new FXMenuCommand(p, "&Beenden", NULL, this, ID_CLOSE);
		p = pane("&Aktion");
		new FXMenuCommand(p, "&STRG+ALT+ENTF", ic(resico_hv_cad), this, ID_CAD);
		new FXMenuSeparator(p);
		static const struct { const char* text; const char* tip; const unsigned char* icon; hv::Action act; } A[] = {
			{ "S&tarten", "Starten", resico_hv_start, hv::START }, { "&Ausschalten...", "Ausschalten", resico_hv_off, hv::TURN_OFF },
			{ "&Herunterfahren...", "Herunterfahren", resico_hv_shutdown, hv::SHUTDOWN }, { "Ne&u starten...", "Neu starten", resico_hv_reset, hv::REBOOT }, { "S&peichern", "Speichern", resico_hv_save, hv::SAVE },
			{ "A&nhalten", "Anhalten", resico_hv_pause, hv::PAUSE }, { "&Fortsetzen", "Fortsetzen", resico_hv_reset, hv::RESUME }, { "&Zurücksetzen...", "Zurücksetzen", resico_hv_refresh, hv::RESET } };
		for (auto& x : A) new FXMenuCommand(p, x.text, ic(x.icon), this, ID_POWER + x.act);
		new FXMenuSeparator(p);
		new FXMenuCommand(p, fx(wordSnapshot()) + "...", ic(resico_hv_snap), this, ID_SNAPSHOT);
		p = pane("&Medien");
		new FXMenuCommand(p, "&DVD einlegen...", ic(resico_hv_dvd), this, ID_DVD);
		new FXMenuCommand(p, "DVD aus&werfen", NULL, this, ID_EJECT);
		p = pane("&Zwischenablage");
		new FXMenuCommand(p, "&Text aus Zwischenablage eingeben", NULL, this, ID_TYPE);
		new FXMenuCommand(p, "&Bildschirm aufzeichnen", NULL, this, ID_SHOT);
		p = pane("&?");
		new FXMenuCommand(p, "&Info...", NULL, this, ID_ABOUT);

		bar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED, 0,0,0,0, 4,4,2,2, 0,0);
		auto tool = [&](const char* t, const unsigned char* d, FXSelector s) { new FXButton(bar, FXString("\t") + t, ic(d), this, s, BUTTON_TOOLBAR | FRAME_RAISED); };
		tool("STRG+ALT+ENTF", resico_hv_cad, ID_CAD);
		new FXVerticalSeparator(bar);
		for (auto& x : A) tool(x.tip, x.icon, ID_POWER + x.act);
		new FXVerticalSeparator(bar);
		tool(wordSnapshot().c_str(), resico_hv_snap, ID_SNAPSHOT);
		new FXToolTip(a);
		strip = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X, 0,0,0,0, 0,0,2,0, 2,0);
		left = new FXLabel(strip, " ", NULL, FRAME_SUNKEN | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,1,1);
		rightText = new FXLabel(strip, "Kein Bild", NULL, FRAME_SUNKEN | JUSTIFY_LEFT, 0,0,0,0, 4,4,1,1);
		canvas = new FXCanvas(this, this, ID_CANVAS, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		canvas->setBackColor(FXRGB(0, 0, 0));
		canvas->enable();
		FXFontDesc fd;
		a->getNormalFont()->getFontDesc(fd);
		fd.size = fd.size * 14 / 10;
		big = new FXFont(a, fd);
		status();
	}
	virtual ~VmWindow() { stop(); delete image; delete big; }
	virtual void create() {
		FXMainWindow::create();
		big->create();
		canvas->setDefaultCursor(getApp()->getDefaultCursor(DEF_CROSSHAIR_CURSOR));
		canvas->setDragCursor(getApp()->getDefaultCursor(DEF_CROSSHAIR_CURSOR));
		show(PLACEMENT_SCREEN);
		canvas->setFocus();
		getApp()->addTimeout(this, ID_TICK, 100);
	}

	void status() {
		setTitle(fx(vm.name) + " auf " + fx(remote::hostname()) + " - Verbindung mit virtuellem Computer");
		left->setText("Status: " + fx(hv::phaseText(vm.phase)));
		rightText->setText(c && image ? FXString(std::to_string(image->getWidth()).c_str()) + " x " + std::to_string(image->getHeight()).c_str() : FXString("Kein Bild"));
	}

	// Zum Anschluss auf dem Server; dort direkt, sonst durch den Tunnel
	bool start() {
		hv::Console k;
		problem.clear();
		if (!virt->console(vm.id, k, problem)) return false;
		if (k.port <= 0) { problem = "Der Bildschirm ist noch nicht bereit."; return false; }
		password = k.password;
		c = rfbGetClient(8, 3, 4);
		rfbClientSetClientData(c, &TAG, this);
		// Dieselbe Anordnung wie FXColor: Rot im untersten Byte
		c->format.redShift = 0; c->format.greenShift = 8; c->format.blueShift = 16;
		c->MallocFrameBuffer = resize;
		c->canHandleNewFBSize = TRUE;
		c->GetPassword = secret;
		c->GotFrameBufferUpdate = update;
		c->appData.useRemoteCursor = FALSE;
		c->appData.encodingsString = remote::active() ? "tight zrle hextile raw" : "hextile raw";
		c->connectTimeout = 5;
		free(c->serverHost);
		if (remote::active()) {
			remote::Target t;
			std::string e, o;
			remote::parse(remote::state().target, t, e);
			tunnel = remote::socketDir() + "/vnc-" + std::to_string(getpid());
			unlink(tunnel.c_str());
			remote::Args a = remote::sshArgs(t);
			forward = tunnel + ":127.0.0.1:" + std::to_string(k.port);
			a.insert(a.end(), { "-O", "forward", "-L", forward, "--", t.host });
			if (remote::run(a, o, &e, true) != 0) { problem = "Der Tunnel zum Server kam nicht zustande.\n" + e; tunnel.clear(); c->serverHost = NULL; rfbClientCleanup(c); c = NULL; return false; }
			c->serverHost = strdup(tunnel.c_str());
		} else { c->serverHost = strdup("127.0.0.1"); c->serverPort = k.port; }
		if (!rfbInitClient(c, NULL, NULL)) {          // gibt c bei einem Fehler selbst frei
			c = NULL;
			problem = "Die Verbindung mit dem Bildschirm des virtuellen Computers ist fehlgeschlagen.";
			stop();
			return false;
		}
		watched = c->sock;
		getApp()->addInput(watched, INPUT_READ, this, ID_VNC);
		return true;
	}
	void stop() {
		if (watched >= 0) { getApp()->removeInput(watched, INPUT_READ); watched = -1; }
		if (c) { c->frameBuffer = NULL; rfbClientCleanup(c); c = NULL; }
		if (!tunnel.empty()) {
			remote::Target t;
			std::string e, o;
			remote::parse(remote::state().target, t, e);
			remote::Args a = remote::sshArgs(t);
			a.insert(a.end(), { "-O", "cancel", "-L", forward, "--", t.host });
			remote::run(a, o, NULL, true);
			unlink(tunnel.c_str());
			tunnel.clear();
		}
		delete image;
		image = NULL;
		buttons = 0;
		down.clear();
	}
	std::string forward;

	void refresh() {
		std::vector<hv::Vm> all;
		std::string e;
		if (!virt->list(all, e)) return;
		bool here = false;
		const hv::Phase was = vm.phase;
		for (auto& v : all) if (v.id == vm.id) { vm = v; here = true; }
		if (!here && found) { found = false; stop(); vm.phase = hv::OTHER; problem = "Den virtuellen Computer gibt es nicht mehr."; }
		if (was != vm.phase) { retry = 0; canvas->update(); }
	}
	long onTick(FXObject*, FXSelector, void*) {
		if (!g_busy) {
			refresh();
			const bool on = vm.phase == hv::RUNNING || vm.phase == hv::PAUSED;
			if (!on && c) { stop(); canvas->update(); }
			if (on && !c && time(NULL) >= retry) { if (!start()) retry = time(NULL) + 5; canvas->update(); }
			status();
		}
		getApp()->addTimeout(this, ID_TICK, 2000);
		return 1;
	}
	long onVnc(FXObject*, FXSelector, void*) {
		if (!c) return 1;
		dirty = false;
		do {
			if (!HandleRFBServerMessage(c)) { stop(); retry = time(NULL) + 1; canvas->update(); status(); return 1; }
		} while (c->buffered > 0);
		if (fresh) {
			fresh = false;
			delete image;
			image = new FXImage(getApp(), pixels.data(), IMAGE_KEEP | IMAGE_NEAREST, c->width, c->height);
			image->create();
			// Fenster an das Bild anpassen, soweit der Bildschirm reicht
			if (!isMaximized()) resizeTo(std::min(getRoot()->getWidth() - 20, std::max(620, c->width + getWidth() - canvas->getWidth())), std::min(getRoot()->getHeight() - 50, c->height + getHeight() - canvas->getHeight()));
			status();
			dirty = true;
		}
		if (dirty && image) { image->render(); paint(); }
		return 1;
	}
	void resizeTo(int w, int h) { FXMainWindow::resize(w, h); }
	int ox() const { return image ? std::max(0, (canvas->getWidth() - image->getWidth()) / 2) : 0; }
	int oy() const { return image ? std::max(0, (canvas->getHeight() - image->getHeight()) / 2) : 0; }
	void paint() {
		FXDCWindow dc(canvas);
		if (image) {
			const int x = ox(), y = oy(), w = image->getWidth(), h = image->getHeight();
			dc.drawImage(image, x, y);
			dc.setForeground(FXRGB(0, 0, 0));
			dc.fillRectangle(0, 0, canvas->getWidth(), y);
			dc.fillRectangle(0, y + h, canvas->getWidth(), canvas->getHeight());
			dc.fillRectangle(0, y, x, h);
			dc.fillRectangle(x + w, y, canvas->getWidth(), h);
			return;
		}
		dc.setForeground(FXRGB(0, 0, 0));
		dc.fillRectangle(0, 0, canvas->getWidth(), canvas->getHeight());
		dc.setForeground(FXRGB(255, 255, 255));
		dc.setFont(big);
		std::string t;
		const std::string n = "\"" + vm.name + "\"";
		if (!problem.empty()) t = problem;
		else if (vm.phase == hv::OFF) t = "Der virtuelle Computer " + n + " ist ausgeschaltet.\n\nWählen Sie zum Starten im Menü \"Aktion\" den Befehl \"Starten\".";
		else if (vm.phase == hv::SAVED) t = "Der virtuelle Computer " + n + " ist gespeichert.\n\nWählen Sie zum Fortsetzen im Menü \"Aktion\" den Befehl \"Starten\".";
		else t = "Verbindung mit " + n + " wird hergestellt...";
		std::istringstream i(t);
		int y = canvas->getHeight() / 2 - 30;
		for (std::string l; std::getline(i, l); y += big->getFontHeight() + 4) dc.drawText((canvas->getWidth() - big->getTextWidth(fx(l))) / 2, y + big->getFontAscent(), fx(l));
	}
	long onPaint(FXObject*, FXSelector, void*) { paint(); return 1; }

	void mouse(const FXEvent* e, int extra = 0) {
		if (!c || !image) return;
		const int x = std::min(std::max(0, e->win_x - ox()), image->getWidth() - 1), y = std::min(std::max(0, e->win_y - oy()), image->getHeight() - 1);
		SendPointerEvent(c, x, y, buttons | extra);
		if (extra) SendPointerEvent(c, x, y, buttons);
	}
	long onMouse(FXObject*, FXSelector sel, void* p) {
		const FXEvent* e = (const FXEvent*)p;
		switch (FXSELTYPE(sel)) {
		case SEL_LEFTBUTTONPRESS: canvas->setFocus(); canvas->grab(); buttons |= 1; break;
		case SEL_LEFTBUTTONRELEASE: canvas->ungrab(); buttons &= ~1; break;
		case SEL_MIDDLEBUTTONPRESS: buttons |= 2; break;
		case SEL_MIDDLEBUTTONRELEASE: buttons &= ~2; break;
		case SEL_RIGHTBUTTONPRESS: canvas->setFocus(); buttons |= 4; break;
		case SEL_RIGHTBUTTONRELEASE: buttons &= ~4; break;
		case SEL_MOUSEWHEEL: mouse(e, e->code > 0 ? 8 : 16); return 1;
		}
		mouse(e);
		return 1;
	}
	void key(FXuint k, bool press) {
		if (!c) return;
		const auto i = std::find(down.begin(), down.end(), k);
		if (press && i == down.end()) down.push_back(k); else if (!press && i != down.end()) down.erase(i);
		SendKeyEvent(c, k, press);
	}
	long onKey(FXObject*, FXSelector sel, void* p) {
		// FOX liefert X11-Tastennummern, dieselben benutzt VNC
		key(((const FXEvent*)p)->code, FXSELTYPE(sel) == SEL_KEYPRESS);
		return 1;
	}
	// Verlässt der Fokus das Fenster, bliebe z.B. Alt im Gast gedrückt
	long onFocusOut(FXObject*, FXSelector, void*) { while (!down.empty()) key(down.back(), false); return 0; }

	long onCad(FXObject*, FXSelector, void*) { for (int i = 0; i < 2; i++) for (FXuint k : { 0xffe3u, 0xffe9u, 0xffffu }) key(k, i == 0); canvas->setFocus(); return 1; }
	long onUpdConnected(FXObject* o, FXSelector, void*) { o->handle(this, FXSEL(SEL_COMMAND, c ? ID_ENABLE : ID_DISABLE), NULL); return 1; }
	long onType(FXObject*, FXSelector, void*) {
		FXString t;
		if (!getDNDData(FROM_CLIPBOARD, utf8Type, t) && !getDNDData(FROM_CLIPBOARD, stringType, t)) { ice2kui::information(this, MBOX_OK, TITLE, "Die Zwischenablage enthält keinen Text."); return 1; }
		for (FXint i = 0; c && i < t.length(); i = t.inc(i)) {
			const FXwchar w = t.wc(i);
			if (w == '\r') continue;
			const FXuint k = w == '\n' ? 0xff0d : w == '\t' ? 0xff09 : w < 256 ? w : 0x01000000 | w;
			// Umschalt für Großbuchstaben ergänzt QEMU anhand der Tastennummer
			key(k, true); key(k, false);
		}
		return 1;
	}
	long onShot(FXObject*, FXSelector, void*) {
		if (!image) return 1;
		const FXString n = FXFileDialog::getSaveFilename(this, "Bildschirm speichern", fx(vm.name) + ".png", "PNG-Bild (*.png)");
		if (n.empty()) return 1;
		FXFileStream s;
		std::vector<FXColor> p = pixels;
		for (FXColor& x : p) x |= 0xff000000;
		if (!s.open(n, FXStreamSave) || !fxsavePNG(s, p.data(), image->getWidth(), image->getHeight())) ice2kui::error(this, MBOX_OK, TITLE, "Das Bild konnte nicht gespeichert werden.");
		s.close();
		return 1;
	}

	static bool allowed(hv::Phase p, int a) {
		switch (a) {
		case hv::START: return p == hv::OFF || p == hv::SAVED;
		case hv::RESUME: return p == hv::PAUSED;
		case hv::PAUSE: case hv::SHUTDOWN: case hv::REBOOT: return p == hv::RUNNING;
		case hv::TURN_OFF: case hv::SAVE: case hv::RESET: return p == hv::RUNNING || p == hv::PAUSED;
		}
		return false;
	}
	long onUpdPower(FXObject* o, FXSelector sel, void*) { o->handle(this, FXSEL(SEL_COMMAND, allowed(vm.phase, FXSELID(sel) - ID_POWER) ? ID_ENABLE : ID_DISABLE), NULL); return 1; }
	long onPower(FXObject*, FXSelector sel, void*) {
		const hv::Action a = (hv::Action)(FXSELID(sel) - ID_POWER);
		const char* q = a == hv::TURN_OFF ? "Möchten Sie den virtuellen Computer wirklich ausschalten?\n\nNicht gespeicherte Daten gehen verloren." : a == hv::SHUTDOWN ? "Möchten Sie das Betriebssystem im virtuellen Computer herunterfahren?" : a == hv::REBOOT ? "Möchten Sie das Betriebssystem im virtuellen Computer neu starten?" : a == hv::RESET ? "Möchten Sie den virtuellen Computer wirklich zurücksetzen?\n\nNicht gespeicherte Daten gehen verloren." : NULL;
		if (q && ice2kui::question(this, MBOX_YES_NO, TITLE, "%s", q) != MBOX_CLICKED_YES) return 1;
		std::string e;
		if (!changePower(this, "Der Status wird geändert...", virt, virt, vm, a, e)) ice2kui::error(this, MBOX_OK, TITLE, "Der Status konnte nicht geändert werden.\n\n%s", e.c_str());
		refresh();
		status();
		canvas->setFocus();
		return 1;
	}
	long onSnapshot(FXObject*, FXSelector, void*) {
		char b[64];
		const time_t t = time(NULL);
		struct tm m;
		localtime_r(&t, &m);
		strftime(b, sizeof b, " - (%d.%m.%Y - %H:%M:%S)", &m);
		Dlg d(this, fx(wordSnapshot()) + "name");
		FXTextField* f;
		d.okCancel([&] { return !trimmed(f->getText()).empty(); });
		text(&d, "&Name:");
		f = field(&d, vm.name + b, 46);
		d.focus(f);
		if (!d.execute(PLACEMENT_OWNER)) return 1;
		std::string e;
		const std::string n = trimmed(f->getText());
		if (!work(this, fx(wordSnapshot()) + " wird erstellt...", [&] { return virt->takeSnapshot(vm, n, e); })) ice2kui::error(this, MBOX_OK, TITLE, "%s konnte nicht erstellt werden.\n\n%s", wordSnapshot().c_str(), e.c_str());
		return 1;
	}
	void media(const std::string& path) {
		hv::Config k;
		std::string e, dev;
		if (virt->config(vm.id, k, e)) for (auto& d : k.disks) if (dev.empty() && d.kind == hv::Disk::DVD) dev = d.dev;
		if (dev.empty()) { ice2kui::error(this, MBOX_OK, TITLE, "Der virtuelle Computer hat kein DVD-Laufwerk."); return; }
		if (!virt->insert(vm.id, dev, path, e)) ice2kui::error(this, MBOX_OK, TITLE, "Das Medium konnte nicht gewechselt werden.\n\n%s", e.c_str());
	}
	long onDvd(FXObject*, FXSelector, void*) {
		Host h;
		h.backend = h.virt = virt;
		h.local = !remote::active();
		h.server = remote::hostname();
		Dlg d(this, "DVD einlegen");
		FXTextField* f;
		std::string p;
		d.okCancel([&] { p = trimmed(f->getText()); const std::string e = hv::checkPath(p); return d.fail(e); });
		text(&d, "&Abbilddatei (ISO):");
		FXHorizontalFrame* r = row(&d);
		f = field(r, "", 46);
		d.button(r, "&Durchsuchen...", [&] { browseFile(&d, h, f, "Abbilddateien (*.iso)\nAlle Dateien (*)"); });
		d.focus(f);
		if (d.execute(PLACEMENT_OWNER)) media(p);
		return 1;
	}
	long onEject(FXObject*, FXSelector, void*) { media(""); return 1; }
	long onSettings(FXObject*, FXSelector, void*) {
		Host h;
		h.backend = h.virt = virt;
		h.local = !remote::active();
		h.server = remote::hostname();
		vmSettings(this, h, vm);
		return 1;
	}
	long onAbout(FXObject*, FXSelector, void*) { ice2kui::information(this, MBOX_OK, "Info", "Verbindung mit virtuellem Computer (ice2k)\n\nDas Bild überträgt QEMU mit VNC."); return 1; }
};
char VmWindow::TAG;

FXDEFMAP(VmWindow) VmWindowMap[] = {
	FXMAPFUNC(SEL_TIMEOUT, VmWindow::ID_TICK, VmWindow::onTick),
	FXMAPFUNC(SEL_IO_READ, VmWindow::ID_VNC, VmWindow::onVnc),
	FXMAPFUNC(SEL_PAINT, VmWindow::ID_CANVAS, VmWindow::onPaint),
	FXMAPFUNC(SEL_MOTION, VmWindow::ID_CANVAS, VmWindow::onMouse),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, VmWindow::ID_CANVAS, VmWindow::onMouse),
	FXMAPFUNC(SEL_LEFTBUTTONRELEASE, VmWindow::ID_CANVAS, VmWindow::onMouse),
	FXMAPFUNC(SEL_MIDDLEBUTTONPRESS, VmWindow::ID_CANVAS, VmWindow::onMouse),
	FXMAPFUNC(SEL_MIDDLEBUTTONRELEASE, VmWindow::ID_CANVAS, VmWindow::onMouse),
	FXMAPFUNC(SEL_RIGHTBUTTONPRESS, VmWindow::ID_CANVAS, VmWindow::onMouse),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, VmWindow::ID_CANVAS, VmWindow::onMouse),
	FXMAPFUNC(SEL_MOUSEWHEEL, VmWindow::ID_CANVAS, VmWindow::onMouse),
	FXMAPFUNC(SEL_KEYPRESS, VmWindow::ID_CANVAS, VmWindow::onKey),
	FXMAPFUNC(SEL_KEYRELEASE, VmWindow::ID_CANVAS, VmWindow::onKey),
	FXMAPFUNC(SEL_FOCUSOUT, VmWindow::ID_CANVAS, VmWindow::onFocusOut),
	FXMAPFUNC(SEL_COMMAND, VmWindow::ID_CAD, VmWindow::onCad),
	FXMAPFUNC(SEL_UPDATE, VmWindow::ID_CAD, VmWindow::onUpdConnected),
	FXMAPFUNC(SEL_COMMAND, VmWindow::ID_TYPE, VmWindow::onType),
	FXMAPFUNC(SEL_UPDATE, VmWindow::ID_TYPE, VmWindow::onUpdConnected),
	FXMAPFUNC(SEL_COMMAND, VmWindow::ID_SHOT, VmWindow::onShot),
	FXMAPFUNC(SEL_UPDATE, VmWindow::ID_SHOT, VmWindow::onUpdConnected),
	FXMAPFUNC(SEL_COMMAND, VmWindow::ID_DVD, VmWindow::onDvd),
	FXMAPFUNC(SEL_COMMAND, VmWindow::ID_EJECT, VmWindow::onEject),
	FXMAPFUNC(SEL_COMMAND, VmWindow::ID_SETTINGS, VmWindow::onSettings),
	FXMAPFUNC(SEL_COMMAND, VmWindow::ID_SNAPSHOT, VmWindow::onSnapshot),
	FXMAPFUNC(SEL_COMMAND, VmWindow::ID_ABOUT, VmWindow::onAbout),
	FXMAPFUNCS(SEL_COMMAND, VmWindow::ID_POWER, VmWindow::ID_POWER_LAST, VmWindow::onPower),
	FXMAPFUNCS(SEL_UPDATE, VmWindow::ID_POWER, VmWindow::ID_POWER_LAST, VmWindow::onUpdPower),
};
FXIMPLEMENT(VmWindow, FXMainWindow, VmWindowMap, ARRAYNUMBER(VmWindowMap))

static void quiet(const char*, ...) {}

int vmConnect(FXApp& app, const std::string& id) {
	rfbClientLog = quiet;
	rfbClientErr = quiet;
	hv::Libvirt v([](const hv::Args& a, std::string& o, std::string& e, const std::string* in) { hv::Args r = a; r.insert(r.begin(), "i2ksudo"); return remote::run(r, o, &e, false, in); });
	std::vector<hv::Vm> all;
	std::string e;
	hv::Vm vm;
	if (v.list(all, e)) for (auto& x : all) if (x.id == id) vm = x;
	app.create();
	if (vm.id.empty()) { ice2kui::error(app.getRootWindow(), MBOX_OK, TITLE, "Der virtuelle Computer wurde nicht gefunden.\n\n%s", e.c_str()); return 1; }
	VmWindow* w = new VmWindow(&app, &v, vm);
	w->create();
	return app.run();
}
