// hvmgr.cpp -- "Hyper-V-Manager" für ice2k
//
// Nachbau des Snap-Ins aus Windows Server 2008 (virtmgmt.msc); die Arbeit
// machen QEMU/KVM über libvirt oder ein Proxmox-Knoten (hvcore). Anders als
// die übrigen Konsolen zeigt er mehrere Server im Baum: Jeder hat seinen
// eigenen Verbindungszustand, den der Runner vor jedem Befehl einsetzt.

#include <fx.h>
#include <FXPNGIcon.h>
#include <FXPNGImage.h>
#include <FXGIFIcon.h>
#include "../common/ui/german.h"
#include "res/foxres.h"
#include "hvdialogs.h"
#include "background.h"
#include "../common/edition/edition.h"
#include "../common/mmc/ask.h"
#include "../common/mmc/mmc.h"
#include "../common/remote/connect.h"
#include "../common/svcprobe/svcprobe.h"
#include "../common/ui/dlg.h"

#include <algorithm>
#include <set>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <memory>
#include <mutex>
#include <sstream>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace ice2kui;

struct Server {
	remote::State state;                  // leer: dieser Computer
	std::unique_ptr<hv::Backend> backend;
	std::shared_ptr<hv::Backend> watcher; // dasselbe für den Hintergrund
	Host host;
	hv::Found found = hv::NOTHING;
	bool tried = false;                   // schon verbunden bzw. untersucht
	std::string problem;
	std::vector<hv::Vm> vms;
	FXTreeItem* item = NULL;
	std::string name() const { return state.target.empty() ? remote::label("").empty() ? "" : hostUpper() : upper(state.host); }
	static std::string upper(std::string s) { for (char& c : s) c = (char)toupper((unsigned char)c); return s; }
	static std::string hostUpper() { char h[256] = ""; gethostname(h, sizeof h - 1); return upper(h); }
};

