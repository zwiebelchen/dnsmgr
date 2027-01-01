// vmconnect.cpp -- "Verbindung mit virtuellem Computer"
//
// Eigener Prozess (hvmgr --connect=KENNUNG), wie vmconnect.exe im Original.
// Das Bild kommt über VNC oder SPICE (dann auch der Ton). QEMU lauscht damit
// nur auf 127.0.0.1 des Servers; zu einem anderen Server führt ein Tunnel
// durch die SSH-Verbindung. Bei Proxmox reicht "qm vncproxy" das Bild über
// seine Ein- und Ausgabe durch.
#include "hvdialogs.h"
#include "background.h"
#include "res/foxres.h"
#include "../common/mmc/mmc.h"
#include "../common/remote/connect.h"
#include "../common/ui/dlg.h"
#include "spicelink.h"

#include <FXPNGIcon.h>
#include <cstring>
#include <ctime>
#include <rfb/rfbclient.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/XKBlib.h>
#undef None

using namespace ice2kui;

// SPICE will die Tastennummern der PC-Tastatur, FOX liefert die Bedeutung
// (Keysym). Der Weg zurück führt über die Tastaturbelegung des X-Servers;
// dessen Nummern sind die von Linux + 8.
static unsigned scancode(unsigned keycode) {
	if (keycode < 9) return 0;
	const unsigned e = keycode - 8;
	if (e <= 88) return e;
	static const struct { unsigned e, s; } M[] = { { 96, 0x11c }, { 97, 0x11d }, { 98, 0x135 }, { 99, 0x137 }, { 100, 0x138 }, { 102, 0x147 }, { 103, 0x148 }, { 104, 0x149 }, { 105, 0x14b }, { 106, 0x14d }, { 107, 0x14f }, { 108, 0x150 }, { 109, 0x151 }, { 110, 0x152 }, { 111, 0x153 }, { 113, 0x120 }, { 114, 0x12e }, { 115, 0x130 }, { 125, 0x15b }, { 126, 0x15c }, { 127, 0x15d } };
	for (auto& m : M) if (m.e == e) return m.s;
	return 0;
}

class VmWindow : public FXMainWindow {
	FXDECLARE(VmWindow)
	VmWindow() {}
	hv::Backend* back = NULL;
	hv::Libvirt* virt = NULL;                 // eins von beiden
	hv::Proxmox* pve = NULL;
	hv::Vm vm;
	bool found = false;
	bool broken = false;                      // SSH-Verbindung abgebrochen
	bool asked = false;                       // der Server hat schon geantwortet
	std::shared_ptr<hv::Backend> watcher;     // fragt im Hintergrund
	std::unique_ptr<Background> poll;
	FXScrollArea* area = NULL;
	FXCanvas* canvas;
	FXLabel *left, *rightText;
	FXToolBar* bar;
	FXComposite* strip;
	FXFont* big = NULL;
	FXImage* image = NULL;
	rfbClient* c = NULL;
	SpiceLink* spice = NULL;
	int port = 0;                             // auf dem Server, sonst Tunnel
	int early = -1;                           // Proxmox: noch keine Antwort
	time_t earlyUntil = 0;
	pid_t proxy = -1;
	std::string proxyLog;
	FXint shownW = 0, shownH = 0;
	bool full = false;
	FXMenuBar* menu = NULL;
	FXHorizontalFrame* top = NULL;            // Leiste im Vollbild
	FXLabel* topName = NULL;
	FXInputHandle watched = -1;
	std::string password, tunnel, problem;
	std::vector<FXColor> pixels;
	bool dirty = false, fresh = false;
	int buttons = 0;
	std::vector<FXuint> down;                 // gedrückte Tasten im Gast
	time_t retry = 0;
	std::vector<FXButton*> tools;

