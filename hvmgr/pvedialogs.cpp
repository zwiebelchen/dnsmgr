// pvedialogs.cpp -- Einstellungen und Assistent für Computer auf Proxmox VE
//
// Gearbeitet wird direkt mit den Schlüsseln aus der Konfiguration von Proxmox
// (scsi0, net0 ...). Was hier keine Seite hat, bleibt so unberührt; gespeichert
// wird nur der Unterschied.
#include "hvdialogs.h"
#include "hvparts.h"
#include "res/foxres.h"
#include "../common/ui/wizard08.h"

#include <set>
#include <algorithm>
#include <sstream>

typedef hv::PveConf Conf;
typedef hv::PveProp Prop;

static std::string val(const Conf& c, const std::string& k) { const auto i = c.find(k); return i == c.end() ? "" : i->second; }
static void put(Conf& c, const std::string& k, const std::string& v) { if (v.empty()) c.erase(k); else c[k] = v; }
static bool is(const std::string& k, const char* bus) { const size_t n = strlen(bus); return k.compare(0, n, bus) == 0 && k.size() > n && k.find_first_not_of("0123456789", n) == std::string::npos; }
static std::string file(const std::string& vol) { const size_t p = vol.find_last_of("/:"); return p == std::string::npos ? vol : vol.substr(p + 1); }
// Verzeichnisse können Snapshots nur mit qcow2
static bool onFiles(const std::string& type) { return type == "dir" || type == "nfs" || type == "cifs"; }

static std::string checkPveName(const std::string& n) {
	if (n.empty()) return "Geben Sie einen Namen ein.";
	bool ok = n.size() < 254 && n[0] != '-' && n[0] != '.' && n.back() != '-' && n.back() != '.' && n.find("..") == std::string::npos;
	for (unsigned char c : n) ok = ok && c < 128 && (isalnum(c) || c == '-' || c == '.');
	return ok ? "" : "Proxmox erlaubt im Namen nur Buchstaben ohne Umlaute, Ziffern, Bindestrich und\nPunkt, zum Beispiel \"server-01\".";
}

static FXListBox* choice(FXComposite* p, const std::vector<std::pair<std::string, std::string> >& v, const std::string& now, FXuint opts = 0) {
	FXListBox* l = new FXListBox(p, NULL, 0, FIELD | LISTBOX_NORMAL | (dynamic_cast<FXHorizontalFrame*>(p) ? LAYOUT_CENTER_Y : 0) | opts);
	for (auto& x : v) { l->appendItem(fx(x.second)); if (x.first == now) l->setCurrentItem(l->getNumItems() - 1); }
	l->setNumVisible(std::max(1, std::min(10, l->getNumItems())));
	return l;
}
static void known(std::vector<std::pair<std::string, std::string> >& v, const std::string& now, const std::string& text) {
	for (auto& x : v) if (x.first == now) return;
	v.emplace_back(now, text);
}
static std::vector<std::pair<std::string, std::string> > pairs(const std::vector<hv::Storage>& st) {
	std::vector<std::pair<std::string, std::string> > v;
	for (auto& s : st) v.emplace_back(s.id, s.id + "  (" + s.type + ", " + gb(s.free) + " frei)");
	return v;
}
static const std::vector<std::pair<std::string, std::string> > OS = {
	{ "l26", "Linux (Kernel 2.6 bis 6.x)" }, { "win11", "Windows 11, Server 2022/2025" }, { "win10", "Windows 10, Server 2016/2019" }, { "win8", "Windows 8, Server 2012" }, { "win7", "Windows 7, Server 2008 R2" },
	{ "w2k8", "Windows Vista, Server 2008" }, { "w2k3", "Windows Server 2003" }, { "wxp", "Windows XP" }, { "w2k", "Windows 2000" }, { "l24", "Linux (Kernel 2.4)" }, { "solaris", "Solaris" }, { "other", "Anderes" } };

// Nur Dateien haben eine Wahl; LVM, ZFS und Ceph speichern immer raw
static void fillFormats(FXListBox* l, bool files) {
	l->clearItems();
	if (files) { l->appendItem("qcow2 (wächst mit dem Inhalt, kann Snapshots)"); l->appendItem("raw (schneller, ohne Snapshots)"); }
	else l->appendItem("raw (gibt dieser Speicher vor)");
	l->setNumVisible(l->getNumItems());
}