// ---------------------------------------------------------------------
// Gemerkte Server: ~/.config/ice2k/hvmgr-servers, einer je Zeile
// ---------------------------------------------------------------------
// Nicht in der Registry von FOX: Die schreibt jedes Fenster als Ganzes mit dem
// Stand von seinem eigenen Start, und Einträge aus anderen Fenstern gingen
// verloren.
static std::string serverFile() {
	const char* h = getenv("HOME");
	return h && *h ? std::string(h) + "/.config/ice2k/hvmgr-servers" : "";
}
static std::vector<std::string> readServers(FXApp* a) {
	std::vector<std::string> v;
	std::ifstream f(serverFile());
	// Bis Dezember 2026 stand die Liste in der Registry
	std::istringstream old(f ? "" : a->reg().readStringEntry("Servers", "list", ""));
	std::istream& in = f ? (std::istream&)f : old;
	for (std::string l; std::getline(in, l, f ? '\n' : '\t'); ) if (!l.empty() && std::find(v.begin(), v.end(), l) == v.end()) v.push_back(l);
	return v;
}
// Ändert nur diesen einen Eintrag am jetzigen Stand der Datei
static bool changeServers(FXApp* a, const std::string& target, bool keep) {
	const std::string f = serverFile(), d = f.substr(0, f.rfind('/')), tmp = f + ".new";
	if (f.empty()) { errno = ENOENT; return false; }
	mkdir(d.substr(0, d.rfind('/')).c_str(), 0700);
	mkdir(d.c_str(), 0700);
	const int lock = open((f + ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (lock < 0) return false;
	bool ok = flock(lock, LOCK_EX) == 0;
	if (ok) {
		std::vector<std::string> v = readServers(a);
		const auto i = std::find(v.begin(), v.end(), target);
		if (keep && i == v.end()) v.push_back(target);
		if (!keep && i != v.end()) v.erase(i);
		std::ofstream o(tmp);
		for (auto& x : v) o << x << "\n";
		o.close();
		ok = o && rename(tmp.c_str(), f.c_str()) == 0;
	}
	const int why = errno;
	close(lock);
	errno = why;
	return ok;
}

// Setzt für die Dauer eines Befehls den Server ein, dem er gilt.
class Use {
	remote::State* old;
public:
	explicit Use(Server& x) : old(remote::stateHere()) { remote::stateHere() = &x.state; }
	~Use() { remote::stateHere() = old; }
};

static hv::Runner runnerFor(Server* s) {
	return [s](const hv::Args& a, std::string& o, std::string& e, const std::string* in) {
		Use u(*s);
		hv::Args r = a;
		r.insert(r.begin(), "i2ksudo");
		return remote::run(r, o, &e, false, in);
	};
}
// Für Abfragen im Hintergrund: eigene Kopie, der Server kann inzwischen entfernt sein
static std::shared_ptr<hv::Backend> backendFor(const Server& s) {
	auto st = std::make_shared<remote::State>(s.state);
	const hv::Runner r = [st](const hv::Args& a, std::string& o, std::string& e, const std::string* in) {
		remote::State* const old = remote::stateHere();
		remote::stateHere() = st.get();
		hv::Args r = a;
		r.insert(r.begin(), "i2ksudo");
		const int rc = remote::run(r, o, &e, false, in);
		remote::stateHere() = old;
		return rc;
	};
	if (s.host.virt) return std::make_shared<hv::Libvirt>(r);
	return std::make_shared<hv::Proxmox>(r);
}

struct Item {
	std::string text;                     // "-": Trennlinie
	FXuint id = 0;
	FXIcon* icon = NULL;
	std::vector<Item> sub;
	bool on = true;
};

// Eintrag im Bereich "Aktionen"
class ActionLink : public FXLabel {
	std::function<void(FXWindow*)> act;
public:
	ActionLink(FXComposite* p, const Item& i, std::function<void(FXWindow*)> f) : FXLabel(p, "", i.icon, ICON_BEFORE_TEXT | JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, i.icon ? 6 : 26, 4, 2, 2), act(f) {
		std::string t;
		for (char c : i.text) if (c != '&') t += c;
		setText(fx(t) + (i.sub.empty() ? "" : "  >"));
		setBackColor(FXRGB(255, 255, 255));
		setIconPosition(ICON_BEFORE_TEXT);
		if (!i.on) disable();
	}
	virtual void create() { FXLabel::create(); setDefaultCursor(getApp()->getDefaultCursor(DEF_HAND_CURSOR)); }
	virtual long handle(FXObject* s, FXSelector sel, void* p) {
		if (isEnabled()) switch (FXSELTYPE(sel)) {
		case SEL_ENTER: setTextColor(FXRGB(0, 0, 200)); break;
		case SEL_LEAVE: setTextColor(getApp()->getForeColor()); break;
		case SEL_LEFTBUTTONRELEASE:
			FXLabel::handle(s, sel, p);       // gibt den Mauszeiger wieder frei
			setTextColor(getApp()->getForeColor());
			if (underCursor()) act(this);
			return 1;
		}
		return FXLabel::handle(s, sel, p);
	}
};

class HvWindow : public FXMainWindow {
	FXDECLARE(HvWindow)
	FXTreeList *tree = NULL, *snaps = NULL;
	mmc::List* list = NULL;
	mmc::Console* console = NULL;
	FXVerticalFrame *actions = NULL, *info = NULL;
	FXScrollWindow* actionScroll = NULL;
	FXLabel *status = NULL, *snapHead = NULL, *infoHead = NULL, *infoText = NULL, *notes = NULL;
	FXImageFrame* thumb = NULL;
	FXImage* shot = NULL;
	FXIcon *icons[40];
	std::vector<std::unique_ptr<Server> > servers;
	std::vector<hv::Snapshot> shownSnaps;
	std::vector<std::pair<FXTreeItem*, int> > snapItems;
	std::string selected;                 // Kennung des gewählten Computers
	std::set<std::string> group;          // bei mehreren: alle markierten
	std::string actionState;              // wofür der Aktionsbereich gebaut ist
	std::unique_ptr<FXMenuPane> popup;
	int ticks = 0;
	std::unique_ptr<Background> poll, detail, peek;   // Liste, Angaben zum Computer, Vorschau
	unsigned changes = 0;                 // zählt Neuladen; ältere Antworten gelten nicht mehr
	struct Details { std::string notes, ips, why; std::vector<hv::Snapshot> snaps; bool known = false; } shown;
	enum Icons { I_ROOT, I_SERVER, I_OFF, I_ON, I_PAUSED, I_SAVED, I_SNAP, I_NOW, I_CONNECT, I_SETTINGS, I_START, I_STOP, I_SHUTDOWN, I_SAVE, I_PAUSE, I_RESUME, I_RESET, I_REVERT, I_DELETE, I_RENAME, I_NEW, I_REFRESH, I_HELP, I_DISK, I_NET, I_ADD, I_CLONE };

protected:
	HvWindow() {}
public:
	enum {
		ID_TREE = FXMainWindow::ID_LAST, ID_LIST, ID_THUMB, ID_SNAPS, ID_TICK, ID_REFRESH, ID_ABOUT, ID_BUILD, ID_POLL, ID_DETAIL, ID_PEEK,
		ID_CMD,
		C_SERVER = ID_CMD, C_NEWVM, C_NEWDISK, C_IMPORT, C_HOST, C_NETS, C_EDITDISK, C_INSPECT, C_SHARED, C_SHAREDVM, C_SERVICE, C_FORGET, C_INSTALL,
		C_CONNECT, C_SETTINGS, C_START, C_OFF, C_SHUTDOWN, C_SAVE, C_PAUSE, C_RESUME, C_RESET, C_REBOOT, C_DISCARD, C_SNAPSHOT, C_REVERT, C_EXPORT, C_RENAME, C_DELETE, C_MOVE, C_TRANSFER, C_REPLICA, C_CLONE,
		C_APPLY, C_SNAPRENAME, C_SNAPDELETE, C_SNAPTREE,
		ID_CMD_LAST
	};

	HvWindow(FXApp* a, const remote::State& first);
	virtual ~HvWindow() { hide(); getApp()->flush(TRUE); poll.reset(); detail.reset(); peek.reset(); delete shot; }
	virtual void create();

	// --- Server ---
	Server* server() const { FXTreeItem* i = tree->getCurrentItem(); for (auto& s : servers) if (s->item == i) return s.get(); return NULL; }
	Server* add(const remote::State& st) {
		Server* s = new Server;
		servers.emplace_back(s);
		s->state = st;
		s->item = tree->appendItem(tree->getFirstItem(), fx(s->name()), icons[I_SERVER], icons[I_SERVER]);
		tree->expandTree(tree->getFirstItem());
		return s;
	}
	// Trägt einen Server in die gemerkte Liste ein oder aus
	void remember(const std::string& target, bool keep) {
		if (!target.empty() && !changeServers(getApp(), target, keep)) failed("Die Serverliste konnte nicht gespeichert werden.", serverFile() + ": " + strerror(errno));
	}
	// Untersucht den Server beim ersten Anklicken
	void probe(Server& s) {
		s.tried = true;
		s.problem.clear();
		s.vms.clear();
		s.backend.reset();
		s.watcher.reset();
		s.host = Host();
		if (!s.state.target.empty() && s.state.host.empty()) {
			// gemerkter Server, noch nicht verbunden
			const std::string t = s.state.target;
			bool ok;
			{ Use u(s); remote::state() = remote::State(); ok = remote::connectTo(this, getApp(), t); if (!ok) { remote::state() = remote::State(); remote::state().target = t; } }
			if (!ok) { s.problem = "Es besteht keine Verbindung mit \"" + t + "\". \"Aktualisieren\" versucht es erneut."; s.tried = true; return; }
			tree->setItemText(s.item, fx(s.name()));
		}
		getApp()->beginWaitCursor();
		s.found = hv::probe(runnerFor(&s));
		getApp()->endWaitCursor();
		s.host.server = s.name();
		s.host.local = s.state.target.empty();
		s.host.ssh = s.state.target;
		if (s.found == hv::LIBVIRT) { hv::Libvirt* v = new hv::Libvirt(runnerFor(&s)); s.backend.reset(v); s.host.virt = v; }
		else if (s.found == hv::PROXMOX) s.backend.reset(new hv::Proxmox(runnerFor(&s)));
		else s.problem = s.found == hv::LIBVIRT_STOPPED ? "Der Dienst für die Virtualisierung (libvirtd) läuft nicht, oder es fehlen Root-Rechte." : "Auf diesem Server ist keine Virtualisierung eingerichtet. Wählen Sie rechts \"Virtualisierung einrichten...\".";
		s.host.backend = s.backend.get();
		if (s.backend) s.watcher = backendFor(s);
		if (s.host.virt) {
			std::string o, e;
			runnerFor(&s)({ "sh", "-c", "sed -n 's/^disks=//p' /etc/ice2k/hvmgr.conf 2>/dev/null | head -1" }, o, e, NULL);
			while (!o.empty() && (o.back() == '\n' || o.back() == '\r')) o.pop_back();
			if (!o.empty() && o[0] == '/') s.host.disks = o;
		}
	}
	// Alle in der Liste markierten Computer
	std::vector<hv::Vm> marked() const { std::vector<hv::Vm> v; if (Server* s = server()) for (int r : list->selectedRows()) if (r >= 0 && r < (int)s->vms.size()) v.push_back(s->vms[r]); return v; }
	const hv::Vm* vm() const { Server* s = server(); if (s) for (auto& v : s->vms) if (v.id == selected) return &v; return NULL; }

	void load() {
		Server* s = server();
		changes++;
		if (s && !s->tried) probe(*s);
		if (s && s->backend) {
			std::vector<hv::Vm> n;
			std::string e;
			if (!s->backend->list(n, e)) { s->problem = "Die virtuellen Computer konnten nicht gelesen werden: " + e.substr(0, e.find('\n')); n.clear(); } else s->problem.clear();
			s->vms = n;
		}
		showList();
	}
	void showList() {
		Server* s = server();
		FXint x, y;
		list->getPosition(x, y);
		std::set<std::string> keep;                  // Mehrfachauswahl über das Neuladen retten
		keep.swap(group);
		list->clearItems();
		int sel = -1;
		std::vector<int> also;
		if (s) for (auto& v : s->vms) {
			const bool on = v.phase == hv::RUNNING || v.phase == hv::PAUSED;
			const int r = list->appendItem(fx(v.name + "\t" + hv::phaseText(v.phase) + "\t" + (on ? std::to_string(v.cpu) + " %" : "") + "\t" + (on && v.memory ? std::to_string(v.memory) + " MB" : "") + "\t" + hv::uptimeText(v.uptime) + "\t"), icon(v.phase), icon(v.phase));
			if (v.id == selected) sel = r; else if (keep.count(v.id)) also.push_back(r);
		}
		if (sel >= 0) { list->selectRow(sel); for (int r : also) list->markRow(r); list->setPosition(x, y); if (!also.empty()) group = keep; } else { list->deselect(); selected.clear(); }
		const int n = s ? (int)s->vms.size() : 0;
		status->setText(!s ? FXString(" ") : !s->problem.empty() ? fx(s->problem) : fx(std::to_string(n) + (n == 1 ? " virtueller Computer auf " : " virtuelle Computer auf ") + s->name() + "  (" + s->backend->product() + ")"));
		buildActions();
	}
	FXIcon* icon(hv::Phase p) { return icons[p == hv::RUNNING ? I_ON : p == hv::PAUSED ? I_PAUSED : p == hv::SAVED ? I_SAVED : I_OFF]; }

	// --- Details zum gewählten Computer ---
	void showSnapshots() {
		const hv::Vm* v = vm();
		const std::vector<hv::Snapshot>& n = shown.snaps;
		const std::string keep = snapshot() ? snapshot()->key : "";
		shownSnaps = n;
		snaps->clearItems();
		snapItems.clear();
		if (!v) return;
		if (!shown.known) { snaps->appendItem(NULL, "Wird geladen..."); snaps->killSelection(); return; }
		if (n.empty()) { snaps->appendItem(NULL, "Für den ausgewählten virtuellen Computer gibt es keine " + fx(wordSnapshot(true)) + "."); snaps->killSelection(); return; }
		std::function<void(FXTreeItem*, const std::string&, int)> grow = [&](FXTreeItem* p, const std::string& parent, int depth) {
			for (int i = 0; i < (int)n.size(); i++) {
				bool root = true;                  // ohne vorhandenen Vorgänger
				for (auto& x : n) if (x.key == n[i].parent) root = false;
				if ((parent.empty() ? !root : n[i].parent != parent) || depth > 200) continue;
				FXTreeItem* t = snaps->appendItem(p, fx(n[i].name), icons[I_SNAP], icons[I_SNAP]);
				snapItems.emplace_back(t, i);
				grow(t, n[i].key, depth + 1);
				if (n[i].current) snaps->appendItem(t, "Jetzt", icons[I_NOW], icons[I_NOW]);
				snaps->expandTree(t);
				if (n[i].key == keep) { snaps->setCurrentItem(t); snaps->selectItem(t); }
			}
		};
		grow(NULL, "", 0);
		if (keep.empty()) snaps->killSelection();
	}
	const hv::Snapshot* snapshot() const { FXTreeItem* i = snaps->getCurrentItem(); for (auto& p : snapItems) if (p.first == i && i->isSelected()) return &shownSnaps[p.second]; return NULL; }
	void showInfo() {
		const hv::Vm* v = vm();
		Server* s = server();
		infoHead->setText(v ? fx(v->name) : FXString("Details"));
		std::string t, n;
		if (v) {
			t = "Phase: " + hv::phaseText(v->phase);
			if (s->host.virt && v->phase == hv::RUNNING) t += "\nIP-Adressen: " + (!shown.known ? std::string("werden geladen...") : shown.ips.empty() ? std::string("nicht bekannt") : shown.ips);
			if (!v->node.empty()) t += "\nKnoten: " + v->node + ", Nummer " + v->id.substr(v->id.find('/') + 1);
			if (!on(*v)) t += "\nVorschau: nur bei laufendem Computer";
			else if (!shown.why.empty()) t += "\nVorschau: nicht möglich (" + shown.why + ")";
			else if (!shot) t += "\nVorschau: wird geladen...";
			n = "Notizen: " + (!shown.known ? std::string("werden geladen...") : shown.notes.empty() ? std::string("Keine") : shown.notes);
		} else t = "Es ist kein virtueller Computer ausgewählt.";
		infoText->setText(fx(t));
		notes->setText(fx(n));
		if (!v || !on(*v)) dropShot();
		info->recalc();
	}
	static bool on(const hv::Vm& v) { return v.phase == hv::RUNNING || v.phase == hv::PAUSED; }
	void dropShot() { thumb->setImage(NULL); delete shot; shot = NULL; }
	bool quiet() const { return !g_busy && !getApp()->getModalWindow() && !getApp()->getPopupWindow(); }

	// Snapshots, Notizen und Adressen holen; das Fenster bleibt solange bedienbar
	void askDetails() {
		const hv::Vm* v = vm();
		Server* s = server();
		if (!v || !s->watcher || detail->busy()) return;      // onDetail fragt danach selbst weiter
		const auto r = std::make_shared<Details>();
		const std::shared_ptr<hv::Backend> b = s->watcher;
		const hv::Vm m = *v;
		const unsigned c = changes;
		detail->start([r, b, m] {
			std::string e;
			r->known = true;
			b->snapshots(m, r->snaps, e);
			b->notes(m, r->notes);
			std::vector<std::string> ips;
			if (hv::Libvirt* l = dynamic_cast<hv::Libvirt*>(b.get())) if (m.phase == hv::RUNNING) l->addresses(m.id, ips);
			r->ips = joined(ips, ", ");
		}, [this, r, s, m, c] {
			if (server() != s || selected != m.id || c != changes) { askDetails(); return; }   // inzwischen anderer gewählt
			auto key = [](const std::vector<hv::Snapshot>& l) { std::string k; for (auto& x : l) k += x.key + "\t" + x.name + "\t" + x.parent + (x.current ? "*" : "") + "\n"; return k; };
			const bool other = !shown.known || key(r->snaps) != key(shown.snaps);
			r->why = shown.why;
			shown = *r;
			if (other && !getApp()->getPopupWindow()) { showSnapshots(); buildActions(); }
			showInfo();
		});
	}
	void askShot() {
		const hv::Vm* v = vm();
		Server* s = server();
		if (!v || !on(*v) || !s->watcher || peek->busy()) return;
		const auto r = std::make_shared<std::pair<std::string, std::string> >();
		const std::shared_ptr<hv::Backend> b = s->watcher;
		const hv::Vm m = *v;
		peek->start([r, b, m] {
			if (hv::Libvirt* l = dynamic_cast<hv::Libvirt*>(b.get())) l->screenshot(m.id, r->first);
			else if (hv::Proxmox* p = dynamic_cast<hv::Proxmox*>(b.get())) p->screenshot(m, r->first, r->second);
		}, [this, r, s, m] {
			if (server() != s || selected != m.id) { askShot(); return; }
			const hv::Vm* v = vm();
			if (!v || !on(*v)) return;
			if (FXImage* i = picture(r->first)) { thumb->setImage(i); delete shot; shot = i; shown.why.clear(); }
			else {
				dropShot();
				const std::string e = trimmed(fx(r->second));
				shown.why = e.empty() ? "der Computer hat keinen Bildschirm" : e.substr(0, e.find('\n')).substr(0, 90);
			}
			showInfo();
		});
	}
	FXImage* picture(const std::string& d) {
		if (d.size() < 20) return NULL;
		FXImage* i = NULL;
		if (d.compare(1, 3, "PNG") == 0) i = new FXPNGImage(getApp(), d.data(), IMAGE_KEEP);
		else if (d.compare(0, 2, "P6") == 0) {
			int w = 0, h = 0, m = 0, at = 0;
			if (sscanf(d.c_str(), "P6 %d %d %d%n", &w, &h, &m, &at) == 3 && w > 0 && h > 0 && w <= 8192 && h <= 8192 && d.size() >= at + 1 + (size_t)w * h * 3) {
				FXColor* p;
				FXMALLOC(&p, FXColor, (size_t)w * h);
				const unsigned char* q = (const unsigned char*)d.data() + at + 1;
				for (size_t k = 0; k < (size_t)w * h; k++, q += 3) p[k] = FXRGB(q[0], q[1], q[2]);
				i = new FXImage(getApp(), p, IMAGE_OWNED | IMAGE_KEEP, w, h);
			}
		}
		if (!i || i->getWidth() < 1 || i->getHeight() < 1) { delete i; return NULL; }
		const double f = std::min(160.0 / i->getWidth(), 120.0 / i->getHeight());
		i->scale(std::max(1, (int)(i->getWidth() * f)), std::max(1, (int)(i->getHeight() * f)), 1);
		i->create();
		return i;
	}
	void select(const std::string& id) {
		if (id != selected || !vm()) dropShot();
		selected = id;
		shown = Details();
		showSnapshots();
		showInfo();
		buildActions();
		askDetails();
		askShot();
	}

	// --- Befehle ---
	std::vector<Item> serverItems() {
		Server* s = server();
		std::vector<Item> v;
		auto one = [&](const std::string& t, FXuint id, int ic = -1, bool on = true) { Item i; i.text = t; i.id = id; i.on = on; i.icon = ic < 0 ? NULL : icons[ic]; return i; };
		if (!s) { v.push_back(one("&Verbindung mit dem Server herstellen...", C_SERVER, I_SERVER)); return v; }
		if (s->found == hv::NOTHING && s->tried && !s->state.host.empty() + s->state.target.empty()) v.push_back(one("&Virtualisierung einrichten...", C_INSTALL, I_ADD));
		if (s->host.virt) {
			Item n = one("&Neu", 0, I_NEW);
			n.sub = { one("&Virtueller Computer...", C_NEWVM, I_ON), one("&Festplatte...", C_NEWDISK, I_DISK) };
			v.push_back(n);
			v.push_back(one("Virtuellen Computer &importieren...", C_IMPORT));
			v.push_back(one("&Hyper-V-Einstellungen...", C_HOST, I_SETTINGS));
			v.push_back(one("&Manager für " + wordNetworks() + "...", C_NETS, I_NET));
			v.push_back(one("&Datenträger bearbeiten...", C_EDITDISK, I_DISK));
			v.push_back(one("Datenträger ü&berprüfen...", C_INSPECT, I_DISK));
		}
		else if (s->backend) v.push_back(one("&Neuer virtueller Computer...", C_NEWVM, I_NEW));
		if (s->backend) v.push_back(one("&Gemeinsame Festplatte...", C_SHARED, I_DISK, !s->vms.empty()));
		if (s->found == hv::LIBVIRT_STOPPED) v.push_back(one("Dienst &starten", C_SERVICE, I_START));
		else if (s->host.virt) v.push_back(one("Dienst b&eenden", C_SERVICE, I_STOP));
		v.push_back(one("Server ent&fernen", C_FORGET, I_DELETE, servers.size() > 1));
		return v;
	}
	std::vector<Item> vmItems() {
		const hv::Vm* m = vm();
		Server* s = server();
		std::vector<Item> v;
		if (!m) return v;
		auto one = [&](const std::string& t, FXuint id, int ic = -1) { Item i; i.text = t; i.id = id; i.icon = ic < 0 ? NULL : icons[ic]; v.push_back(i); };
		const bool own = s->host.virt;
		const std::vector<hv::Vm> all = marked();
		if (all.size() > 1) {	// nur, was für alle zugleich Sinn hat
			bool on = false, off = false, run = false, paused = false, rest = true;
			for (auto& x : all) { on = on || x.phase == hv::RUNNING || x.phase == hv::PAUSED; run = run || x.phase == hv::RUNNING; paused = paused || x.phase == hv::PAUSED; off = off || x.phase == hv::OFF || x.phase == hv::SAVED; rest = rest && (x.phase == hv::OFF || x.phase == hv::SAVED); }
			if (off) one("S&tarten", C_START, I_START);
			if (on) one("&Ausschalten...", C_OFF, I_STOP);
			if (run) { one("&Herunterfahren...", C_SHUTDOWN, I_SHUTDOWN); one("Ne&u starten...", C_REBOOT, I_RESET); }
			if (on) one("S&peichern", C_SAVE, I_SAVE);
			if (run) one("A&nhalten", C_PAUSE, I_PAUSE);
			if (paused) one("&Fortsetzen", C_RESUME, I_RESUME);
			if (on) one("&Zurücksetzen...", C_RESET, I_RESET);
			one("-", 0);
			one("&" + wordSnapshot(), C_SNAPSHOT, I_SNAP);
			one("&Gemeinsame Festplatte...", C_SHAREDVM, I_DISK);
			if (own && rest) { one("-", 0); one("&Löschen...", C_DELETE, I_DELETE); }
			return v;
		}
		const hv::Phase p = m->phase;
		one("&Verbinden...", C_CONNECT, I_CONNECT); one("&Einstellungen...", C_SETTINGS, I_SETTINGS); one("-", 0);
		if (p == hv::OFF || p == hv::SAVED) one("S&tarten", C_START, I_START);
		if (p == hv::RUNNING || p == hv::PAUSED) one("&Ausschalten...", C_OFF, I_STOP);
		if (p == hv::RUNNING) { one("&Herunterfahren...", C_SHUTDOWN, I_SHUTDOWN); one("Ne&u starten...", C_REBOOT, I_RESET); }
		if (p == hv::RUNNING || p == hv::PAUSED) one("S&peichern", C_SAVE, I_SAVE);
		if (p == hv::RUNNING) one("A&nhalten", C_PAUSE, I_PAUSE);
		if (p == hv::PAUSED) one("&Fortsetzen", C_RESUME, I_RESUME);
		if (p == hv::RUNNING || p == hv::PAUSED) one("&Zurücksetzen...", C_RESET, I_RESET);
		if (p == hv::SAVED && own) one("Gespeicherten Zustand &löschen...", C_DISCARD);
		one("-", 0);
		one("&" + wordSnapshot(), C_SNAPSHOT, I_SNAP);
		if (!shownSnaps.empty()) one("&Wiederherstellen...", C_REVERT, I_REVERT);
		one("-", 0);
		if (own && p == hv::OFF) one("E&xportieren...", C_EXPORT);
		if (p == hv::OFF || p == hv::RUNNING || p == hv::PAUSED) one("Kl&onen...", C_CLONE, I_CLONE);
		if (!own) one("Im Cluster &verschieben...", C_MOVE, I_CONNECT);
		one(own ? "&Verschieben..." : "Auf anderen Server versc&hieben...", C_TRANSFER, I_CONNECT);
		one("Re&plikation...", C_REPLICA, I_SERVER);
		one("&Umbenennen...", C_RENAME, I_RENAME);
		if (p == hv::OFF || p == hv::SAVED) one("&Löschen...", C_DELETE, I_DELETE);
		return v;
	}
	std::vector<Item> snapItemsMenu() {
		std::vector<Item> v;
		if (!snapshot()) return v;
		auto one = [&](const std::string& t, FXuint id, int ic = -1) { Item i; i.text = t; i.id = id; i.icon = ic < 0 ? NULL : icons[ic]; v.push_back(i); };
		one("&Anwenden...", C_APPLY, I_REVERT);
		one("&Umbenennen...", C_SNAPRENAME, I_RENAME);
		one("-", 0);
		one(wordSnapshot() + " &löschen...", C_SNAPDELETE, I_DELETE);
		one(wordSnapshot() + "-Unter&struktur löschen...", C_SNAPTREE);
		return v;
	}
	void fill(FXMenuPane* m, const std::vector<Item>& items) {
		for (auto& i : items) {
			if (i.text == "-") { new FXMenuSeparator(m); continue; }
			if (!i.sub.empty()) { fill(console->submenu(m, i.text.c_str()), i.sub); continue; }
			FXMenuCommand* c = new FXMenuCommand(m, fx(i.text), i.icon, this, i.id);
			if (!i.on) c->disable();
		}
	}
	// Der Bereich rechts: dieselben Befehle wie in den Menüs
	void buildActions() {
		std::string phases; for (auto& x : marked()) phases += std::to_string(x.phase); std::string want = std::to_string((size_t)server()) + selected + "/" + phases + (server() ? std::to_string(server()->found) + std::to_string(server()->tried) : "") + (vm() ? std::to_string(vm()->phase) + vm()->name : "") + (shownSnaps.empty() ? "" : "s") + (snapshot() ? snapshot()->key + snapshot()->name : "") + std::to_string(servers.size());
		if (want == actionState) return;
		actionState = want;
		// Erst nach dem laufenden Ereignis: Es kann von einem dieser Einträge kommen
		getApp()->addChore(this, ID_BUILD);
	}
	long onBuild(FXObject*, FXSelector, void*) {
		while (actions->getFirst()) delete actions->getFirst();
		auto section = [&](const std::string& title, const std::vector<Item>& items) {
			if (items.empty()) return;
			FXLabel* h = new FXLabel(actions, fx(title), NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 6,4,3,3);
			h->setBackColor(FXRGB(200, 214, 232));
			for (auto& i : items) {
				if (i.text == "-") continue;
				new ActionLink(actions, i, [this, i](FXWindow* w) {
					if (i.sub.empty()) { handle(w, FXSEL(SEL_COMMAND, i.id), NULL); return; }
					popup.reset(mmc::newMenuPane(this));
					for (auto& s : i.sub) new FXMenuCommand(popup.get(), fx(s.text), s.icon, this, s.id);
					popup->create();
					FXint x, y;
					w->translateCoordinatesTo(x, y, getRoot(), 0, w->getHeight());
					popup->popup(NULL, x + 20, y);
				});
			}
		};
		section(server() ? server()->name() : TITLE, serverItems());
		if (server()) { Item r; r.text = "Aktualisieren"; r.id = ID_REFRESH; r.icon = icons[I_REFRESH]; section("", {}); new ActionLink(actions, r, [this](FXWindow* w) { handle(w, FXSEL(SEL_COMMAND, ID_REFRESH), NULL); }); }
		if (vm()) section(marked().size() > 1 ? std::to_string(marked().size()) + " virtuelle Computer" : vm()->name, vmItems());
		if (snapshot()) section(snapshot()->name.size() > 30 ? snapshot()->name.substr(0, 27) + "..." : snapshot()->name, snapItemsMenu());
		actions->create();
		actions->recalc();
		actionScroll->recalc();
		return 1;
	}

	bool ask(const std::string& q) { return ice2kui::question(this, MBOX_YES_NO, TITLE, "%s", q.c_str()) == MBOX_CLICKED_YES; }
	void failed(const std::string& head, const std::string& why) { ice2kui::error(this, MBOX_OK, TITLE, "%s\n\n%s", head.c_str(), why.c_str()); }
	long onCommand(FXObject*, FXSelector, void*);
	long onTree(FXObject*, FXSelector, void*) { selected.clear(); load(); select(""); return 1; }
	long onTreeMenu(FXObject*, FXSelector, void* p) { return console->treeRightClick(p); }
	long onList(FXObject*, FXSelector, void*) { Server* s = server(); const int r = list->currentRow(); const std::string id = s && r >= 0 && r < (int)s->vms.size() ? s->vms[r].id : ""; group.clear(); const std::vector<hv::Vm> m = marked(); if (m.size() > 1) for (auto& v : m) group.insert(v.id); if (id != selected) select(id); else buildActions(); return 1; }
	long onListMenu(FXObject*, FXSelector, void* p) {
		// Erst auswählen, dann das Menü bauen: Sonst gälte es (auch "Löschen")
		// noch für den vorher gewählten Computer.
		const FXEvent* e = (const FXEvent*)p;
		const int r = list->rowAt(e->win_x, e->win_y);
		const std::vector<int> was = list->selectedRows();
		if (r < 0 || std::find(was.begin(), was.end(), r) == was.end()) list->deselect();
		if (r >= 0) list->selectRow(r);
		onList(NULL, 0, NULL);
		return console->listRightClick(p);
	}
	long onThumb(FXObject* o, FXSelector sel, void* p) { return ((FXEvent*)p)->click_count == 2 ? onListOpen(o, sel, p) : 1; }
	long onListOpen(FXObject*, FXSelector, void*) { if (vm()) handle(this, FXSEL(SEL_COMMAND, C_CONNECT), NULL); return 1; }
	long onSnap(FXObject*, FXSelector, void*) { buildActions(); return 1; }
	long onSnapMenu(FXObject*, FXSelector, void* p) {
		FXEvent* e = (FXEvent*)p;
		if (e->moved) return 1;
		FXTreeItem* i = snaps->getItemAt(e->win_x, e->win_y);
		if (!i) return 1;
		snaps->setCurrentItem(i);
		snaps->selectItem(i);
		buildActions();
		if (!snapshot()) return 1;
		popup.reset(mmc::newMenuPane(this));
		for (auto& s : snapItemsMenu()) if (s.text == "-") new FXMenuSeparator(popup.get()); else new FXMenuCommand(popup.get(), fx(s.text), s.icon, this, s.id);
		popup->create();
		popup->popup(NULL, e->root_x, e->root_y);
		return 1;
	}
	long onRefresh(FXObject*, FXSelector, void*) { if (Server* s = server()) { if (!s->backend) s->tried = false; else { bool gone; { Use u(*s); gone = !remote::connected(); } if (gone) { reconnect(*s); return 1; } } } load(); select(selected); return 1; }
	long onTick(FXObject*, FXSelector, void*) {
		// Nicht, während ein Dialog offen ist oder ein Befehl läuft
		if (quiet() && !poll->busy()) if (Server* s = server()) if (s->watcher) {
			const auto r = std::make_shared<std::vector<hv::Vm> >();
			const auto e = std::make_shared<std::string>();
			const auto ok = std::make_shared<bool>(false);
			const std::shared_ptr<hv::Backend> b = s->watcher;
			const unsigned c = changes;
			poll->start([=] { *ok = b->list(*r, *e); }, [=] { if (c == changes && server() == s && quiet()) fresh(*s, *ok, *r, *e); });
			if (++ticks % 4 == 0) { askDetails(); askShot(); }
		}
		getApp()->addTimeout(this, ID_TICK, 3000);
		return 1;
	}
	long onAbout(FXObject*, FXSelector, void*) {
		ice2kui::information(this, MBOX_OK, "Info", "%s\n\nNachbau des Snap-Ins aus Windows Server 2008 für ice2k.\nVirtuelle Computer laufen mit QEMU/KVM (libvirt) oder auf Proxmox VE.", TITLE);
		return 1;
	}
	// Die SSH-Verbindung ist weg (Server neu gestartet, Netz unterbrochen): neu
	// aufbauen, wie beim ersten Anklicken; dabei fragt ssh das Kennwort ab.
	void reconnect(Server& s) {
		const std::string keep = selected;
		status->setText(fx(std::string(remote::lostText()) + " Es wird neu verbunden..."));
		getApp()->flush(TRUE);
		s.state.host.clear();
		s.tried = false;
		load();
		select(keep);
	}
	void fresh(Server& s, bool ok, std::vector<hv::Vm>& n, const std::string& e) {
		const std::string problem = ok ? "" : "Die virtuellen Computer konnten nicht gelesen werden: " + e.substr(0, e.find('\n'));
		// Eine Abfrage kann einmal scheitern; die Liste bleibt dann stehen
		if (!ok && remote::lost(e)) { reconnect(s); return; }
		if (!ok) { if (problem != s.problem) { s.problem = problem; status->setText(fx(problem)); } return; }
		if (problem == s.problem && n == s.vms) return;
		const hv::Vm was = vm() ? *vm() : hv::Vm();
		s.problem = problem;
		s.vms = n;
		showList();
		const hv::Vm now = vm() ? *vm() : hv::Vm();
		if (was.phase != now.phase || was.id != now.id) select(selected);
	}
	long onPoll(FXObject*, FXSelector, void*) { poll->finish(); return 1; }
	long onDetail(FXObject*, FXSelector, void*) { detail->finish(); return 1; }
	long onPeek(FXObject*, FXSelector, void*) { peek->finish(); return 1; }
	static bool suits(hv::Phase p, hv::Action a) {
		switch (a) {
		case hv::START: return p == hv::OFF || p == hv::SAVED;
		case hv::RESUME: return p == hv::PAUSED;
		case hv::PAUSE: case hv::SHUTDOWN: case hv::REBOOT: return p == hv::RUNNING;
		case hv::DISCARD_SAVED: return p == hv::SAVED;
		default: return p == hv::RUNNING || p == hv::PAUSED;
		}
	}
	void power(hv::Action a, const char* q) {
		std::vector<hv::Vm> all = marked();
		if (all.empty()) all.push_back(*vm());
		const bool many = all.size() > 1;
		all.erase(std::remove_if(all.begin(), all.end(), [&](const hv::Vm& v) { return many && !suits(v.phase, a); }), all.end());
		std::string names, errors;
		for (auto& v : all) names += "\n- " + v.name;
		if (q && !ask(many ? std::string(q) + "\n\nBetroffen sind " + std::to_string(all.size()) + ":" + names : q)) return;
		Server* s = server();
		for (auto& v : all) {
			std::string e;
			if (!changePower(this, "Der Status von \"" + fx(v.name) + "\" wird geändert...", s->backend.get(), dynamic_cast<hv::Libvirt*>(s->backend.get()), v, a, e)) errors += "\n\n\"" + v.name + "\": " + e;
		}
		if (!errors.empty()) failed("Fehler beim Versuch, den Status zu ändern.", errors.substr(2));
		load();
		select(selected);
	}
	void connectServer() {
		Server fresh;
		std::string t;
		{
			Use u(fresh);
			if (!remote::chooseComputer(this, t)) return;
			for (auto& s : servers) if (s->state.target == t) { tree->setCurrentItem(s->item); tree->selectItem(s->item); onTree(NULL, 0, NULL); return; }
			if (!t.empty() && !remote::connectTo(this, getApp(), t)) return;
		}
		Server* s = add(fresh.state);
		remember(t, true);
		tree->killSelection();
		tree->setCurrentItem(s->item);
		tree->selectItem(s->item);
		onTree(NULL, 0, NULL);
	}
	void openConnection() {
		Server* s = server();
		Use u(*s);
		const std::string me = remote::self(), arg = "--connect=" + selected, name = "--name=" + vm()->name;
		int p[2];
		if (pipe2(p, O_CLOEXEC) != 0) { failed("Die Verbindung konnte nicht geöffnet werden.", strerror(errno)); return; }
		const pid_t pid = fork();
		if (pid == 0) {
			setsid();
			if (fork() == 0) {
				remote::exportEnv();
				execl(me.c_str(), me.c_str(), arg.c_str(), name.c_str(), (char*)NULL);
				const int why = errno;
				if (write(p[1], &why, sizeof why)) {}
				_exit(127);
			}
			_exit(0);
		}
		::close(p[1]);
		int why = pid < 0 ? errno : 0;
		if (pid > 0 && read(p[0], &why, sizeof why) != sizeof why) why = 0;       // Ende ohne Nachricht: gestartet
		::close(p[0]);
		if (pid > 0) waitpid(pid, NULL, 0);
		if (why) failed("Die Verbindung konnte nicht geöffnet werden.", me + ": " + strerror(why));
	}
};

FXDEFMAP(HvWindow) HvWindowMap[] = {
	FXMAPFUNC(SEL_CHANGED, HvWindow::ID_TREE, HvWindow::onTree),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, HvWindow::ID_TREE, HvWindow::onTreeMenu),
	FXMAPFUNC(SEL_CHANGED, HvWindow::ID_LIST, HvWindow::onList),
	FXMAPFUNC(SEL_SELECTED, HvWindow::ID_LIST, HvWindow::onList),
	FXMAPFUNC(SEL_COMMAND, HvWindow::ID_LIST, HvWindow::onList),
	FXMAPFUNC(SEL_DOUBLECLICKED, HvWindow::ID_LIST, HvWindow::onListOpen),
	FXMAPFUNC(SEL_LEFTBUTTONPRESS, HvWindow::ID_THUMB, HvWindow::onThumb),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, HvWindow::ID_LIST, HvWindow::onListMenu),
	FXMAPFUNC(SEL_COMMAND, HvWindow::ID_SNAPS, HvWindow::onSnap),
	FXMAPFUNC(SEL_CHANGED, HvWindow::ID_SNAPS, HvWindow::onSnap),
	FXMAPFUNC(SEL_RIGHTBUTTONRELEASE, HvWindow::ID_SNAPS, HvWindow::onSnapMenu),
	FXMAPFUNC(SEL_TIMEOUT, HvWindow::ID_TICK, HvWindow::onTick),
	FXMAPFUNC(SEL_IO_READ, HvWindow::ID_POLL, HvWindow::onPoll),
	FXMAPFUNC(SEL_IO_READ, HvWindow::ID_DETAIL, HvWindow::onDetail),
	FXMAPFUNC(SEL_IO_READ, HvWindow::ID_PEEK, HvWindow::onPeek),
	FXMAPFUNC(SEL_CHORE, HvWindow::ID_BUILD, HvWindow::onBuild),
	FXMAPFUNC(SEL_COMMAND, HvWindow::ID_REFRESH, HvWindow::onRefresh),
	FXMAPFUNC(SEL_COMMAND, HvWindow::ID_ABOUT, HvWindow::onAbout),
	FXMAPFUNCS(SEL_COMMAND, HvWindow::ID_CMD, HvWindow::ID_CMD_LAST, HvWindow::onCommand),
};
FXIMPLEMENT(HvWindow, FXMainWindow, HvWindowMap, ARRAYNUMBER(HvWindowMap))