	static char TAG;
	bool linked() const { return c || spice; }
	uint32_t* setSize(int w, int h) {
		pixels.assign((size_t)w * h, FXRGB(0, 0, 0));
		shownW = w; shownH = h;
		fresh = true;
		return (uint32_t*)pixels.data();
	}
	static VmWindow* self(rfbClient* c) { return (VmWindow*)rfbClientGetClientData(c, &TAG); }
	static rfbBool resize(rfbClient* c) {
		VmWindow* w = self(c);
		if (c->width < 1 || c->height < 1 || c->width > 8192 || c->height > 8192) return FALSE;
		c->frameBuffer = (uint8_t*)w->setSize(c->width, c->height);
		return TRUE;
	}
	static char* secret(rfbClient* c) { return strdup(self(c)->password.c_str()); }
	static void update(rfbClient* c, int, int, int, int) { self(c)->dirty = true; }
public:
	enum { ID_TICK = FXMainWindow::ID_LAST, ID_VNC, ID_CANVAS, ID_CAD, ID_TYPE, ID_SHOT, ID_DVD, ID_EJECT, ID_SETTINGS, ID_ABOUT, ID_SPICE, ID_FULL, ID_SNAPSHOT, ID_POLL, ID_POWER, ID_POWER_LAST = ID_POWER + 10 };