// ---------------------------------------------------------------------
// Einstellungen
// ---------------------------------------------------------------------
namespace {
class PveSettings : public Dlg {
	enum Page { ADD, SHAREDADD, BIOS, MEMORY, CPU, DISK, DVD, NIC, SERIAL, UNUSED, OTHERS, NAME, INTEGRATION, AUTOSTART, DISPLAY, HEADING };
	struct Ref { Page page; std::string key; };
	Host& h;
	hv::Proxmox& p;
	const hv::Vm vm;
	const bool off;
	Conf old, now;
	std::map<std::string, long> grow;      // Festplatte -> neue Größe in GB
	std::vector<hv::Storage> stores;
	std::vector<std::string> bridges, isos;
	bool haveIsos = false, wantShared = false;
	long hostMemory = 0;
	int hostCpus = 0;
	FXTreeList* tree;
	FXVerticalFrame* right;
	FXLabel* caption;
	std::map<FXTreeItem*, Ref> refs;
	std::function<bool()> take;
	FXTreeItem* shownItem = NULL;
	FXObject* pending = NULL;
public:
	bool saved = false;
	virtual ~PveSettings() { if (pending) getApp()->removeChore(pending, 0); }
	PveSettings(FXWindow* owner, Host& host, hv::Proxmox& b, const hv::Vm& v) : Dlg(owner, "Einstellungen für " + fx(v.name) + " auf " + fx(v.node)), h(host), p(b), vm(v), off(v.phase == hv::OFF) {
		FXHorizontalFrame* r = buttons();
		enter = [this] { if (apply()) finish(true); };
		button(r, "OK", enter, BUTTON_DEFAULT | BUTTON_INITIAL);
		button(r, "Abbrechen", [this] { finish(false); });
		button(r, "Ü&bernehmen", [this] { if (apply()) rebuild(); });
		FXHorizontalFrame* f = new FXHorizontalFrame(this, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,740,430, 0,0,0,0, 10,0);
		FXPacker* t = new FXPacker(f, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FILL_Y, 0,0,260,0, 0,0,0,0);
		tree = new FXTreeList(t, NULL, 0, TREELIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		tree->setTarget(on([this] { change(); }, SEL_CHANGED));
		FXVerticalFrame* o = new FXVerticalFrame(f, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,6);
		caption = new FXLabel(o, " ", NULL, ICON_BEFORE_TEXT | JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 6,6,3,3);
		caption->setBackColor(getApp()->getSelbackColor());
		caption->setTextColor(getApp()->getSelforeColor());
		right = new FXVerticalFrame(o, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 4,4,4,4, 0,8);
		if (!off) new FXLabel(o, "Der virtuelle Computer läuft. Was Proxmox nicht im Betrieb ändern kann, gilt\nerst, wenn er aus- und wieder eingeschaltet wurde.", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X | LAYOUT_SIDE_BOTTOM);
	}
	bool load(std::string& e) {
		std::string x;
		if (!p.conf(vm, old, e)) return false;
		now = old;
		p.storages(vm.node, stores, x);
		p.bridges(vm.node, bridges, x);
		p.hostInfo(vm.node, hostMemory, hostCpus, x);
		return true;
	}
	virtual void create() { fill(); Dlg::create(); select(find(MEMORY, "")); }

private:
	FXIcon* ic(const unsigned char* d) { return ::icon(getApp(), d); }
	FXTreeItem* find(Page g, const std::string& k) { for (auto& r : refs) if (r.second.page == g && r.second.key == k) return r.first; return tree->getFirstItem(); }
	void select(FXTreeItem* i) { tree->killSelection(); tree->setCurrentItem(i); tree->selectItem(i); tree->makeItemVisible(i); showItem(i); }
	static std::string diskSize(const Prop& d) { const std::string s = d.get("size"); return !s.empty() ? s : d.get("").find(':') != std::string::npos && isdigit((unsigned char)d.get("")[d.get("").find(':') + 1]) ? "neu, " + d.get("").substr(d.get("").find(':') + 1) + "G" : ""; }

	static bool shared(const Prop& d) { return hv::isShared(d); }

	void fill() {
		tree->clearItems();
		refs.clear();
		shownItem = NULL;
		auto add = [&](FXTreeItem* q, const std::string& t, const unsigned char* i, Page g, const std::string& k = "") { FXTreeItem* x = tree->appendItem(q, fx(t), ic(i), ic(i)); refs[x] = Ref{ g, k }; return x; };
		FXTreeItem* hw = add(NULL, "Hardware", resico_hv_ctrl, HEADING);
		add(hw, "Hardware hinzufügen", resico_hv_add, ADD);
		add(hw, val(now, "bios") == "ovmf" ? "Firmware (UEFI)" : "BIOS", resico_hv_bios, BIOS);
		add(hw, "Arbeitsspeicher (" + std::to_string(memory()) + " MB)", resico_hv_mem, MEMORY);
		add(hw, "Prozessor (" + std::to_string(cores() * sockets()) + ")", resico_hv_cpu, CPU);
		for (auto& x : now) if (hv::isDisk(x.first)) {
			const Prop d(x.second);
			if (d.get("media") == "cdrom") add(hw, "DVD-Laufwerk " + x.first + " (" + (d.get("") == "none" ? "Keins" : file(d.get(""))) + ")", resico_hv_dvd, DVD, x.first);
			else add(hw, (shared(d) ? "Gemeinsame Festplatte " : "Festplatte ") + x.first + " (" + diskSize(d) + ")", resico_hv_disk, DISK, x.first);
		}
		for (auto& x : now) if (is(x.first, "net")) { const Prop n(x.second); add(hw, "Netzwerkkarte " + x.first + " (" + (n.get("bridge").empty() ? "Nicht verbunden" : n.get("bridge")) + ")", resico_hv_nic, NIC, x.first); }
		for (auto& x : now) if (is(x.first, "serial")) add(hw, "COM " + std::to_string(atoi(x.first.c_str() + 6) + 1) + " (" + x.second + ")", resico_hv_ctrl, SERIAL, x.first);
		for (auto& x : now) if (is(x.first, "unused")) add(hw, "Nicht angeschlossen (" + file(x.second) + ")", resico_hv_disk, UNUSED, x.first);
		for (auto& x : now) if (is(x.first, "hostpci") || is(x.first, "usb") || is(x.first, "tpmstate")) add(hw, (is(x.first, "tpmstate") ? "Trusted Platform Module" : is(x.first, "usb") ? "USB-Gerät " + x.first : "PCI-Gerät " + x.first), resico_hv_ctrl, OTHERS, x.first);
		add(hw, "Anzeige", resico_hv_connect, DISPLAY);
		FXTreeItem* m = add(NULL, "Verwaltung", resico_hv_settings, HEADING, "v");
		add(m, "Name", resico_hv_name, NAME);
		add(m, "Integrationsdienste", resico_hv_integration, INTEGRATION);
		add(m, "Automatische Startaktion", resico_hv_autostart, AUTOSTART);
		tree->expandTree(hw);
		tree->expandTree(m);
	}
	long memory() const { const Prop m(val(now, "memory")); const long v = atol((m.get("current").empty() ? m.get("") : m.get("current")).c_str()); return v ? v : 512; }
	int cores() const { return std::max(1, atoi(val(now, "cores").c_str())); }
	int sockets() const { return std::max(1, atoi(val(now, "sockets").c_str())); }

	void change() {
		FXTreeItem* i = tree->getCurrentItem();
		if (!i || i == shownItem) return;
		if (take && !take()) { FXTreeItem* b = shownItem; tree->killSelection(); tree->setCurrentItem(b); tree->selectItem(b); return; }
		const Ref r = refs[i];
		later(r.page, r.key);
	}
	void later(Page g, const std::string& k) {
		if (g == SHAREDADD) { wantShared = true; g = ADD; }
		getApp()->removeChore(pending, 0);
		pending = on([=] { pending = NULL; take = nullptr; fill(); select(find(g, k)); }, SEL_CHORE);
		getApp()->addChore(pending, 0);
	}
	void rebuild() { const Ref r = refs[shownItem]; later(r.page, r.key); }

	bool apply() {
		if (take && !take()) return false;
		std::string e, lost;
		std::vector<std::string> wait;
		for (auto& x : old) if (is(x.first, "unused") && !now.count(x.first)) { bool used = false; for (auto& y : now) used = used || (hv::isDisk(y.first) && Prop(y.second).get("") == x.second); if (!used) lost += "\n" + x.second; }
		if (!lost.empty() && ice2kui::question(this, MBOX_YES_NO, TITLE, "Diese virtuellen Festplatten werden jetzt mit ihrem Inhalt gelöscht:\n%s\n\nMöchten Sie fortfahren?", lost.c_str()) != MBOX_CLICKED_YES) return false;
		// Bootreihenfolge ohne Geräte, die es nicht mehr gibt
		Prop b(val(now, "boot"));
		if (!b.get("order").empty()) {
			std::istringstream in(b.get("order"));
			std::string o;
			for (std::string k; std::getline(in, k, ';'); ) if (now.count(k)) o += (o.empty() ? "" : ";") + k;
			b.set("order", o);
			put(now, "boot", b.str());
		}
		// Verkleinern: erst nachsehen, was auf der Platte liegt, und fragen
		std::map<std::string, hv::DiskLayout> cut;
		for (auto& g : grow) if (now.count(g.first) && g.second * 1073741824.0 < hv::pveSize(Prop(val(old, g.first)).get("size"))) {
			hv::DiskLayout l;
			if (!work(this, "Die Partitionen auf " + fx(g.first) + " werden gelesen...", [&] { return p.shrinkInfo(vm, g.first, l, e); })) return fail("Die Festplatte " + g.first + " lässt sich nicht verkleinern.\n\n" + e);
			if (!(e = hv::shrinkProblem(l, g.second)).empty()) return fail(e);
			if (!askShrink(this, "Die Festplatte " + g.first, l, g.second)) return false;
			cut[g.first] = l;
		}
		bool stored = false;
		const bool ok = work(this, "Die Einstellungen werden übernommen...", [&] {
			if (!p.apply(vm, old, now, wait, e)) return false;
			stored = true;
			while (!grow.empty()) { const auto g = *grow.begin(); if (now.count(g.first) && !(cut.count(g.first) ? p.shrink(vm, cut[g.first], g.second, e) : p.resize(vm, g.first, g.second, e))) { e = "Die Größe der Festplatte " + g.first + " ließ sich nicht ändern: " + e; return false; } grow.erase(g.first); }
			return true;
		});
		// Auch wenn nur das Vergrößern scheitert, ist der Rest schon gespeichert
		std::string x;
		Conf c;
		if (stored) { saved = true; grow.clear(); if (p.conf(vm, c, x)) old = now = c; }
		if (!ok) { if (stored) rebuild(); return fail("Die Einstellungen konnten nicht " + std::string(stored ? "vollständig " : "") + "übernommen werden.\n\n" + e); }
		if (!off && !wait.empty()) ice2kui::information(this, MBOX_OK, TITLE, "Die Einstellungen sind gespeichert.\n\nDiese gelten erst, wenn der virtuelle Computer aus- und wieder eingeschaltet wurde:\n%s", joined(wait, ", ").c_str());
		return true;
	}

	void showItem(FXTreeItem* item) {
		shownItem = item;
		take = nullptr;
		while (right->getFirst()) delete right->getFirst();
		const std::string t = item->getText().text();
		const size_t q = t.find(" (");
		caption->setText(fx(q == std::string::npos ? t : t.substr(0, q)));
		caption->setIcon(item->getOpenIcon());
		Ref ref = refs[item];
		if (wantShared && ref.page == ADD) { ref.page = SHAREDADD; caption->setText("Gemeinsame Festplatte hinzufügen"); }
		wantShared = false;
		page(ref);
		right->create();
		right->recalc();
		right->layout();
	}
	std::vector<std::pair<std::string, std::string> > bridgeList(const std::string& cur) const {
		std::vector<std::pair<std::string, std::string> > v = { { "", "Nicht verbunden" } };
		for (auto& b : bridges) v.emplace_back(b, b);
		known(v, cur, cur);
		return v;
	}
	void remove(const std::string& k) { now.erase(k); grow.erase(k); later(ADD, ""); }

	void page(const Ref& r) {
		const std::string key = r.key;
		switch (r.page) {
		case HEADING: wrapped(right, "Wählen Sie links eine Einstellung aus."); break;
		case ADD: {
			wrapped(right, "Wählen Sie die Geräte aus, die hinzugefügt werden sollen, und klicken Sie auf\n\"Hinzufügen\".");
			mmc::List* l = listBox(right, 130, { { "Gerät", 300 } });
			l->appendItem("Festplatte", NULL, ic(resico_hv_disk));
			l->appendItem("DVD-Laufwerk", NULL, ic(resico_hv_dvd));
			l->appendItem("Netzwerkkarte", NULL, ic(resico_hv_nic));
			l->appendItem("COM-Anschluss (serielle Konsole)", NULL, ic(resico_hv_ctrl));
			l->appendItem("Gemeinsame Festplatte für mehrere Computer", NULL, ic(resico_hv_disk));
			l->selectRow(0);
			button(right, "&Hinzufügen", [=] {
				const int k = l->currentRow();
				if (k == 4) { later(SHAREDADD, ""); return; }
				const std::string n = k == 0 ? hv::freeKey(now, "scsi") : k == 1 ? (hv::freeKey(now, "ide").empty() ? hv::freeKey(now, "sata") : hv::freeKey(now, "ide")) : hv::freeKey(now, k == 2 ? "net" : "serial");
				if (n.empty()) { fail("Dafür ist kein Platz mehr frei."); return; }
				if (k == 0) { if (stores.empty()) { fail("Auf diesem Knoten gibt es keinen Speicher für virtuelle Festplatten."); return; } now[n] = newDisk(stores[0], 32); later(DISK, n); }
				else if (k == 1) { now[n] = "none,media=cdrom"; later(DVD, n); }
				else if (k == 2) { now[n] = "virtio" + (bridges.empty() ? std::string() : ",bridge=" + bridges[0]); later(NIC, n); }
				else { now[n] = "socket"; later(SERIAL, n); }
			}, LAYOUT_RIGHT);
			break;
		}
		case SHAREDADD: sharedPage(); break;
		case BIOS: {
			const bool uefi = val(now, "bios") == "ovmf";
			const Prop efi(val(now, "efidisk0"));
			wrapped(right, uefi ? fx(std::string("Dieser Computer startet mit UEFI") + (efi.get("pre-enrolled-keys") == "1" ? ", die Schlüssel für den sicheren Start sind eingetragen." : ", ohne Schlüssel für den sicheren Start.")) : FXString("Dieser Computer startet mit dem BIOS (SeaBIOS)."));
			wrapped(right, "Startreihenfolge: Legen Sie fest, von welchen Geräten der Computer startet.");
			FXHorizontalFrame* f = row(right);
			mmc::List* l = listBox(f, 150, { { "Gerät", 210 }, { "Start", 60 } }, LAYOUT_FIX_WIDTH);
			l->getParent()->setWidth(300);
			// Ausgewählte Geräte zuerst, dann der Rest
			std::shared_ptr<std::vector<std::pair<std::string, bool> > > v(new std::vector<std::pair<std::string, bool> >);
			std::istringstream in(Prop(val(now, "boot")).get("order"));
			for (std::string k; std::getline(in, k, ';'); ) if (now.count(k)) v->emplace_back(k, true);
			const bool none = v->empty();
			for (auto& x : now) if (hv::isDisk(x.first) || is(x.first, "net")) { bool have = false; for (auto& y : *v) have = have || y.first == x.first; if (!have) v->emplace_back(x.first, false); }
			auto show = [=](int sel) { l->clearItems(); for (auto& x : *v) l->appendItem(fx(x.first + (is(x.first, "net") ? " (Netzwerk)" : Prop(val(now, x.first)).get("media") == "cdrom" ? " (DVD)" : " (Festplatte)") + "\t" + (x.second ? "Ja" : "Nein"))); if (!v->empty()) l->selectRow(sel); };
			FXVerticalFrame* b = new FXVerticalFrame(f, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,6);
			std::shared_ptr<bool> touched(new bool(false));
			auto move = [=](int by) { const int i = l->currentRow(), j = i + by; if (i < 0 || j < 0 || j >= (int)v->size()) return; std::swap((*v)[i], (*v)[j]); *touched = true; show(j); };
			button(b, "Nach &oben", [=] { move(-1); });
			button(b, "Nach &unten", [=] { move(1); });
			button(b, "&Ein/Aus", [=] { const int i = l->currentRow(); if (i < 0) return; (*v)[i].second = !(*v)[i].second; *touched = true; show(i); });
			if (none) wrapped(right, "Noch ist keine Reihenfolge festgelegt; Proxmox wählt selbst.");
			show(0);
			take = [=] {
				if (!*touched) return true;
				std::string o;
				for (auto& x : *v) if (x.second) o += (o.empty() ? "" : ";") + x.first;
				if (o.empty()) return fail("Mindestens ein Gerät muss zum Starten eingeschaltet sein.");
				now["boot"] = "order=" + o;
				return true;
			};
			break;
		}
		case MEMORY: {
			wrapped(right, "Geben Sie an, wie viel Arbeitsspeicher diesem virtuellen Computer zugewiesen wird.");
			FXHorizontalFrame* f = row(right);
			label(f, "&Arbeitsspeicher:", 110);
			FXTextField* m = field(f, std::to_string(memory()), 8);
			label(f, "MB");
			if (hostMemory) label(f, "(Der Knoten hat " + fx(std::to_string(hostMemory)) + " MB.)");
			FXVerticalFrame* g = group(right, "Dynamischer Arbeitsspeicher (Ballooning)");
			const std::string bl = val(now, "balloon");
			const long lo0 = bl.empty() ? 0 : atol(bl.c_str());
			FXCheckButton* dy = new FXCheckButton(g, "&Dynamischen Arbeitsspeicher aktivieren");
			dy->setCheck(lo0 > 0 && lo0 < memory());
			f = row(g);
			FXLabel* t = label(f, "&Minimaler RAM:", 130);
			FXTextField* lo = field(f, std::to_string(lo0 > 0 ? lo0 : std::max(16L, memory() / 2)), 8);
			FXLabel* u = label(f, "MB");
			auto sync = [=] { for (FXWindow* w : { (FXWindow*)t, (FXWindow*)lo, (FXWindow*)u }) setOn(w, dy->getCheck()); };
			dy->setTarget(on(sync));
			sync();
			wrapped(g, "Wird der Speicher des Knotens knapp (ab 80 Prozent), nimmt Proxmox dem Gast bis zu\ndiesem Wert etwas weg. Der Gast braucht dafür den Balloon-Treiber.");
			take = [=] {
				const long n = atol(m->getText().text()), k = atol(lo->getText().text());
				if (n < 16) return fail("Geben Sie mindestens 16 MB Arbeitsspeicher an.");
				if (hostMemory && n > hostMemory) return fail("So viel Arbeitsspeicher hat der Knoten nicht (" + std::to_string(hostMemory) + " MB).");
				if (dy->getCheck() && (k < 16 || k >= n)) return fail("Der minimale RAM muss mindestens 16 MB und kleiner als der Arbeitsspeicher sein.");
				if (n != memory()) now["memory"] = std::to_string(n);
				if (dy->getCheck()) now["balloon"] = std::to_string(k); else if (lo0 > 0) put(now, "balloon", lo0 < n ? "" : bl);
				return true;
			};
			break;
		}
		case CPU: {
			wrapped(right, "Der virtuelle Computer bekommt so viele Prozessoren, wie Sockel und Kerne\nzusammen ergeben.");
			auto spin = [&](const char* t, int v) { FXHorizontalFrame* f = row(right); label(f, t, 110); FXSpinner* s = new FXSpinner(f, 4, NULL, 0, FIELD | SPIN_NORMAL | LAYOUT_CENTER_Y); s->setRange(1, std::max(128, v)); s->setValue(v); return s; };
			FXSpinner* a = spin("&Sockel:", sockets());
			FXSpinner* b = spin("&Kerne je Sockel:", cores());
			const Prop c(val(now, "cpu"));
			const std::string cur = c.get("").empty() ? c.get("cputype") : c.get("");
			std::vector<std::pair<std::string, std::string> > v = { { "", "Vorgabe von Proxmox (kvm64)" }, { "x86-64-v2-AES", "x86-64-v2-AES (läuft auf fast jedem Knoten)" }, { "x86-64-v3", "x86-64-v3 (ab Intel Haswell / AMD EPYC)" }, { "host", "host (wie der Knoten, am schnellsten)" } };
			known(v, cur, cur);
			FXHorizontalFrame* f = row(right);
			label(f, "&Typ:", 110);
			FXListBox* l = choice(f, v, cur);
			wrapped(right, "Mit \"host\" gelingt eine Livemigration nur zwischen Knoten mit gleichem Prozessor.");
			if (hostCpus) wrapped(right, "Der Knoten hat " + fx(std::to_string(hostCpus)) + " logische Prozessoren.");
			take = [=] {
				const int n = a->getValue() * b->getValue();
				if (hostCpus && n > hostCpus) return fail("Der Knoten hat nur " + std::to_string(hostCpus) + " logische Prozessoren.");
				if (a->getValue() != sockets()) now["sockets"] = std::to_string(a->getValue());
				if (b->getValue() != cores()) now["cores"] = std::to_string(b->getValue());
				const std::string t = v[l->getCurrentItem()].first;
				if (t != cur) { Prop q(val(now, "cpu")); q.set("cputype", ""); q.set("", t); put(now, "cpu", t.empty() && q.parts.empty() ? "" : q.str()); }
				return true;
			};
			break;
		}
		case DISK: diskPage(key); break;
		case DVD: {
			if (!haveIsos) { std::string e; if (!work(this, "Die Abbilder werden ermittelt...", [&] { return p.isos(vm.node, isos, e); })) wrapped(right, fx("Die Abbilder konnten nicht gelesen werden: " + e)); haveIsos = true; }
			const Prop d(val(now, key));
			std::vector<std::pair<std::string, std::string> > v = { { "none", "Kein Medium" }, { "cdrom", "Physisches CD/DVD-Laufwerk des Knotens" } };
			for (auto& i : isos) v.emplace_back(i, i);
			known(v, d.get(""), d.get(""));
			wrapped(right, "Wählen Sie das Medium aus. Angeboten werden die ISO-Abbilder aus den Speichern\ndes Knotens.");
			FXListBox* l = choice(right, v, d.get(""), LAYOUT_FILL_X);
			button(right, "&Entfernen", [=] { remove(key); }, LAYOUT_RIGHT);
			take = [=] { const std::string n = v[l->getCurrentItem()].first; if (n != d.get("")) { Prop q(d); q.set("", n); q.set("size", ""); now[key] = q.str(); } return true; };
			break;
		}
		case NIC: {
			const Prop n(val(now, key));
			static const char* M[] = { "virtio", "e1000", "e1000e", "rtl8139", "vmxnet3", "ne2k_pci" };
			std::string model = n.get("model"), mac = n.get("macaddr");
			for (auto& x : n.parts) for (const char* m : M) if (x.first == m || (x.first.empty() && x.second == m)) { model = m; if (!x.first.empty()) mac = x.second; }
			const std::string mod0 = model, mac0 = mac;
			const auto bl = bridgeList(n.get("bridge"));
			FXHorizontalFrame* f = row(right);
			label(f, "&Netzwerk:", 90);
			FXListBox* b = choice(f, bl, n.get("bridge"), LAYOUT_FILL_X);
			f = row(right);
			FXCheckButton* vl = new FXCheckButton(f, "&VLAN-ID verwenden:", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
			FXTextField* vid = field(f, n.get("tag"), 6);
			vl->setCheck(!n.get("tag").empty());
			setOn(vid, vl->getCheck());
			vl->setTarget(on([=] { setOn(vid, vl->getCheck()); }));
			std::vector<std::pair<std::string, std::string> > mv = { { "virtio", "VirtIO (schnell, braucht Treiber unter Windows)" }, { "e1000", "Intel E1000" }, { "e1000e", "Intel E1000E" }, { "rtl8139", "Realtek RTL8139 (alte Systeme)" }, { "vmxnet3", "VMware vmxnet3" } };
			known(mv, model, model);
			f = row(right);
			label(f, "&Modell:", 90);
			FXListBox* m = choice(f, mv, model, LAYOUT_FILL_X);
			f = row(right);
			label(f, "MA&C-Adresse:", 90);
			FXTextField* a = field(f, mac, 20);
			label(f, "(leer: neue Adresse)");
			FXCheckButton* fw = new FXCheckButton(right, "&Firewall von Proxmox für diese Karte verwenden");
			fw->setCheck(n.get("firewall") == "1");
			FXCheckButton* dn = new FXCheckButton(right, "Netzwerkkabel &abgezogen");
			dn->setCheck(n.get("link_down") == "1");
			button(right, "&Entfernen", [=] { remove(key); }, LAYOUT_RIGHT);
			take = [=] {
				const int id = atoi(vid->getText().text());
				if (vl->getCheck() && (id < 1 || id > 4094)) return fail("Die VLAN-ID muss zwischen 1 und 4094 liegen.");
				std::string x = trimmed(a->getText());
				for (char& c : x) c = c == '-' ? ':' : (char)toupper(c);
				unsigned q[6]; char z;
				if (!x.empty() && (x.size() != 17 || sscanf(x.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x%c", q, q+1, q+2, q+3, q+4, q+5, &z) != 6 || (q[0] & 1))) return fail("Geben Sie eine gültige MAC-Adresse ein, zum Beispiel BC:24:11:12:34:56.");
				Prop r(n);
				const std::string t = mv[m->getCurrentItem()].first;
				if (t != mod0 || x != mac0) {
					for (const char* c : M) r.set(c, "");
					r.set("", ""); r.set("model", ""); r.set("macaddr", "");
					r.parts.insert(r.parts.begin(), x.empty() ? std::make_pair(std::string(), t) : std::make_pair(t, x));
				}
				r.set("bridge", bl[b->getCurrentItem()].first);
				r.set("tag", vl->getCheck() ? std::to_string(id) : "");
				if (fw->getCheck() != (n.get("firewall") == "1")) r.set("firewall", fw->getCheck() ? "1" : "");
				if (dn->getCheck() != (n.get("link_down") == "1")) r.set("link_down", dn->getCheck() ? "1" : "");
				now[key] = r.str();
				return true;
			};
			break;
		}
		case SERIAL:
			wrapped(right, val(now, key) == "socket" ? "Über den COM-Anschluss erreichen Sie die serielle Konsole des Gastbetriebssystems.\nAuf dem Knoten verbindet dieser Befehl:" : "Dieser COM-Anschluss gehört zu einem Gerät des Knotens.");
			if (val(now, key) == "socket") { FXTextField* f = field(right, "qm terminal " + vm.id.substr(vm.id.find('/') + 1) + " -iface " + key); f->setEditable(FALSE); }
			button(right, "&Entfernen", [=] { remove(key); }, LAYOUT_RIGHT);
			break;
		case UNUSED:
			wrapped(right, fx("Die virtuelle Festplatte " + val(now, key) + "\nist nicht angeschlossen."));
			button(right, "&Anschließen", [=] { const std::string n = hv::freeKey(now, "scsi"); if (n.empty()) return; now[n] = val(now, key); now.erase(key); later(DISK, n); }, LAYOUT_RIGHT);
			button(right, "Endgültig &löschen", [=] { remove(key); }, LAYOUT_RIGHT);
			break;
		case OTHERS:
			wrapped(right, fx("Dieses Gerät wurde in Proxmox eingerichtet:\n\n" + val(now, key)));
			if (!is(key, "tpmstate")) button(right, "&Entfernen", [=] { remove(key); }, LAYOUT_RIGHT);
			break;
		case NAME: {
			text(right, "&Name:");
			FXTextField* n = field(right, val(now, "name"));
			text(right, "N&otizen:");
			FXPacker* f = new FXPacker(right, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
			FXText* o = new FXText(f, NULL, 0, TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
			const std::string d = trimmed(fx(val(now, "description")));
			o->setText(fx(d));
			take = [=] {
				const std::string v = trimmed(n->getText()), t = trimmed(o->getText());
				if (v != val(now, "name")) { if (!fail(checkPveName(v))) return false; now["name"] = v; }
				if (t != d) put(now, "description", t);
				return true;
			};
			break;
		}
		case INTEGRATION: {
			const Prop g(val(now, "agent"));
			FXCheckButton* a = new FXCheckButton(right, "&Gastagent (Herunterfahren, Einfrieren beim Sichern)");
			a->setCheck(g.get("") == "1" || g.get("enabled") == "1");
			wrapped(right, "Im Gast muss dafür das Paket qemu-guest-agent installiert sein.")->setPadLeft(20);
			FXHorizontalFrame* f = row(right);
			label(f, "&Betriebssystem:", 110);
			std::vector<std::pair<std::string, std::string> > v = OS;
			const std::string cur = val(now, "ostype").empty() ? "other" : val(now, "ostype");
			known(v, cur, cur);
			FXListBox* l = choice(f, v, cur, LAYOUT_FILL_X);
			const bool on0 = a->getCheck();
			take = [=] {
				if (a->getCheck() != on0) { Prop q(g); q.set("enabled", ""); q.set("", a->getCheck() ? "1" : "0"); now["agent"] = q.str(); }
				if (v[l->getCurrentItem()].first != cur) now["ostype"] = v[l->getCurrentItem()].first;
				return true;
			};
			break;
		}
		case AUTOSTART: {
			wrapped(right, "Welche automatische Startaktion soll ausgeführt werden, wenn der Knoten hochfährt?");
			FXRadioButton* a = new FXRadioButton(right, "&Keine Aktion");
			FXRadioButton* b = new FXRadioButton(right, "Diesen virtuellen Computer immer &automatisch starten");
			(val(now, "onboot") == "1" ? b : a)->setCheck(TRUE);
			radios({ a, b });
			const Prop s(val(now, "startup"));
			auto num = [&](const char* t, const std::string& v, const char* u) { FXHorizontalFrame* f = row(right); label(f, t, 190); FXTextField* x = field(f, v, 6); label(f, u); return x; };
			FXTextField* o = num("&Reihenfolge:", s.get("order").empty() ? s.get("") : s.get("order"), "(kleine Zahl zuerst, leer: egal)");
			FXTextField* u = num("&Wartezeit danach:", s.get("up"), "Sekunden");
			FXTextField* d = num("&Zeit zum Herunterfahren:", s.get("down"), "Sekunden (leer: 180)");
			wrapped(right, "Beim Herunterfahren des Knotens fährt Proxmox die virtuellen Computer in umgekehrter\nReihenfolge herunter. Reagiert einer nicht rechtzeitig, wird er ausgeschaltet.");
			take = [=] {
				Prop q;
				for (auto& x : { std::make_pair("order", o), std::make_pair("up", u), std::make_pair("down", d) }) {
					const std::string t = trimmed(x.second->getText());
					if (t.find_first_not_of("0123456789") != std::string::npos) return fail("Geben Sie für Reihenfolge und Zeiten ganze Zahlen ein.");
					q.set(x.first, t);
				}
				Prop was(s);
				if (!was.get("").empty()) { was.set("order", was.get("")); was.set("", ""); }
				if (q.get("order") != was.get("order") || q.get("up") != was.get("up") || q.get("down") != was.get("down")) put(now, "startup", q.str());
				if (b->getCheck() != (val(now, "onboot") == "1")) put(now, "onboot", b->getCheck() ? "1" : "");
				return true;
			};
			break;
		}
		case DISPLAY: {
			const Prop g(val(now, "vga"));
			const std::string cur = g.get("").empty() ? g.get("type") : g.get("");
			std::vector<std::pair<std::string, std::string> > v = { { "", "Vorgabe (Standard-VGA)" }, { "virtio", "VirtIO-GPU" }, { "qxl", "QXL (für SPICE)" }, { "vmware", "VMware" }, { "cirrus", "Cirrus (sehr alte Systeme)" }, { "serial0", "Serielle Konsole statt Bild" }, { "none", "Keine Anzeige" } };
			known(v, cur, cur);
			FXHorizontalFrame* f = row(right);
			label(f, "&Grafikkarte:", 90);
			FXListBox* l = choice(f, v, cur, LAYOUT_FILL_X);
			wrapped(right, "Das Verbindungsfenster zeigt das Bild über die VNC-Konsole von Proxmox. Mit der\nseriellen Konsole oder ohne Anzeige bleibt es leer.");
			take = [=] {
				const std::string t = v[l->getCurrentItem()].first;
				if (t == cur) return true;
				if (t == "serial0" && !now.count("serial0")) now["serial0"] = "socket";
				Prop q(g);
				q.set("type", ""); q.set("", t);
				put(now, "vga", q.str());
				return true;
			};
			break;
		}
		}
	}
	// Neu anlegen oder eine nehmen, die schon bei einem anderen Computer hängt
	void sharedPage() {
		const auto uses = std::make_shared<std::vector<hv::SharedUse> >();
		std::vector<hv::Vm> all;
		auto owner = [&](const hv::SharedUse& u) { for (auto& v : all) if (v.id == u.node + "/" + u.number) return v.name; return "Nummer " + u.number; };
		std::string e;
		if (!work(this, "Die gemeinsamen Festplatten werden gesucht...", [&] { std::string x; p.list(all, x); return p.sharedDisks(*uses, e); })) fail("Die gemeinsamen Festplatten konnten nicht gelesen werden.\n\n" + e);
		std::set<std::string> seen;
		for (auto& x : now) if (hv::isDisk(x.first)) seen.insert(Prop(x.second).get(""));      // hat er schon
		uses->erase(std::remove_if(uses->begin(), uses->end(), [&](const hv::SharedUse& u) { return !seen.insert(Prop(u.prop).get("")).second; }), uses->end());
		wrapped(right, "Eine gemeinsame Festplatte benutzen mehrere virtuelle Computer zugleich, für Cluster. Darauf\ngehört ein Clusterdateisystem wie OCFS2, nie NTFS oder ext4.");
		FXRadioButton* a = new FXRadioButton(right, "&Neue Festplatte anlegen");
		FXRadioButton* b = new FXRadioButton(right, "&Vorhandene gemeinsame Festplatte mitbenutzen:");
		mmc::List* l = listBox(right, 110, { { "Festplatte", 230 }, { "Größe", 60 }, { "Hängt schon an", 130 } });
		for (auto& u : *uses) { const Prop d(u.prop); l->appendItem(fx(d.get("") + "\t" + d.get("size") + "\t" + owner(u) + " (" + u.node + ")"), NULL, ic(resico_hv_disk)); }
		if (uses->empty()) wrapped(right, "Andere Computer haben keine weitere gemeinsame Festplatte. Um eine vorhandene Platte\ndieses Computers zu teilen, klicken Sie links auf die Platte und setzen dort den Haken.");
		else l->selectRow(0);
		(uses->empty() ? a : b)->setCheck(TRUE);
		auto sync = [=] { setOn(l, b->getCheck()); };
		radios({ a, b }, sync);
		if (uses->empty()) setOn(b, false);
		sync();
		button(right, "&Hinzufügen", [=] {
			const std::string n = hv::freeKey(now, "scsi");
			if (n.empty()) { fail("Am Anschluss SCSI ist kein Platz mehr frei."); return; }
			if (a->getCheck()) {
				if (stores.empty()) { fail("Auf diesem Knoten gibt es keinen Speicher für virtuelle Festplatten."); return; }
				now[n] = newDisk(stores[0], 32, true);
				now = hv::sharePve(now, n, Prop(now[n]).get(""), hv::SHARED + hv::randomPassword().substr(0, 8));
				later(DISK, n);
				return;
			}
			const int i = l->currentRow();
			if (i < 0 || i >= (int)uses->size()) { fail("Wählen Sie eine Festplatte aus."); return; }
			const hv::SharedUse& u = (*uses)[i];
			const Prop d(u.prop);
			const std::string vol = d.get(""), st = vol.substr(0, vol.find(':'));
			bool everywhere = vol[0] == '/';
			for (auto& s : stores) everywhere = everywhere || (s.id == st && s.shared);
			if (u.node != vm.node && !everywhere) { fail("Die Festplatte liegt auf dem Speicher \"" + st + "\" des Knotens " + u.node + ". Dieser Computer läuft auf " + vm.node + " und erreicht sie nicht.\n\nVerschieben Sie die Festplatte oder den Computer mit \"Im Cluster verschieben...\"."); return; }
			now[n] = "iothread=1" + (d.get("size").empty() ? std::string() : ",size=" + d.get("size"));
			now = hv::sharePve(now, n, vol, d.get("serial"));
			later(DISK, n);
		}, LAYOUT_RIGHT);
	}
	static std::string newDisk(const hv::Storage& s, long size, bool raw = false) { return s.id + ":" + std::to_string(size) + (onFiles(s.type) ? raw ? ",format=raw" : ",format=qcow2" : "") + ",iothread=1"; }

	void convert(const std::string& key, const std::string& to) {
		if (take && !take()) return;
		if (now != old || !grow.empty()) { ice2kui::information(this, MBOX_OK, TITLE, "Es gibt noch nicht übernommene Änderungen. Klicken Sie zuerst auf \"Übernehmen\"."); return; }
		if (ice2kui::question(this, MBOX_YES_NO, TITLE, "%s", ("Die Festplatte " + key + " wird in das Format " + to + " umgewandelt. Der Inhalt bleibt erhalten.\n\nProxmox legt dafür zuerst eine vollständige Kopie an; solange braucht der Speicher Platz für\nbeide. Das geht auch, während der virtuelle Computer läuft.\n\nMöchten Sie fortfahren?").c_str()) != MBOX_CLICKED_YES) return;
		std::string e, x;
		const bool ok = work(this, "Die Festplatte wird umgewandelt...", [&] { return p.convert(vm, key, to, e); });
		Conf c;
		if (p.conf(vm, c, x)) { old = now = c; saved = true; }
		rebuild();
		if (!ok) fail("Die Festplatte konnte nicht umgewandelt werden.\n\n" + e);
	}

	void diskPage(const std::string& key) {
		const Prop d(val(now, key));
		const std::string vol = d.get("");
		const size_t c = vol.find(':');
		// "speicher:32" legt eine neue Festplatte mit 32 GB an
		const bool fresh = !old.count(key) && c != std::string::npos && vol.find_first_not_of("0123456789", c + 1) == std::string::npos;
		if (fresh) {
			wrapped(right, "Diese Festplatte wird beim Übernehmen neu angelegt.");
			FXHorizontalFrame* f = row(right);
			label(f, "&Speicher:", 90);
			const auto v = pairs(stores);
			FXListBox* l = choice(f, v, vol.substr(0, c), LAYOUT_FILL_X);
			f = row(right);
			label(f, "&Größe:", 90);
			FXTextField* g = field(f, vol.substr(c + 1), 8);
			label(f, "GB");
			f = row(right);
			label(f, "&Anschluss:", 90);
			const std::string bus = key.substr(0, key.find_first_of("0123456789"));
			const std::vector<std::pair<std::string, std::string> > bv = { { "scsi", "SCSI (schnell, braucht Treiber unter Windows)" }, { "virtio", "VirtIO Block" }, { "sata", "SATA" }, { "ide", "IDE (alte Systeme)" } };
			FXListBox* b = choice(f, bv, bus, LAYOUT_FILL_X);
			f = row(right);
			label(f, "&Format:", 90);
			FXListBox* fm = choice(f, {}, "", LAYOUT_FILL_X);
			FXCheckButton* sh = new FXCheckButton(right, "Von &mehreren virtuellen Computern benutzen (gemeinsame Festplatte)");
			sh->setCheck(shared(d));
			FXLabel* why = wrapped(right, " \n \n ");
			const std::shared_ptr<int> files(new int(-1));
			auto formats = [=] {
				const int is = onFiles(stores[l->getCurrentItem()].type);
				if (is != *files) {
					fillFormats(fm, is);
					if (*files < 0 && is && d.get("format") == "raw") fm->setCurrentItem(1);
					*files = is;
				}
				if (sh->getCheck()) { b->setCurrentItem(0); if (is) fm->setCurrentItem(1); }
				setOn(fm, is && !sh->getCheck());
				setOn(b, !sh->getCheck());
				const hv::Storage& s = stores[l->getCurrentItem()];
				why->setText(!sh->getCheck() ? FXString(" \n \n ") : fx("Weitere Computer bekommen sie später in ihren Einstellungen unter \"Hardware hinzufügen\".\n" + std::string(s.shared ? "\"" + s.id + "\" erreichen alle Knoten des Clusters, auf denen der Speicher eingerichtet ist." : "\"" + s.id + "\" gibt es nur auf " + vm.node + ". Alle beteiligten Computer müssen dort laufen.") + "\nDarauf gehört ein Clusterdateisystem wie OCFS2, nie NTFS oder ext4."));
			};
			l->setTarget(on(formats, SEL_COMMAND));
			sh->setTarget(on(formats, SEL_COMMAND));
			formats();
			button(right, "&Entfernen", [=] { remove(key); }, LAYOUT_RIGHT);
			take = [=] {
				const long n = atol(g->getText().text());
				if (n < 1 || n > 131072) return fail("Die Größe muss zwischen 1 und 131072 GB liegen.");
				const std::string t = bv[b->getCurrentItem()].first;
				std::string x = newDisk(stores[l->getCurrentItem()], n, fm->getCurrentItem() == 1), k = key;
				if (t != "scsi" && t != "virtio") x.erase(x.find(",iothread=1"));
				if (t != bus) { k = hv::freeKey(now, t); if (k.empty()) return fail("An diesem Anschluss ist kein Platz mehr frei."); }
				if (shared(d)) now = hv::unsharePve(now, key);
				if (k != key) now.erase(key);
				now[k] = x;
				if (sh->getCheck()) now = hv::sharePve(now, k, Prop(x).get(""), shared(d) ? d.get("serial") : hv::SHARED + hv::randomPassword().substr(0, 8));
				return true;
			};
			return;
		}
		wrapped(right, fx("Virtuelle Festplatte: " + vol + "\nGröße: " + (d.get("size").empty() ? "unbekannt" : d.get("size"))));
		const long have = (long)(hv::pveSize(d.get("size")) / 1073741824.0 + 0.999);
		FXHorizontalFrame* f = row(right);
		label(f, "&Größe:", 110);
		FXTextField* g = field(f, std::to_string(grow.count(key) ? grow[key] : have), 8);
		label(f, off ? "GB (kleiner: vorher die Partition im Gast verkleinern)" : "GB (verkleinern nur, wenn ausgeschaltet)");
		FXCheckButton* ds = new FXCheckButton(right, "&Freien Platz an den Speicher zurückgeben (Discard)");
		ds->setCheck(d.get("discard") == "on");
		FXCheckButton* sd = new FXCheckButton(right, "Dem Gast als &SSD melden");
		sd->setCheck(d.get("ssd") == "1");
		if (is(key, "virtio")) setOn(sd, false);
		FXCheckButton* bk = new FXCheckButton(right, "Bei Sicherungen &einschließen");
		bk->setCheck(d.get("backup") != "0");
		const std::string format = vol.size() > 6 && vol.compare(vol.size() - 6, 6, ".qcow2") == 0 ? "qcow2" : vol.size() > 4 && vol.compare(vol.size() - 4, 4, ".raw") == 0 ? "raw" : "";
		const bool boots = (";" + Prop(val(now, "boot")).get("order") + ";").find(";" + key + ";") != std::string::npos || val(now, "bootdisk") == key;
		const char* no = format == "qcow2" ? "erst im Format raw" : !is(key, "scsi") ? "nur am Anschluss SCSI" : boots && !shared(d) ? "nicht die Startfestplatte" : NULL;
		FXCheckButton* sh = new FXCheckButton(right, "Von &mehreren virtuellen Computern benutzen (gemeinsame Festplatte)" + FXString(no ? fx(std::string(" - ") + no) : ""));
		sh->setCheck(shared(d));
		if (no) setOn(sh, false);
		if (!format.empty()) {
			const std::string to = format == "raw" ? "qcow2" : "raw";
			FXHorizontalFrame* q = row(right);
			label(q, "Format: " + fx(format) + (format == "raw" ? "  (schnell, ohne Snapshots)" : "  (wächst mit dem Inhalt, kann Snapshots)"));
			FXButton* cv = button(q, ("In " + to + " &umwandeln...").c_str(), [=] { convert(key, to); }, LAYOUT_RIGHT);
			if (shared(d)) setOn(cv, false);
		}
		if (shared(d)) wrapped(right, "Mehrere virtuelle Computer benutzen diese Festplatte zugleich. Darauf gehört ein\nClusterdateisystem wie OCFS2, nie NTFS oder ext4. Sichern Sie die Dateien darin vom\nGast aus. \"Trennen\" entfernt sie nur hier, der Inhalt bleibt erhalten.");
		else wrapped(right, "\"Trennen\" nimmt die Festplatte aus dem virtuellen Computer. Ihr Inhalt bleibt erhalten;\nsie steht danach unter \"Nicht angeschlossen\".");
		button(right, "&Trennen", [=] { remove(key); }, LAYOUT_RIGHT);
		take = [=] {
			const long n = atol(g->getText().text());
			if (n < 1 || n > 131072) return fail("Die Größe muss zwischen 1 und 131072 GB liegen.");
			if (n < have && !off) return fail("Zum Verkleinern muss der virtuelle Computer ausgeschaltet sein.\n\nVerkleinern Sie im Gast zuerst die letzte Partition, fahren Sie ihn dann herunter, und öffnen\nSie dieses Fenster noch einmal.");
			if (n != have) grow[key] = n; else grow.erase(key);
			Prop q(d);
			if (ds->getCheck() != (d.get("discard") == "on")) q.set("discard", ds->getCheck() ? "on" : "");
			if (sd->getCheck() != (d.get("ssd") == "1")) q.set("ssd", sd->getCheck() ? "1" : "");
			if (bk->getCheck() != (d.get("backup") != "0")) q.set("backup", bk->getCheck() ? "" : "0");
			now[key] = q.str();
			if (sh->getCheck() && !shared(d)) now = hv::sharePve(now, key, vol, hv::SHARED + hv::randomPassword().substr(0, 8));
			if (!sh->getCheck() && shared(d)) now = hv::unsharePve(now, key);
			return true;
		};
	}
};
}

bool pveSettings(FXWindow* owner, Host& h, const hv::Vm& vm) {
	hv::Proxmox* p = dynamic_cast<hv::Proxmox*>(h.backend);
	if (!p) return false;
	std::string e;
	PveSettings s(owner, h, *p, vm);
	if (!work(owner, "Die Einstellungen werden gelesen...", [&] { return s.load(e); })) { fail(owner, "Die Einstellungen konnten nicht gelesen werden.", e); return false; }
	s.execute(PLACEMENT_OWNER);
	return s.saved;
}

// Aus dem Verbindungsfenster: DVD einlegen bzw. auswerfen
void pveDvd(FXWindow* owner, Host& h, const hv::Vm& vm, bool eject) {
	hv::Proxmox* p = dynamic_cast<hv::Proxmox*>(h.backend);
	Conf c;
	std::string e, key;
	std::vector<std::string> isos;
	if (!work(owner, "Die Abbilder werden ermittelt...", [&] { return p->conf(vm, c, e) && (eject || p->isos(vm.node, isos, e)); })) { fail(owner, "Die Einstellungen konnten nicht gelesen werden.", e); return; }
	for (auto& x : c) if (key.empty() && hv::isDisk(x.first) && Prop(x.second).get("media") == "cdrom") key = x.first;
	if (key.empty()) { ice2kui::error(owner, MBOX_OK, TITLE, "Der virtuelle Computer hat kein DVD-Laufwerk."); return; }
	std::string want = "none";
	if (!eject) {
		if (isos.empty()) { ice2kui::information(owner, MBOX_OK, TITLE, "In den Speichern von %s liegen keine ISO-Abbilder.", vm.node.c_str()); return; }
		std::vector<std::pair<std::string, std::string> > v;
		for (auto& i : isos) v.emplace_back(i, i);
		Dlg d(owner, "DVD einlegen");
		d.okCancel([] { return true; });
		text(&d, "&Abbild aus den Speichern des Knotens:");
		FXListBox* l = choice(&d, v, "", LAYOUT_FILL_X);
		d.focus(l);
		if (!d.execute(PLACEMENT_OWNER)) return;
		want = v[l->getCurrentItem()].first;
	}
	Conf n = c;
	Prop q(c[key]);
	q.set("", want); q.set("size", "");
	n[key] = q.str();
	std::vector<std::string> wait;
	if (!work(owner, "Das Medium wird gewechselt...", [&] { return p->apply(vm, c, n, wait, e); })) fail(owner, "Das Medium konnte nicht gewechselt werden.", e);
}

// ---------------------------------------------------------------------
// Assistent für neue virtuelle Computer
// ---------------------------------------------------------------------
bool pveNewVm(FXWindow* owner, Host& h, std::string& id) {
	hv::Proxmox* p = dynamic_cast<hv::Proxmox*>(h.backend);
	if (!p) return false;
	std::vector<std::string> nodes, bridges, isos;
	std::vector<hv::Storage> stores;
	std::string e, loaded;
	long mem0 = 0;
	int cpu0 = 0;
	if (!work(owner, "Die Knoten werden ermittelt...", [&] { return p->nodes(nodes, e); }) || nodes.empty()) { fail(owner, "Es kann kein virtueller Computer angelegt werden.", e.empty() ? "Es ist kein Knoten erreichbar." : e); return false; }

	Wizard08 w(owner, "Assistent für neue virtuelle Computer", icon(owner->getApp(), resico_hv_head));
	w.onlyAtEnd = true;
	FXVerticalFrame* g = w.page("Name und Knoten angeben");
	wrapped(g, "Wählen Sie einen Namen für den virtuellen Computer und den Knoten, auf dem er\nlaufen soll. Proxmox erlaubt im Namen Buchstaben, Ziffern, Bindestrich und Punkt.");
	FXHorizontalFrame* r = row(g);
	label(r, "&Name:", 110);
	FXTextField* name = field(r, "neuer-computer");
	r = row(g);
	label(r, "&Knoten:", 110);
	std::vector<std::pair<std::string, std::string> > nv;
	for (auto& n : nodes) nv.emplace_back(n, n);
	FXListBox* node = choice(r, nv, "", LAYOUT_FILL_X);
	r = row(g);
	label(r, "&Betriebssystem:", 110);
	FXListBox* os = choice(r, OS, "l26", LAYOUT_FILL_X);
	auto win = [&] { return OS[os->getCurrentItem()].first[0] == 'w'; };
	FXListBox *net, *store, *iso;
	FXCheckButton *uefi, *secure, *tpm, *drv, *dyn;
	std::vector<std::pair<std::string, std::string> > iv, bv, sv;
	auto refill = [&](FXListBox* l, const std::vector<std::pair<std::string, std::string> >& v) { l->clearItems(); for (auto& x : v) l->appendItem(fx(x.second)); l->setNumVisible(std::max(1, std::min(10, l->getNumItems()))); };
	std::string lastOs;
	w.leave([&] {
		if (!w.fail(checkPveName(trimmed(name->getText())))) return false;
		const std::string n = nodes[node->getCurrentItem()];
		if (loaded != n) {
			if (!work(&w, "Der Knoten wird abgefragt...", [&] { return p->storages(n, stores, e) && p->bridges(n, bridges, e) && p->isos(n, isos, e) && p->hostInfo(n, mem0, cpu0, e); })) return w.fail("Der Knoten " + n + " konnte nicht abgefragt werden.\n\n" + e);
			loaded = n;
			bv = { { "", "Nicht verbunden" } }; sv = pairs(stores); iv.clear();
			for (auto& b : bridges) bv.emplace_back(b, b);
			for (auto& i : isos) iv.emplace_back(i, i);
			refill(net, bv); refill(store, sv); refill(iso, iv);
			if (bv.size() > 1) net->setCurrentItem(1);
		}
		const std::string o = OS[os->getCurrentItem()].first;
		if (o != lastOs) {	// passende Vorgaben, danach frei änderbar
			lastOs = o;
			uefi->setCheck(o == "win11" || o == "win10"); secure->setCheck(o == "win11"); tpm->setCheck(o == "win11"); drv->setCheck(win());
		}
		return true;
	}, name);

	g = w.page("Generation angeben");
	uefi = new FXCheckButton(g, "&UEFI statt BIOS verwenden (Generation 2)");
	secure = new FXCheckButton(g, "&Schlüssel für den sicheren Start eintragen (Secure Boot)", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_FIX_X, 24);
	tpm = new FXCheckButton(g, "&Trusted Platform Module (TPM 2.0) hinzufügen");
	wrapped(g, "Windows 11 verlangt alle drei. Für Linux und ältere Windows-Versionen genügt das BIOS.");
	drv = new FXCheckButton(g, "Geräte wählen, die &ohne virtio-Treiber funktionieren (SATA, Intel-Netzwerkkarte)");
	wrapped(g, "Für die Installation von Windows ohne die CD \"virtio-win\". Linux braucht das nicht.");
	auto two = [&] { setOn(secure, uefi->getCheck()); };
	uefi->setTarget(w.on(two));
	w.entering(two);
	w.leave([&] { return true; });

	g = w.page("Speicher und Prozessoren zuweisen");
	r = row(g);
	label(r, "&Arbeitsspeicher:", 110);
	FXTextField* mem = field(r, "2048", 8);
	label(r, "MB");
	dyn = new FXCheckButton(g, "&Dynamischen Arbeitsspeicher verwenden (mindestens die Hälfte)");
	r = row(g);
	label(r, "&Prozessoren:", 110);
	FXSpinner* cpu = new FXSpinner(r, 4, NULL, 0, FIELD | SPIN_NORMAL | LAYOUT_CENTER_Y);
	cpu->setRange(1, 256);
	cpu->setValue(2);
	FXLabel* has = wrapped(g, " ");
	w.entering([&] { has->setText("Der Knoten hat " + fx(std::to_string(mem0)) + " MB Arbeitsspeicher und " + fx(std::to_string(cpu0)) + " logische Prozessoren."); });
	w.leave([&] {
		const long m = atol(mem->getText().text());
		if (m < 32) return w.fail("Geben Sie mindestens 32 MB Arbeitsspeicher an.");
		if (mem0 && m > mem0) return w.fail("So viel Arbeitsspeicher hat der Knoten nicht.");
		if (cpu0 && cpu->getValue() > cpu0) return w.fail("So viele Prozessoren hat der Knoten nicht.");
		return true;
	}, mem);

	g = w.page("Netzwerk konfigurieren");
	wrapped(g, "Wählen Sie die Bridge des Knotens, an die die Netzwerkkarte angeschlossen wird.");
	r = row(g);
	label(r, "&Verbindung:", 110);
	net = choice(r, {}, "", LAYOUT_FILL_X);
	r = row(g);
	label(r, "V&LAN-ID:", 110);
	FXTextField* vlan = field(r, "", 6);
	label(r, "(leer: keine)");
	w.leave([&] { const std::string t = trimmed(vlan->getText()); const int v = atoi(t.c_str()); return t.empty() || (v >= 1 && v <= 4094) || w.fail("Die VLAN-ID muss zwischen 1 und 4094 liegen."); }, net);

	g = w.page("Virtuelle Festplatte erstellen");
	FXRadioButton* make = new FXRadioButton(g, "Virtuelle Festplatte &erstellen");
	make->setCheck(TRUE);
	FXVerticalFrame* f1 = new FXVerticalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0, 0,6);
	r = row(f1);
	label(r, "&Speicher:", 80);
	store = choice(r, {}, "", LAYOUT_FILL_X);
	r = row(f1);
	label(r, "&Größe:", 80);
	FXTextField* size = field(r, "32", 8);
	label(r, "GB");
	r = row(f1);
	label(r, "&Format:", 80);
	FXListBox* fmt1 = choice(r, {}, "", LAYOUT_FILL_X);
	int filesNow = -1;
	FXRadioButton* later = new FXRadioButton(g, "Virtuelle Festplatte &später anfügen");
	auto diskOn = [&] { setOn(f1, make->getCheck() || uefi->getCheck() || tpm->getCheck()); setOn(size, make->getCheck());
		const bool is = !stores.empty() && onFiles(stores[store->getCurrentItem()].type);
		if (is != filesNow) fillFormats(fmt1, (filesNow = is) != 0);
		setOn(fmt1, make->getCheck() && is); };
	store->setTarget(w.on(diskOn));
	store->setSelector(0);
	w.radios({ make, later }, diskOn);
	w.entering(diskOn);
	w.leave([&] {
		const long n = atol(size->getText().text());
		if ((make->getCheck() || uefi->getCheck() || tpm->getCheck()) && stores.empty()) return w.fail("Auf diesem Knoten gibt es keinen Speicher für virtuelle Festplatten.");
		return !make->getCheck() || (n >= 1 && n <= 131072) || w.fail("Die Größe muss zwischen 1 und 131072 GB liegen.");
	});

	g = w.page("Installationsoptionen");
	FXRadioButton* ilater = new FXRadioButton(g, "Betriebssystem zu einem späteren Zeitpunkt &installieren");
	ilater->setCheck(TRUE);
	FXRadioButton* iiso = new FXRadioButton(g, "Betriebssystem von einem &Abbild (ISO) installieren:");
	iso = choice(g, {}, "", LAYOUT_FILL_X);
	FXRadioButton* inet = new FXRadioButton(g, "Betriebssystem von einem &Netzwerkinstallationsserver installieren (PXE)");
	auto isoOn = [&] { setOn(iso, iiso->getCheck()); };
	w.radios({ ilater, iiso, inet }, isoOn);
	FXLabel* noIso = wrapped(g, " \n ");
	w.entering([&] { isoOn(); if (iv.empty()) { setOn(iiso, false); noIso->setText("In den Speichern des Knotens liegen keine Abbilder. Hochladen lassen sie sich in der\nOberfläche von Proxmox (Speicher, \"ISO Images\")."); } else { setOn(iiso, true); noIso->setText(" \n "); } });
	w.leave([&] { return !inet->getCheck() || !bv[net->getCurrentItem()].first.empty() || w.fail("Für die Installation über das Netzwerk muss die Netzwerkkarte verbunden sein."); });

	auto build = [&] {
		Conf c;
		const bool plain = drv->getCheck();
		const hv::Storage s = stores.empty() ? hv::Storage() : stores[store->getCurrentItem()];
		const std::string fmt = onFiles(s.type) ? ",format=qcow2" : "", dfmt = onFiles(s.type) && fmt1->getCurrentItem() == 1 ? ",format=raw" : fmt;
		c["name"] = trimmed(name->getText());
		c["ostype"] = OS[os->getCurrentItem()].first;
		c["memory"] = trimmed(mem->getText());
		if (dyn->getCheck()) c["balloon"] = std::to_string(std::max(16L, atol(mem->getText().text()) / 2));
		c["cores"] = std::to_string(cpu->getValue());
		c["cpu"] = "x86-64-v2-AES";
		c["scsihw"] = "virtio-scsi-single";
		c["agent"] = "1";
		if (uefi->getCheck()) { c["bios"] = "ovmf"; c["machine"] = "q35"; c["efidisk0"] = s.id + ":1,efitype=4m" + (secure->getCheck() ? ",pre-enrolled-keys=1" : ",pre-enrolled-keys=0") + fmt; }
		if (tpm->getCheck()) { c["machine"] = "q35"; c["tpmstate0"] = s.id + ":1,version=v2.0"; }
		const std::string disk = plain ? "sata0" : "scsi0";
		if (make->getCheck()) c[disk] = s.id + ":" + std::to_string(atol(size->getText().text())) + dfmt + (plain ? "" : ",iothread=1");
		c["ide2"] = (iiso->getCheck() && !iv.empty() ? iv[iso->getCurrentItem()].first : "none") + ",media=cdrom";
		c["net0"] = std::string(plain ? "e1000" : "virtio");
		if (!bv[net->getCurrentItem()].first.empty()) c["net0"] += ",bridge=" + bv[net->getCurrentItem()].first;
		if (!trimmed(vlan->getText()).empty()) c["net0"] += ",tag=" + trimmed(vlan->getText());
		const std::string d = make->getCheck() ? disk + ";" : "";
		c["boot"] = "order=" + (inet->getCheck() ? "net0;" + d + "ide2" : d + "ide2;net0");
		return c;
	};
	g = w.page("Fertigstellen des Assistenten");
	wrapped(g, "Der Assistent legt den folgenden virtuellen Computer an.");
	mmc::List* sum = summary(g);
	FXCheckButton* start = new FXCheckButton(g, "Virtuellen Computer nach dem Fertigstellen des &Vorgangs starten");
	w.entering([&] {
		const Conf c = build();
		sum->clearItems();
		auto line = [&](const char* k, const std::string& v) { sum->appendItem(fx(std::string(k) + "\t" + v)); };
		line("Name", c.at("name"));
		line("Knoten", nodes[node->getCurrentItem()]);
		line("Generation", uefi->getCheck() ? secure->getCheck() ? "2 (UEFI, sicherer Start)" : "2 (UEFI)" : "1");
		line("Arbeitsspeicher", c.at("memory") + (dyn->getCheck() ? " MB, dynamisch" : " MB"));
		line("Prozessoren", c.at("cores"));
		line("Netzwerk", bv[net->getCurrentItem()].second + (trimmed(vlan->getText()).empty() ? "" : ", VLAN " + trimmed(vlan->getText())));
		line("Festplatte", make->getCheck() ? stores[store->getCurrentItem()].id + " (" + trimmed(size->getText()) + " GB" + (onFiles(stores[store->getCurrentItem()].type) ? fmt1->getCurrentItem() == 1 ? ", raw" : ", qcow2" : "") + ")" : "Keine");
		line("Betriebssystem", iiso->getCheck() && !iv.empty() ? "Von " + iv[iso->getCurrentItem()].first : inet->getCheck() ? "Vom Netzwerk" : "Wird später installiert");
	});
	std::string made;
	bool boot = false;
	w.finishing([&] {
		const Conf c = build();
		if (!work(&w, "Der virtuelle Computer wird erstellt...", [&] { return p->create(nodes[node->getCurrentItem()], c, made, e); })) { fail(&w, "Der virtuelle Computer konnte nicht erstellt werden.", e); return false; }
		boot = start->getCheck();
		return true;
	});
	if (!w.execute(PLACEMENT_OWNER)) return false;
	id = made;
	if (boot) {
		hv::Vm v;
		v.id = made; v.node = made.substr(0, made.find('/')); v.name = trimmed(name->getText());
		if (!changePower(owner, "Der virtuelle Computer wird gestartet...", p, NULL, v, hv::START, e)) fail(owner, "\"" + v.name + "\" konnte nicht gestartet werden.", e);
	}
	return true;
}