HvWindow::HvWindow(FXApp* a, const remote::State& first) : FXMainWindow(a, TITLE, NULL, NULL, DECOR_ALL, 0,0, 1020,640) {
	static const unsigned char* const D[] = { resico_hv_root, resico_hv_server, resico_hv_vm, resico_hv_vmon, resico_hv_vmpause, resico_hv_vmsaved, resico_hv_snap, resico_hv_now, resico_hv_connect, resico_hv_settings, resico_hv_start, resico_hv_off, resico_hv_shutdown, resico_hv_save, resico_hv_pause, resico_hv_reset, resico_hv_refresh, resico_hv_revert, resico_hv_delete, resico_hv_rename, resico_hv_new, resico_hv_refresh, resico_hv_help, resico_hv_disk, resico_hv_net, resico_hv_add, resico_hv_clone };
	int n = 0;
	for (const unsigned char* d : D) icons[n++] = new FXPNGIcon(a, d, 0, IMAGE_NEAREST);
	setIcon(new FXGIFIcon(a, resico_hv_32));
	setMiniIcon(icons[I_ROOT]);
	poll.reset(new Background(a, this, ID_POLL));
	detail.reset(new Background(a, this, ID_DETAIL));
	peek.reset(new Background(a, this, ID_PEEK));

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
	status = new FXLabel(this, " ", NULL, FRAME_SUNKEN | LAYOUT_SIDE_BOTTOM | LAYOUT_FILL_X | JUSTIFY_LEFT, 0,0,0,0, 4,4,2,2);

	FXSplitter* sp = new FXSplitter(this, SPLITTER_HORIZONTAL | SPLITTER_TRACKING | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXPacker* tf = new FXPacker(sp, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_Y, 0,0,170,0, 0,0,0,0);
	tree = new FXTreeList(tf, this, ID_TREE, TREELIST_BROWSESELECT | TREELIST_SHOWS_LINES | TREELIST_SHOWS_BOXES | TREELIST_ROOT_BOXES | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXSplitter* mid = new FXSplitter(sp, SPLITTER_VERTICAL | SPLITTER_TRACKING | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,600,0);
	auto pane = [&](const FXString& t, int h, FXLabel*& head) {
		FXVerticalFrame* o = new FXVerticalFrame(mid, LAYOUT_FILL_X | (h ? 0 : LAYOUT_FILL_Y), 0,0,0,h, 0,0,0,0, 0,0);
		head = new FXLabel(o, t, NULL, JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 6,4,3,3);
		head->setBackColor(FXRGB(200, 214, 232));
		return new FXPacker(o, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	};
	FXLabel* ignored;
	FXPacker* p = pane("Virtuelle Computer", 210, ignored);
	list = new mmc::List(p, this, ID_LIST, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	list->setMultiSelect(true);
	for (auto& c : { std::make_pair("Name", 160), std::make_pair("Phase", 100), std::make_pair("CPU-Auslastung", 92), std::make_pair("Zugewiesener Speicher", 130), std::make_pair("Betriebszeit", 80), std::make_pair("Status", 80) }) list->appendHeader(c.first, NULL, c.second);
	p = pane(fx(wordSnapshot(true)), 150, snapHead);
	snaps = new FXTreeList(p, this, ID_SNAPS, TREELIST_BROWSESELECT | TREELIST_SHOWS_LINES | TREELIST_SHOWS_BOXES | TREELIST_ROOT_BOXES | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	p = pane("Details", 0, infoHead);
	p->setBackColor(FXRGB(255, 255, 255));
	FXHorizontalFrame* ih = new FXHorizontalFrame(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 8,8,8,8, 12,0);
	ih->setBackColor(FXRGB(255, 255, 255));
	thumb = new FXImageFrame(ih, NULL, FRAME_LINE | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,164,124, 1,1,1,1);
	thumb->setBackColor(FXRGB(60, 60, 60));
	// Doppelklick auf das Bild verbindet, wie im Original
	thumb->enable();
	thumb->setTarget(this);
	thumb->setSelector(ID_THUMB);
	info = new FXVerticalFrame(ih, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,8);
	info->setBackColor(FXRGB(255, 255, 255));
	infoText = new FXLabel(info, " ", NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
	notes = new FXLabel(info, " ", NULL, JUSTIFY_LEFT, 0,0,0,0, 0,0,0,0);
	infoText->setBackColor(FXRGB(255, 255, 255));
	notes->setBackColor(FXRGB(255, 255, 255));

	FXVerticalFrame* af = new FXVerticalFrame(sp, LAYOUT_FILL_Y | LAYOUT_FILL_X, 0,0,230,0, 0,0,0,0, 0,0);
	new FXLabel(af, "Aktionen", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X | FRAME_RAISED, 0,0,0,0, 6,4,2,2);
	FXPacker* as = new FXPacker(af, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	actionScroll = new FXScrollWindow(as, HSCROLLER_NEVER | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	actionScroll->setBackColor(FXRGB(255, 255, 255));
	actions = new FXVerticalFrame(actionScroll, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,0);
	actions->setBackColor(FXRGB(255, 255, 255));

	console->attach(tree, tf, list);
	console->part("Standardsym&bolleiste", bar);
	console->part("&Statusleiste", status);
	console->part("&Aktionsbereich", af);
	console->treeMenu = [this](FXMenuPane* m) { fill(m, serverItems()); };
	console->listMenu = [this](FXMenuPane* m) { fill(m, vmItems()); };

	FXTreeItem* root = tree->appendItem(NULL, TITLE, icons[I_ROOT], icons[I_ROOT]);
	Server* s = add(first);
	// Dieser Computer immer, dazu die gemerkten Server; verbunden wird erst beim Anklicken
	if (!first.target.empty()) add(remote::State());
	for (auto& t : readServers(a)) {
		bool known = false;
		remote::Target x;
		std::string e;
		for (auto& k : servers) if (k->state.target == t) known = true;
		if (known || !remote::parse(t, x, e)) continue;
		remote::State st;
		st.target = t;
		Server* n = add(st);
		tree->setItemText(n->item, fx(Server::upper(x.host)));
	}
	tree->expandTree(root);
	tree->setCurrentItem(s->item);
	tree->selectItem(s->item);
}

void HvWindow::create() {
	FXMainWindow::create();
	for (FXIcon* i : icons) { if (!i) break; i->create(); if (i == icons[I_ADD]) break; }
	setTitle(TITLE);
	show(PLACEMENT_SCREEN);
	getApp()->addTimeout(this, ID_TICK, 3000);
	tree->setFocus();
	getApp()->flush();
	onTree(NULL, 0, NULL);
	// Der erste Computer ist gleich ausgewählt, damit rechts etwas steht
	if (Server* s = server()) if (!s->vms.empty()) { selected = s->vms[0].id; showList(); select(selected); }
}

long HvWindow::onCommand(FXObject*, FXSelector sel, void*) {
	const FXuint c = FXSELID(sel);
	Server* s = server();
	std::string e;
	if (c == C_SERVER) { connectServer(); return 1; }
	if (!s) return 1;
	Host& h = s->host;
	if (c == C_INSTALL) {
		if (!ask("Auf " + s->name() + " werden QEMU/KVM und libvirt installiert.\n\nMöchten Sie fortfahren?")) return 1;
		std::string log;
		svcprobe::Runner r = [&](const std::vector<std::string>& a, std::string& o) { std::string x; const int rc = runnerFor(s)(a, o, x, NULL); o += x; return rc; };
		if (!work(this, "QEMU/KVM wird installiert. Das kann einige Minuten dauern...", [&] { return svcprobe::installPackages(r, { "libvirt-daemon-system", "libvirt-clients", "qemu-system-x86", "qemu-utils" }, log); }))
			failed("Die Pakete konnten nicht installiert werden.", log.size() > 1500 ? log.substr(log.size() - 1500) : log);
		s->tried = false;
		load();
		select("");
		return 1;
	}
	if (c == C_SERVICE) {
		const bool stop = h.virt;
		if (stop && !ask("Möchten Sie den Dienst wirklich beenden?\n\nLaufende virtuelle Computer laufen weiter, lassen sich aber nicht mehr verwalten, bis der\nDienst wieder läuft.")) return 1;
		std::string o;
		const hv::Args a = stop ? hv::Args{ "systemctl", "stop", "libvirtd.socket", "libvirtd-ro.socket", "libvirtd-admin.socket", "libvirtd.service" } : hv::Args{ "systemctl", "start", "libvirtd.service" };
		if (!work(this, stop ? "Der Dienst wird beendet..." : "Der Dienst wird gestartet...", [&] { return runnerFor(s)(a, o, e, NULL) == 0; })) failed(stop ? "Der Dienst konnte nicht beendet werden." : "Der Dienst konnte nicht gestartet werden.", e.empty() ? o : e);
		s->tried = false;
		load();
		select("");
		return 1;
	}
	if (c == C_FORGET) {
		if (servers.size() < 2 || !ask("Möchten Sie " + s->name() + " aus der Konsole entfernen?\n\nAuf dem Server selbst ändert sich nichts.")) return 1;
		const std::string gone = s->state.target;
		{ Use u(*s); remote::forget(); }
		FXTreeItem* i = s->item;
		for (size_t k = 0; k < servers.size(); k++) if (servers[k].get() == s) { servers.erase(servers.begin() + k); break; }
		tree->removeItem(i);
		tree->killSelection();
		tree->setCurrentItem(servers[0]->item);
		tree->selectItem(servers[0]->item);
		remember(gone, false);
		onTree(NULL, 0, NULL);
		return 1;
	}
	if (c == C_NEWVM && s->backend) { std::string id; if (newVmWizard(this, h, id)) { selected = id; load(); select(id); } return 1; }
	if (h.virt) switch (c) {
	case C_NEWDISK: { std::string p; newDiskWizard(this, h, p); return 1; }
	case C_IMPORT: if (importDialog(this, h)) { load(); select(selected); } return 1;
	case C_HOST: hostSettings(this, h); return 1;
	case C_NETS: networkManager(this, h); return 1;
	case C_EDITDISK: editDiskWizard(this, h); return 1;
	case C_INSPECT: inspectDisk(this, h); return 1;
	}
	if ((c == C_SHARED || c == C_SHAREDVM) && s->backend) {
		std::vector<hv::Vm> m = marked();
		if (m.size() < 2) { m.clear(); if (vm()) m.push_back(*vm()); }
		if (sharedDiskWizard(this, h, s->vms, m)) { load(); select(selected); }
		return 1;
	}
	if (!vm()) return 1;
	const hv::Vm v = *vm();
	if (c == C_CONNECT) { openConnection(); return 1; }
	if (c == C_SETTINGS) {
		g_sharedWanted = false;
		bool changed = vmSettings(this, h, v);
		if (g_sharedWanted) changed = sharedDiskWizard(this, h, s->vms, { v }) || changed;
		if (changed) { load(); select(selected); }
		return 1;
	}
	if (c == C_DELETE && !h.virt) {
		hv::Proxmox* p = dynamic_cast<hv::Proxmox*>(s->backend.get());
		// Mit dem Computer verschwinden seine Festplatten, auch wenn andere sie mitbenutzen
		std::vector<std::string> others;
		if (!work(this, "Die Festplatten werden geprüft...", [&] { return p->borrowers(v, others, e); })) { failed("\"" + v.name + "\" wurde nicht gelöscht.", e); return 1; }
		if (!others.empty()) { failed("\"" + v.name + "\" wurde nicht gelöscht.", "Eine seiner Festplatten benutzen auch: " + joined(others, ", ") + ". Proxmox würde sie mit allen Daten löschen.\n\nEntfernen Sie die gemeinsame Festplatte zuerst dort: Einstellungen..., Festplatte, Trennen."); return 1; }
		if (!ask("Möchten Sie den virtuellen Computer \"" + v.name + "\" wirklich löschen?\n\nProxmox löscht dabei auch seine virtuellen Festplatten mit allen Daten. Das lässt sich nicht\nrückgängig machen.")) return 1;
		if (!work(this, "\"" + fx(v.name) + "\" wird gelöscht...", [&] { return p->remove(v, e); })) failed("\"" + v.name + "\" konnte nicht gelöscht werden.", e);
		load();
		select("");
		return 1;
	}
	if (c == C_TRANSFER || c == C_REPLICA) {
		std::vector<Host*> peers;
		for (auto& x : servers) if (x.get() != s) { if (!x->tried && x->state.target.empty()) probe(*x); if (x->backend) peers.push_back(&x->host); }
		if (c == C_REPLICA) { if (replicaVm(this, h, peers, v)) { load(); select(selected); } return 1; }
		std::string id;
		Host* to = NULL;
		const bool ok = transferVm(this, h, peers, v, to, id);
		if (ok) for (auto& x : servers) if (&x->host == to) { tree->killSelection(); tree->setCurrentItem(x->item); tree->selectItem(x->item); }
		selected = ok ? id : v.id;
		load();
		select(selected);
		return 1;
	}
	if (c == C_CLONE) {
		std::string id = v.id;
		if (cloneVm(this, h, v, s->vms, id)) { selected = id; load(); select(id); }
		return 1;
	}
	if (h.virt) switch (c) {
	case C_EXPORT: exportDialog(this, h, v); return 1;
	case C_DELETE: {
		std::vector<hv::Vm> all = marked();
		if (all.empty()) all.push_back(v);
		std::string names;
		for (auto& x : all) names += "\n- " + x.name;
		if (!ask((all.size() > 1 ? "Möchten Sie diese " + std::to_string(all.size()) + " virtuellen Computer wirklich löschen?\n" + names : "Möchten Sie den virtuellen Computer \"" + v.name + "\" wirklich löschen?") + "\n\nDie virtuellen Festplatten bleiben erhalten, die Liste der " + wordSnapshot(true) + " geht verloren.")) return 1;
		for (auto& x : all) if (!work(this, "\"" + fx(x.name) + "\" wird gelöscht...", [&] { return h.virt->remove(x, e); })) failed("\"" + x.name + "\" konnte nicht gelöscht werden.", e);
		load();
		select("");
		return 1;
	}
	}
	switch (c) {
	case C_START: power(hv::START, NULL); break;
	case C_OFF: power(hv::TURN_OFF, "Möchten Sie den ausgewählten virtuellen Computer wirklich ausschalten?\n\nNicht gespeicherte Daten gehen verloren."); break;
	case C_SHUTDOWN: power(hv::SHUTDOWN, "Möchten Sie das Betriebssystem im ausgewählten virtuellen Computer herunterfahren?"); break;
	case C_REBOOT: power(hv::REBOOT, "Möchten Sie das Betriebssystem im ausgewählten virtuellen Computer neu starten?"); break;
	case C_SAVE: power(hv::SAVE, NULL); break;
	case C_PAUSE: power(hv::PAUSE, NULL); break;
	case C_RESUME: power(hv::RESUME, NULL); break;
	case C_RESET: power(hv::RESET, "Möchten Sie den ausgewählten virtuellen Computer wirklich zurücksetzen?\n\nNicht gespeicherte Daten gehen verloren."); break;
	case C_DISCARD: power(hv::DISCARD_SAVED, "Möchten Sie den gespeicherten Zustand wirklich löschen?\n\nDer virtuelle Computer startet danach wie nach dem Ausschalten."); break;
	case C_SNAPSHOT: {
		char b[64];
		const time_t t = time(NULL);
		struct tm m;
		localtime_r(&t, &m);
		strftime(b, sizeof b, " - (%d.%m.%Y - %H:%M:%S)", &m);
		std::vector<hv::Vm> all = marked();
		if (all.empty()) all.push_back(v);
		for (auto& x : all) if (!work(this, fx(wordSnapshot() + " von \"" + x.name + "\" wird erstellt..."), [&] { return s->backend->takeSnapshot(x, x.name + b, e); })) failed(wordSnapshot() + " von \"" + x.name + "\" konnte nicht erstellt werden.", e);
		load();
		select(selected);
		break;
	}
	case C_MOVE: {
		std::string id = v.id;
		if (moveVm(this, h, v, id)) { selected = id; load(); select(id); }
		return 1;
	}
	case C_RENAME: {
		FXString n = fx(v.name);
		if (!mmc::askText(this, "Umbenennen", "Neuer Name:", n)) break;
		e = hv::checkName(n.text());
		if (!e.empty() || !s->backend->rename(v, n.text(), e)) failed("\"" + v.name + "\" konnte nicht umbenannt werden.", e);
		load();
		select(selected);
		break;
	}
	case C_REVERT: case C_APPLY: {
		const hv::Snapshot* p = c == C_APPLY ? snapshot() : NULL;
		if (c == C_REVERT) for (auto& x : shownSnaps) if (x.current) p = &x;
		if (!p) break;
		const hv::Snapshot q = *p;
		if (!ask("Möchten Sie \"" + q.name + "\" anwenden?\n\nDer jetzige Stand des virtuellen Computers geht dabei verloren. Brauchen Sie ihn noch,\nerstellen Sie vorher einen neuen " + wordSnapshot() + ".")) break;
		if (!work(this, "\"" + fx(q.name) + "\" wird angewendet...", [&] { return s->backend->applySnapshot(v, q, e); })) failed("\"" + q.name + "\" konnte nicht angewendet werden.", e);
		load();
		select(selected);
		break;
	}
	case C_SNAPRENAME: {
		if (!snapshot()) break;
		const hv::Snapshot q = *snapshot();
		FXString n = fx(q.name);
		if (!mmc::askText(this, "Umbenennen", "Neuer Name:", n)) break;
		if (!s->backend->renameSnapshot(v, q, n.text(), e)) failed("\"" + q.name + "\" konnte nicht umbenannt werden.", e);
		select(selected);
		break;
	}
	case C_SNAPDELETE: case C_SNAPTREE: {
		if (!snapshot()) break;
		const hv::Snapshot q = *snapshot();
		const bool all = c == C_SNAPTREE;
		if (!ask("Möchten Sie \"" + q.name + "\"" + (all ? " und alles, was darauf aufbaut," : "") + " wirklich löschen?")) break;
		if (!work(this, "\"" + fx(q.name) + "\" wird gelöscht...", [&] { return s->backend->removeSnapshot(v, q, all, e); })) failed("\"" + q.name + "\" konnte nicht gelöscht werden.", e);
		select(selected);
		break;
	}
	}
	return 1;
}

int main(int argc, char* argv[]) {
	remote::start(argc, argv);
	FXApp app("HvMgr", "Ice2KProj");
	ice2kui::Session ice2kSession(app);
	app.init(argc, argv);
	dialogTitle() = TITLE;
	for (int i = 1; i < argc; i++) if (!strncmp(argv[i], "--connect=", 10)) {
		std::string name;
		for (int k = 1; k < argc; k++) if (!strncmp(argv[k], "--name=", 7)) name = argv[k] + 7;
		return vmConnect(app, argv[i] + 10, name);
	}
	// Der Zustand aus "--computer=" gehört dem ersten Server im Baum
	const remote::State first = remote::state();
	remote::state() = remote::State();
	new HvWindow(&app, first);
	app.create();
	return app.run();
}