	VmWindow(FXApp* a, hv::Backend* v, std::shared_ptr<hv::Backend> w, const hv::Vm& m) : FXMainWindow(a, "", NULL, NULL, DECOR_ALL, 0,0, 740,560), back(v), virt(dynamic_cast<hv::Libvirt*>(v)), pve(dynamic_cast<hv::Proxmox*>(v)), vm(m), watcher(w), poll(new Background(a, this, ID_POLL)) {
		setMiniIcon(new FXPNGIcon(a, resico_hv_vm, 0, IMAGE_NEAREST));
		menu = new FXMenuBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X);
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
			{ "S&tarten", "Starten", resico_hv_start, hv::START }, { "&Ausschalten...", "Ausschalten (sofort, wie Stecker ziehen)", resico_hv_off, hv::TURN_OFF },
			{ "&Herunterfahren...", "Herunterfahren (über das Betriebssystem)", resico_hv_shutdown, hv::SHUTDOWN }, { "Ne&u starten...", "Neu starten (über das Betriebssystem)", resico_hv_reset, hv::REBOOT }, { "S&peichern", "Speichern (Zustand sichern und anhalten, gibt den Arbeitsspeicher frei)", resico_hv_save, hv::SAVE },
			{ "A&nhalten", "Anhalten (bleibt im Arbeitsspeicher)", resico_hv_pause, hv::PAUSE }, { "&Fortsetzen", "Fortsetzen", resico_hv_reset, hv::RESUME }, { "&Zurücksetzen...", "Zurücksetzen (sofort, wie die Reset-Taste)", resico_hv_refresh, hv::RESET } };
		for (auto& x : A) new FXMenuCommand(p, x.text, ic(x.icon), this, ID_POWER + x.act);
		new FXMenuSeparator(p);
		new FXMenuCommand(p, fx(wordSnapshot()) + "...", ic(resico_hv_snap), this, ID_SNAPSHOT);
		p = pane("&Medien");
		new FXMenuCommand(p, "&DVD einlegen...", ic(resico_hv_dvd), this, ID_DVD);
		new FXMenuCommand(p, "DVD aus&werfen", NULL, this, ID_EJECT);
		p = pane("&Zwischenablage");
		new FXMenuCommand(p, "&Text aus Zwischenablage eingeben", NULL, this, ID_TYPE);
		new FXMenuCommand(p, "&Bildschirm aufzeichnen", NULL, this, ID_SHOT);
		p = pane("&Ansicht");
		new FXMenuCommand(p, "&Vollbild\tStrg+Alt+Untbr", ic(resico_hv_connect), this, ID_FULL);
		p = pane("&?");
		new FXMenuCommand(p, "&Info...", NULL, this, ID_ABOUT);

		bar = new FXToolBar(this, LAYOUT_SIDE_TOP | LAYOUT_FILL_X | FRAME_RAISED, 0,0,0,0, 4,4,2,2, 0,0);
		auto tool = [&](const char* t, const unsigned char* d, FXSelector s) { new FXButton(bar, FXString("\t") + t, ic(d), this, s, BUTTON_TOOLBAR | FRAME_RAISED); };
		tool("STRG+ALT+ENTF an den virtuellen Computer senden", resico_hv_cad, ID_CAD);
		new FXVerticalSeparator(bar);
		for (auto& x : A) tool(x.tip, x.icon, ID_POWER + x.act);
		new FXVerticalSeparator(bar);
		tool((wordSnapshot() + " erstellen").c_str(), resico_hv_snap, ID_SNAPSHOT);
		new FXVerticalSeparator(bar);
		tool("Vollbild (Strg+Alt+Untbr)", resico_hv_connect, ID_FULL);
		new FXToolTip(a);
		strip = new FXHorizontalFrame(this, LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X, 0,0,0,0, 0,0,2,0, 2,0);
		left = new FXLabel(strip, " ", NULL, FRAME_SUNKEN | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,1,1);
		rightText = new FXLabel(strip, "Kein Bild", NULL, FRAME_SUNKEN | JUSTIFY_LEFT, 0,0,0,0, 4,4,1,1);
		canvas = new FXCanvas(this, this, ID_CANVAS, LAYOUT_FILL_X | LAYOUT_FILL_Y);
		canvas->setBackColor(FXRGB(0, 0, 0));
		canvas->enable();
		// Im Vollbild erscheint sie, wenn der Zeiger an den oberen Rand kommt
		top = new FXHorizontalFrame(this, LAYOUT_EXPLICIT | FRAME_RAISED | FRAME_THICK, 0,0,460,28, 6,2,1,1, 2,0);
		topName = new FXLabel(top, "", NULL, LAYOUT_FILL_X | LAYOUT_CENTER_Y | JUSTIFY_LEFT);
		new FXButton(top, "STRG+ALT+ENTF", ic(resico_hv_cad), this, ID_CAD, BUTTON_TOOLBAR | FRAME_RAISED | ICON_BEFORE_TEXT | LAYOUT_FILL_Y);
		new FXButton(top, "Verkleinern", ic(resico_hv_connect), this, ID_FULL, BUTTON_TOOLBAR | FRAME_RAISED | ICON_BEFORE_TEXT | LAYOUT_FILL_Y);
		new FXButton(top, "Schließen", NULL, this, ID_CLOSE, BUTTON_TOOLBAR | FRAME_RAISED | LAYOUT_FILL_Y);
		top->hide();
		FXFontDesc fd;
		a->getNormalFont()->getFontDesc(fd);
		fd.size = fd.size * 14 / 10;
		big = new FXFont(a, fd);
		status();
	}
	virtual ~VmWindow() { hide(); getApp()->flush(TRUE); poll.reset(); stop(); delete image; delete big; }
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
		left->setText(asked ? "Status: " + fx(hv::phaseText(vm.phase)) : FXString("Verbindung wird hergestellt..."));
		rightText->setText(linked() && image ? FXString(std::to_string(image->getWidth()).c_str()) + " x " + std::to_string(image->getHeight()).c_str() + (spice ? spice->sound() ? "  SPICE, Ton" : "  SPICE" : "  VNC") : FXString("Kein Bild"));
		topName->setText(fx(vm.name));
	}

	// Verbindung zum Anschluss auf dem Server; dort direkt, sonst durch den Tunnel
	int dial() const {
		int f;
		if (!tunnel.empty()) {
			struct sockaddr_un u;
			memset(&u, 0, sizeof u);
			u.sun_family = AF_UNIX;
			if (tunnel.size() >= sizeof u.sun_path) return -1;
			strcpy(u.sun_path, tunnel.c_str());
			f = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
			if (f >= 0 && ::connect(f, (struct sockaddr*)&u, sizeof u) == 0) return f;
		} else {
			struct sockaddr_in i;
			memset(&i, 0, sizeof i);
			i.sin_family = AF_INET;
			i.sin_port = htons(port);
			i.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			f = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
			if (f >= 0 && ::connect(f, (struct sockaddr*)&i, sizeof i) == 0) return f;
		}
		if (f >= 0) ::close(f);
		return -1;
	}
	bool start() {
		problem.clear();
		if (pve) return startProxy();
		hv::Console k;
		if (!virt->console(vm.id, k, problem)) return false;
		if (k.port <= 0) { problem = "Der Bildschirm ist noch nicht bereit."; return false; }
		password = k.password;
		port = k.port;
		if (remote::active()) {
			remote::Target t;
			std::string e, o;
			remote::parse(remote::state().target, t, e);
			tunnel = remote::socketDir() + "/vnc-" + std::to_string(getpid());
			unlink(tunnel.c_str());
			remote::Args a = remote::sshArgs(t);
			forward = tunnel + ":127.0.0.1:" + std::to_string(k.port);
			a.insert(a.end(), { "-O", "forward", "-L", forward, "--", t.host });
			if (remote::run(a, o, &e, true) != 0) { problem = "Der Tunnel zum Server kam nicht zustande.\n" + e; tunnel.clear(); return false; }
		}
		if (k.kind == "spice") {
			spice = new SpiceLink([this] { return dial(); }, password);
			spice->resize = [this](int w, int h) { return setSize(w, h); };
			spice->changed = [this] { dirty = true; };
			getApp()->addTimeout(this, ID_SPICE, 10);
			return true;
		}
		const int f = dial();
		if (f < 0) { problem = "Der Bildschirm des virtuellen Computers ist nicht erreichbar."; stop(); return false; }
		return startVnc(f);
	}
	// "qm vncproxy" auf dem Knoten; das Kennwort setzt es selbst, es gilt 30 Sekunden
	bool startProxy() {
		static const char C[] = "abcdefghijkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ23456789";
		unsigned char r[8];
		const int u = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
		const bool got = u >= 0 && read(u, r, 8) == 8;
		if (u >= 0) ::close(u);
		if (!got) { problem = "Es gibt keine Zufallszahlen für das Kennwort."; return false; }
		password.clear();
		for (unsigned char x : r) password += C[x % (sizeof C - 1)];
		hv::Args a;
		if (!pve->onNode(vm.node, { "env", "LC_PVE_TICKET=" + password, "qm", "vncproxy", vm.id.substr(vm.id.find('/') + 1) }, a, problem)) return false;
		a.insert(a.begin(), "i2ksudo");
		int s[2];
		if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, s) != 0) { problem = strerror(errno); return false; }
		char log[] = "/tmp/hvmgr-vnc-XXXXXX";
		const int l = mkostemp(log, O_CLOEXEC);
		proxyLog = l >= 0 ? log : "";
		std::vector<char*> v;
		for (auto& x : a) v.push_back(&x[0]);
		v.push_back(NULL);
		proxy = fork();
		if (proxy == 0) {
			setpgid(0, 0);
			dup2(s[1], 0); dup2(s[1], 1);
			if (l >= 0) dup2(l, 2);
			remote::execvp(v[0], v.data());
			_exit(127);
		}
		::close(s[1]);
		if (l >= 0) ::close(l);
		if (proxy < 0) { ::close(s[0]); problem = strerror(errno); return false; }
		early = s[0];
		earlyUntil = time(NULL) + 25;
		// Bis sich QEMU meldet, kann es dauern; das Fenster soll solange leben
		getApp()->addInput(early, INPUT_READ | INPUT_EXCEPT, this, ID_VNC);
		return true;
	}
	std::string proxyError() {
		std::string t;
		FILE* f = proxyLog.empty() ? NULL : fopen(proxyLog.c_str(), "r");
		if (f) { char b[2000]; const size_t n = fread(b, 1, sizeof b, f); t.assign(b, n); fclose(f); }
		return trimmed(fx(t));
	}
	bool startVnc(int f) {
		fcntl(f, F_SETFL, fcntl(f, F_GETFL) | O_NONBLOCK);
		c = rfbGetClient(8, 3, 4);
		rfbClientSetClientData(c, &TAG, this);
		// Dieselbe Anordnung wie FXColor: Rot im untersten Byte
		c->format.redShift = 0; c->format.greenShift = 8; c->format.blueShift = 16;
		c->MallocFrameBuffer = resize;
		c->canHandleNewFBSize = TRUE;
		c->GetPassword = secret;
		c->GotFrameBufferUpdate = update;
		c->appData.useRemoteCursor = FALSE;
		c->appData.encodingsString = remote::active() || pve ? "tight zrle hextile raw" : "hextile raw";
		c->sock = f;
		c->listenSpecified = TRUE;                    // Verbindung besteht schon
		if (!rfbInitClient(c, NULL, NULL)) {          // gibt c bei einem Fehler selbst frei
			c = NULL;
			problem = "Die Verbindung mit dem Bildschirm des virtuellen Computers ist fehlgeschlagen.";
			const std::string p = proxyError();
			if (!p.empty()) problem += "\n" + p;
			stop();
			return false;
		}
		watched = c->sock;
		getApp()->addInput(watched, INPUT_READ, this, ID_VNC);
		return true;
	}
	void stop() {
		if (early >= 0) { getApp()->removeInput(early, INPUT_READ | INPUT_EXCEPT); ::close(early); early = -1; }
		if (watched >= 0) { getApp()->removeInput(watched, INPUT_READ); watched = -1; }
		if (c) { c->frameBuffer = NULL; rfbClientCleanup(c); c = NULL; }
		if (spice) { getApp()->removeTimeout(this, ID_SPICE); delete spice; spice = NULL; }
		if (proxy > 0) { kill(-proxy, SIGTERM); waitpid(proxy, NULL, 0); proxy = -1; }
		if (!proxyLog.empty()) { unlink(proxyLog.c_str()); proxyLog.clear(); }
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
	long onSpice(FXObject*, FXSelector, void*) {
		if (!spice) return 1;
		dirty = false;
		spice->pump();
		if (spice->ended()) { problem = spice->error(); stop(); retry = time(NULL) + 2; canvas->update(); status(); return 1; }
		show();
		getApp()->addTimeout(this, ID_SPICE, 10);
		return 1;
	}
	std::string forward;

	void refresh() {
		std::vector<hv::Vm> all;
		std::string e;
		if (back->list(all, e)) take(all);
	}
	void take(const std::vector<hv::Vm>& all) {
		bool here = false;
		const hv::Phase was = vm.phase;
		for (auto& v : all) if (v.id == vm.id) { vm = v; here = found = true; }
		if (!asked && here) problem.clear();
		if (!here && (found || !asked)) { found = false; stop(); vm.phase = hv::OTHER; problem = "Den virtuellen Computer gibt es nicht mehr."; }
		asked = true;
		if (was != vm.phase) { retry = 0; canvas->update(); }
	}
	long onTick(FXObject*, FXSelector, void*) {
		if (!g_busy) {
			const bool on = vm.phase == hv::RUNNING || vm.phase == hv::PAUSED;
			if (!on && (linked() || early >= 0)) { stop(); canvas->update(); }
			if (early >= 0 && time(NULL) > earlyUntil) { stop(); problem = "Der Bildschirm des virtuellen Computers antwortet nicht."; retry = time(NULL) + 5; canvas->update(); }
			if (on && !broken && !linked() && early < 0 && time(NULL) >= retry) { if (!start()) retry = time(NULL) + 5; canvas->update(); }
			status();
			// Die Antwort kommt über onPoll; bis dahin laufen Bild und Tasten weiter
			if (!poll->busy()) {
				const auto all = std::make_shared<std::vector<hv::Vm> >();
				const auto e = std::make_shared<std::string>();
				const auto ok = std::make_shared<bool>(false);
				const std::shared_ptr<hv::Backend> b = watcher;
				poll->start([=] { *ok = b->list(*all, *e); }, [=] {
					if (g_busy) return;
					const bool first = !asked;
					if (!*ok && remote::lost(*e)) {
						stop();
						problem = std::string(remote::lostText()) + "\nKlicken Sie im Hyper-V-Manager auf \"Aktualisieren\" und melden Sie sich neu an.\nDanach geht es hier von selbst weiter.";
						broken = true;
						canvas->update();
						return;
					}
					if (*ok && broken) { broken = false; problem.clear(); retry = 0; canvas->update(); }
					if (*ok) take(*all);
					else if (first) { problem = "Der Server antwortet nicht.\n" + *e; canvas->update(); }
					if (first && asked) { getApp()->removeTimeout(this, ID_TICK); onTick(NULL, 0, NULL); }
				});
			}
		}
		getApp()->addTimeout(this, ID_TICK, 2000);
		return 1;
	}
	long onPoll(FXObject*, FXSelector, void*) { poll->finish(); return 1; }
	long onVnc(FXObject*, FXSelector, void*) {
		if (early >= 0) {
			const int f = early;
			char b;
			getApp()->removeInput(f, INPUT_READ | INPUT_EXCEPT);
			early = -1;
			if (recv(f, &b, 1, MSG_PEEK) <= 0) {          // beendet, bevor ein Bild kam
				::close(f);
				const std::string p = proxyError();
				stop();
				problem = "Proxmox gibt den Bildschirm nicht frei.\n" + p;
				retry = time(NULL) + 5;
			} else if (!startVnc(f)) retry = time(NULL) + 5;
			canvas->update();
			return 1;
		}
		if (!c) return 1;
		dirty = false;
		do {
			if (!HandleRFBServerMessage(c)) { stop(); retry = time(NULL) + 1; canvas->update(); status(); return 1; }
		} while (c->buffered > 0);
		show();
		return 1;
	}
	void show() {
		if (fresh) {
			fresh = false;
			delete image;
			image = new FXImage(getApp(), pixels.data(), IMAGE_KEEP | IMAGE_NEAREST, shownW, shownH);
			image->create();
			// Fenster an das Bild anpassen, soweit der Bildschirm reicht
			if (!isMaximized() && !full) resizeTo(std::min(getRoot()->getWidth() - 20, std::max(620, shownW + getWidth() - canvas->getWidth())), std::min(getRoot()->getHeight() - 50, shownH + getHeight() - canvas->getHeight()));
			status();
			dirty = true;
		}
		if (dirty && image) { image->render(); paint(); }
	}
	virtual void show(FXuint p) { FXMainWindow::show(p); }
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
		if (!linked() || !image) return;
		const int x = std::min(std::max(0, e->win_x - ox()), image->getWidth() - 1), y = std::min(std::max(0, e->win_y - oy()), image->getHeight() - 1);
		if (spice) { if (extra) spice->wheel(x, y, extra == 8); else spice->pointer(x, y, buttons); return; }
		SendPointerEvent(c, x, y, buttons | extra);
		if (extra) SendPointerEvent(c, x, y, buttons);
	}
	long onMouse(FXObject*, FXSelector sel, void* p) {
		const FXEvent* e = (const FXEvent*)p;
		if (full && FXSELTYPE(sel) == SEL_MOTION) {
			if (e->win_y <= 1 && !top->shown()) { top->position((getWidth() - 460) / 2, 0, 460, 28); top->show(); top->raise(); }
			else if (e->win_y > 60 && top->shown()) { top->hide(); canvas->setFocus(); }
		}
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
		if (!linked()) return;
		const auto i = std::find(down.begin(), down.end(), k);
		if (press && i == down.end()) down.push_back(k); else if (!press && i != down.end()) down.erase(i);
		if (spice) spice->key(scancode(XKeysymToKeycode((Display*)getApp()->getDisplay(), k)), press);
		else SendKeyEvent(c, k, press);
	}
	long onKey(FXObject*, FXSelector sel, void* p) {
		// FOX liefert X11-Tastennummern, dieselben benutzt VNC
		const FXEvent* e = (const FXEvent*)p;
		const bool press = FXSELTYPE(sel) == SEL_KEYPRESS;
		// Mit Strg liefert die Taste "Untbr" statt "Pause"
		if ((e->code == 0xff13 || e->code == 0xff6b) && (e->state & CONTROLMASK) && (e->state & ALTMASK)) {
			if (press) { while (!down.empty()) key(down.back(), false); setFull(!full); }
			return 1;
		}
		key(e->code, press);
		return 1;
	}
	void setFull(bool on) {
		full = on;
		for (FXWindow* w : { (FXWindow*)menu, (FXWindow*)bar, (FXWindow*)strip }) if (on) w->hide(); else w->show();
		top->hide();
		Display* d = (Display*)getApp()->getDisplay();
		XEvent e;
		memset(&e, 0, sizeof e);
		e.xclient.type = ClientMessage;
		e.xclient.window = id();
		e.xclient.message_type = XInternAtom(d, "_NET_WM_STATE", False);
		e.xclient.format = 32;
		e.xclient.data.l[0] = on ? 1 : 0;
		e.xclient.data.l[1] = XInternAtom(d, "_NET_WM_STATE_FULLSCREEN", False);
		e.xclient.data.l[3] = 1;
		XSendEvent(d, getRoot()->id(), False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
		XFlush(d);
		recalc();
		canvas->setFocus();
		// Alt+Tab und die Windows-Taste gehen im Vollbild an den Gast
		if (on) canvas->grabKeyboard(); else canvas->ungrabKeyboard();
		canvas->update();
	}
	long onFull(FXObject*, FXSelector, void*) { setFull(!full); return 1; }
	// Verlässt der Fokus das Fenster, bliebe z.B. Alt im Gast gedrückt
	long onFocusOut(FXObject*, FXSelector, void*) { while (!down.empty()) key(down.back(), false); return 0; }

	long onCad(FXObject*, FXSelector, void*) { for (int i = 0; i < 2; i++) for (FXuint k : { 0xffe3u, 0xffe9u, 0xffffu }) key(k, i == 0); canvas->setFocus(); return 1; }
	long onUpdConnected(FXObject* o, FXSelector, void*) { o->handle(this, FXSEL(SEL_COMMAND, linked() ? ID_ENABLE : ID_DISABLE), NULL); return 1; }
	long onType(FXObject*, FXSelector, void*) {
		FXString t;
		if (!getDNDData(FROM_CLIPBOARD, utf8Type, t) && !getDNDData(FROM_CLIPBOARD, stringType, t)) { ice2kui::information(this, MBOX_OK, TITLE, "Die Zwischenablage enthält keinen Text."); return 1; }
		for (FXint i = 0; linked() && i < t.length(); i = t.inc(i)) {
			const FXwchar w = t.wc(i);
			if (w == '\r') continue;
			const FXuint k = w == '\n' ? 0xff0d : w == '\t' ? 0xff09 : w < 256 ? w : 0x01000000 | w;
			if (spice) { typeKey(k); continue; }
			// Umschalt für Großbuchstaben ergänzt QEMU anhand der Tastennummer
			key(k, true); key(k, false);
		}
		return 1;
	}
	// SPICE kennt nur Tasten: die passende suchen, samt Umschalt und AltGr
	void typeKey(FXuint k) {
		Display* d = (Display*)getApp()->getDisplay();
		const KeyCode q = XKeysymToKeycode(d, k);
		if (!q) return;                                   // gibt es auf dieser Tastatur nicht
		int level = 0;
		while (level < 4 && XkbKeycodeToKeysym(d, q, 0, level) != k) level++;
		if (level == 4) level = 0;
		if (level & 1) spice->key(0x2a, true);
		if (level & 2) spice->key(0x138, true);
		spice->key(scancode(q), true);
		spice->key(scancode(q), false);
		if (level & 2) spice->key(0x138, false);
		if (level & 1) spice->key(0x2a, false);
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
		if (!changePower(this, "Der Status wird geändert...", back, virt, vm, a, e)) ice2kui::error(this, MBOX_OK, TITLE, "Der Status konnte nicht geändert werden.\n\n%s", e.c_str());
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
		if (!work(this, fx(wordSnapshot()) + " wird erstellt...", [&] { return back->takeSnapshot(vm, n, e); })) ice2kui::error(this, MBOX_OK, TITLE, "%s konnte nicht erstellt werden.\n\n%s", wordSnapshot().c_str(), e.c_str());
		return 1;
	}
	void fill(Host& h) {
		h.backend = back;
		h.virt = virt;
		h.local = !remote::active();
		h.server = remote::hostname();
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
		fill(h);
		if (pve) { pveDvd(this, h, vm, false); return 1; }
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
	long onEject(FXObject*, FXSelector, void*) { if (pve) { Host h; fill(h); pveDvd(this, h, vm, true); } else media(""); return 1; }
	long onSettings(FXObject*, FXSelector, void*) {
		Host h;
		fill(h);
		vmSettings(this, h, vm);
		return 1;
	}
	long onAbout(FXObject*, FXSelector, void*) { ice2kui::information(this, MBOX_OK, "Info", "Verbindung mit virtuellem Computer (ice2k)\n\nDas Bild überträgt QEMU mit VNC oder SPICE, den Ton nur mit SPICE."); return 1; }
};
char VmWindow::TAG;

FXDEFMAP(VmWindow) VmWindowMap[] = {
	FXMAPFUNC(SEL_TIMEOUT, VmWindow::ID_TICK, VmWindow::onTick),
	FXMAPFUNC(SEL_IO_READ, VmWindow::ID_POLL, VmWindow::onPoll),
	FXMAPFUNC(SEL_IO_READ, VmWindow::ID_VNC, VmWindow::onVnc),
	FXMAPFUNC(SEL_IO_EXCEPT, VmWindow::ID_VNC, VmWindow::onVnc),
	FXMAPFUNC(SEL_TIMEOUT, VmWindow::ID_SPICE, VmWindow::onSpice),
	FXMAPFUNC(SEL_COMMAND, VmWindow::ID_FULL, VmWindow::onFull),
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

int vmConnect(FXApp& app, const std::string& id, const std::string& name) {
	rfbClientLog = quiet;
	rfbClientErr = quiet;
	const hv::Runner r = [](const hv::Args& a, std::string& o, std::string& e, const std::string* in) { hv::Args r = a; r.insert(r.begin(), "i2ksudo"); return remote::run(r, o, &e, false, in); };
	// Kennungen von Proxmox sind "knoten/nummer"
	const bool virt = id.find('/') == std::string::npos;
	auto make = [&]() -> hv::Backend* { if (virt) return new hv::Libvirt(r); return new hv::Proxmox(r); };
	std::unique_ptr<hv::Backend> v(make());
	// Das Fenster steht sofort da; den Computer sucht es dann selbst
	hv::Vm vm;
	vm.id = id;
	vm.name = name.empty() ? id : name;
	vm.phase = hv::OTHER;
	if (!virt) vm.node = id.substr(0, id.find('/'));
	new VmWindow(&app, v.get(), std::shared_ptr<hv::Backend>(make()), vm);
	app.create();                  // auch das Fenster für die Kurzhinweise
	return app.run();
}
