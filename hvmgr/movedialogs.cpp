// movedialogs.cpp -- Verschieben auf einen anderen Server, Klonen, Replikate
#include "hvdialogs.h"
#include "hvparts.h"
#include "res/foxres.h"
#include "transfer.h"
#include "../common/ui/wizard08.h"

#include <ctime>
#include <mutex>
#include <thread>

static hv::Side side(const Host& h) { hv::Side s; s.backend = h.backend; s.ssh = h.ssh; s.name = h.server; return s; }

// ---------------------------------------------------------------------
// Fortschritt
// ---------------------------------------------------------------------
namespace {
class TransferDlg : public Dlg {
	FXDECLARE(TransferDlg)
	std::thread worker;
	std::mutex m;
	std::string line;
	int percent = -1, move = 0;
	std::atomic<bool> done{ false };
	FXLabel *what, *time_;
	FXProgressBar* bar;
	FXButton* stop;
	const time_t began = ::time(NULL);
	bool copy = false;
protected:
	TransferDlg() : Dlg(NULL, "") {}
public:
	enum { ID_TICK = Dlg::ID_LAST };
	hv::Progress p;
	bool ok = false;
	TransferDlg(FXWindow* owner, const std::string& head, std::function<bool(hv::Progress&)> fn, bool c = false) : Dlg(owner, c ? "Virtuellen Computer klonen" : "Virtuellen Computer verschieben"), copy(c) {
		p.show = [this](const std::string& l, int n) { std::lock_guard<std::mutex> g(m); line = l; percent = n; };
		stop = button(buttons(), "&Abbrechen", [this] { ask(); });
		text(this, fx(head));
		bar = new FXProgressBar(this, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,20);
		bar->setTotal(100);
		what = new FXLabel(this, " ", NULL, JUSTIFY_LEFT | LAYOUT_FIX_WIDTH, 0,0,520,0, 0,0,1,1);
		time_ = text(this, " ");
		text(this, copy ? "Lassen Sie das Programm bis zum Ende geöffnet." : "Die Daten laufen durch dieses Programm. Lassen Sie es bis zum Ende geöffnet.");
		g_busy = true;
		remote::State* at = remote::stateHere();
		worker = std::thread([this, fn, at] { remote::stateHere() = at; ok = fn(p); done = true; });
	}
	virtual ~TransferDlg() { getApp()->removeTimeout(this, ID_TICK); if (worker.joinable()) worker.join(); g_busy = false; }
	void ask() {
		if (p.stop || ice2kui::question(this, MBOX_YES_NO, TITLE, "%s", copy ? "Soll das Klonen abgebrochen werden?\n\nDie unfertige Kopie wird gelöscht. Das Original bleibt unverändert." : "Soll das Verschieben abgebrochen werden?\n\nDer virtuelle Computer bleibt dann, wo er ist.") != MBOX_CLICKED_YES) return;
		p.stop = true;
		stop->disable();
	}
	long onClose(FXObject*, FXSelector, void*) { ask(); return 1; }
	virtual void create() { Dlg::create(); getApp()->addTimeout(this, ID_TICK, 200); }
	long onTick(FXObject*, FXSelector, void*) {
		if (done) { finish(true); return 1; }
		std::string l;
		int n;
		{ std::lock_guard<std::mutex> g(m); l = line; n = percent; }
		what->setText(p.stop ? "Wird abgebrochen..." : fx(l + (n >= 0 ? " " + std::to_string(n) + " %" : "")));
		bar->setProgress(n >= 0 ? n : (move = (move + 2) % 102));
		const long s = (long)(::time(NULL) - began);
		time_->setText(FXStringFormat("Vergangen: %ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60));
		getApp()->addTimeout(this, ID_TICK, 200);
		return 1;
	}
};
FXDEFMAP(TransferDlg) TransferMap[] = { FXMAPFUNC(SEL_TIMEOUT, TransferDlg::ID_TICK, TransferDlg::onTick), FXMAPFUNC(SEL_CLOSE, 0, TransferDlg::onClose), FXMAPFUNC(SEL_COMMAND, FXDialogBox::ID_CANCEL, TransferDlg::onClose) };
FXIMPLEMENT(TransferDlg, Dlg, TransferMap, ARRAYNUMBER(TransferMap))
}

// ---------------------------------------------------------------------
// Assistent: auf einen anderen Server
// ---------------------------------------------------------------------
bool transferVm(FXWindow* owner, Host& h, const std::vector<Host*>& peers, const hv::Vm& vm, Host*& where, std::string& id) {
	if (peers.empty()) { ice2kui::information(owner, MBOX_OK, TITLE, "Es gibt kein Ziel.\n\nVerbinden Sie den Hyper-V-Manager zuerst auch mit dem Zielserver: Klicken Sie links mit der rechten\nMaustaste auf \"Hyper-V-Manager\" und dann auf \"Verbindung mit dem Server herstellen\"."); return false; }
	hv::Side from = side(h);
	hv::Config c;
	std::vector<hv::SourceDisk> disks;
	std::vector<std::string> warn;
	std::string e;
	if (!work(owner, "Der virtuelle Computer wird untersucht...", [&] { return hv::readMachine(from, vm, c, disks, warn, e); })) { fail(owner, "Der virtuelle Computer kann nicht verschoben werden.", e); return false; }
	double size = 0;
	for (auto& d : disks) size += d.size;
	const bool runs = vm.phase == hv::RUNNING;

	Wizard08 w(owner, "Assistent zum Verschieben von \"" + fx(vm.name) + "\"", icon(owner->getApp(), resico_hv_head), 720, 420);
	w.onlyAtEnd = true;
	hv::Transfer t;
	t.vm = vm;
	std::vector<hv::Storage> stores;
	std::vector<hv::Network> nets;
	std::vector<hv::Interface> ifs;
	std::vector<std::string> bridges;
	std::vector<std::pair<std::string, std::string> > nv;      // Netzwerk, Bridge
	Host* to = NULL;
	Host* loaded = NULL;

	FXVerticalFrame* p = w.page("Zielserver angeben");
	wrapped(p, "Wählen Sie den Server aus, auf den der virtuelle Computer verschoben werden soll.\nAngeboten werden alle, mit denen der Hyper-V-Manager verbunden ist.");
	mmc::List* list = listBox(p, 130, { { "Server", 180 }, { "Virtualisierung", 200 } });
	for (Host* x : peers) list->appendItem(fx(x->server + "\t" + x->backend->product()), icon(w.getApp(), resico_hv_server), icon(w.getApp(), resico_hv_server));
	list->selectRow(0);
	FXHorizontalFrame* r = row(p);
	label(r, "&Name am Ziel:", 100);
	FXTextField* name = field(r, vm.name);
	wrapped(p, "Zwischen QEMU/KVM und Proxmox wird der virtuelle Computer dafür heruntergefahren, kopiert\nund am Ziel wieder gestartet. Die Dauer hängt von der Größe der Festplatten ab.");

	FXRadioButton *live, *cold;
	FXCheckButton *shared, *remove;
	FXTextField *address, *dir;
	FXListBox *store, *net;
	FXVerticalFrame *fLive, *fDir, *fStore, *fNet;
	FXSwitcher* sw;
	auto virt = [&] { return h.virt && to && to->virt; };
	auto isLive = [&] { return virt() && runs && live->getCheck(); };
	w.leave([&] {
		const int i = list->currentRow();
		if (i < 0) return w.fail("Wählen Sie einen Zielserver aus.");
		to = peers[i];
		t.name = trimmed(name->getText());
		if (!w.fail(hv::checkName(t.name))) return false;
		if (!to->virt) for (unsigned char ch : t.name) if (!(ch < 128 && (isalnum(ch) || ch == '-' || ch == '.'))) return w.fail("Proxmox erlaubt im Namen nur Buchstaben ohne Umlaute, Ziffern, Bindestrich und\nPunkt. Ändern Sie den Namen am Ziel, zum Beispiel in \"server-01\".");
		if (loaded == to) return true;
		hv::Side s = side(*to);
		std::string ip;
		if (!work(&w, "Der Zielserver wird abgefragt...", [&] {
			nets.clear(); ifs.clear(); bridges.clear(); stores.clear();
			if (to->virt) { ip = hv::ownAddress(s); if (!to->virt->networks(nets, e)) return false; to->virt->interfaces(ifs); return true; }
			return hv::ownNode(s, t.node, e) && s.pve()->storages(t.node, stores, e) && s.pve()->bridges(t.node, bridges, e);
		})) return w.fail("Der Zielserver konnte nicht abgefragt werden.\n\n" + e);
		if (!to->virt && stores.empty()) return w.fail("Auf " + to->server + " gibt es keinen Speicher für virtuelle Festplatten.");
		loaded = to;
		net->clearItems(); store->clearItems(); nv.clear();
		auto add = [&](const std::string& s, const std::string& n, const std::string& b) { net->appendItem(fx(s)); nv.emplace_back(n, b); };
		if (virt()) add("Unverändert lassen", "-", "");
		add("Nicht verbunden", "", "");
		const int first = net->getNumItems();
		for (auto& n : nets) add(n.name, n.name, "");
		for (auto& i : ifs) if (i.bridge) add("Bridge " + i.name, "", i.name);
		for (auto& b : bridges) add(b, "", b);
		net->setNumVisible(std::min(10, net->getNumItems()));
		net->setCurrentItem(virt() || first >= net->getNumItems() ? 0 : first);
		for (auto& s : stores) store->appendItem(fx(s.id + "  (" + s.type + ", " + gb(s.free) + " frei)"));
		store->setNumVisible(std::max(1, std::min(10, store->getNumItems())));
		for (size_t i = 0; i < stores.size(); i++) if (stores[i].free > stores[store->getCurrentItem()].free) store->setCurrentItem((FXint)i);
		dir->setText(fx(to->disks));
		address->setText(fx(ip));
		return true;
	});

	p = w.page("Verschiebeoptionen");
	fLive = new FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,3);
	live = new FXRadioButton(fLive, "Im laufenden &Betrieb verschieben (Livemigration)");
	r = row(fLive);
	r->setPadLeft(20);
	label(r, "&Adresse des Zielservers:", 150);
	address = field(r, "", 24);
	shared = new FXCheckButton(fLive, "Die Festplatten liegen auf einem Speicher, den &beide Server benutzen", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_FIX_X, 20);
	wrapped(fLive, "Beide Server brauchen ähnliche Prozessoren und dieselben Netzwerknamen. Die Daten laufen\ndirekt und unverschlüsselt von Server zu Server (TCP 49152 bis 49215).")->setPadLeft(20);
	cold = new FXRadioButton(fLive, "&Herunterfahren, kopieren und am Ziel starten");
	sw = new FXSwitcher(p, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,28, 0,0,0,0);
	fDir = new FXVerticalFrame(sw, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
	r = row(fDir);
	label(r, "&Ordner am Ziel:", 130);
	dir = field(r, "");
	fStore = new FXVerticalFrame(sw, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
	r = row(fStore);
	label(r, "&Speicher am Ziel:", 130);
	store = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	fNet = new FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0);
	r = row(fNet);
	label(r, "&Netzwerk am Ziel:", 130);
	net = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	remove = new FXCheckButton(p, "&Original samt Festplatten löschen, wenn alles geklappt hat");
	auto sync = [&] {
		const bool l = isLive();
		setOn(address, l); setOn(shared, l); setOn(fDir, !l); setOn(fNet, !l);
	};
	w.radios({ live, cold }, sync);
	(runs ? live : cold)->setCheck(TRUE);
	w.entering([&] {
		if (virt() && runs) fLive->show(); else { fLive->hide(); live->setCheck(FALSE); cold->setCheck(TRUE); }
		sw->setCurrent(to->virt ? 0 : 1);
		sync();
		p->recalc();
	});
	w.leave([&] {
		t.live = isLive();
		t.shared = t.live && shared->getCheck();
		t.address = trimmed(address->getText());
		t.removeSource = remove->getCheck();
		if (t.live) {
			if (t.address.empty()) return w.fail("Geben Sie die Adresse ein, unter der " + h.server + " den Zielserver erreicht.");
			if (t.name != vm.name) return w.fail("Im laufenden Betrieb behält der virtuelle Computer seinen Namen. Benennen Sie ihn danach um.");
			t.keepNetwork = true;
			return true;
		}
		const auto n = nv[net->getCurrentItem()];
		t.keepNetwork = n.first == "-";
		t.network = t.keepNetwork ? "" : n.first;
		t.bridge = n.second;
		if (to->virt) { t.place = trimmed(dir->getText()); while (t.place.size() > 1 && t.place.back() == '/') t.place.pop_back(); if (t.place.empty() || t.place[0] != '/') return w.fail("Geben Sie den Ordner am Ziel mit vollständigem Pfad an."); }
		else {
			const hv::Storage& s = stores[store->getCurrentItem()];
			t.place = s.id; t.storageType = s.type;
			if (size > s.free && ice2kui::question(&w, MBOX_YES_NO, TITLE, "Auf %s sind nur %s frei, die Festplatten fassen zusammen %s.\n\nDas reicht nur, wenn sie nicht voll belegt sind. Möchten Sie fortfahren?", s.id.c_str(), gb(s.free).c_str(), gb(size).c_str()) != MBOX_CLICKED_YES) return false;
		}
		return true;
	});

	p = w.page("Zusammenfassung");
	mmc::List* sum = summary(p);
	FXLabel* hints = wrapped(p, " ");
	w.entering([&] {
		sum->clearItems();
		auto line = [&](const char* k, const std::string& v) { sum->appendItem(fx(std::string(k) + "\t" + v)); };
		line("Virtueller Computer", vm.name + (t.name != vm.name ? ", am Ziel " + t.name : ""));
		line("Von", h.server + " (" + h.backend->product() + ")");
		line("Nach", to->server + " (" + to->backend->product() + ")");
		line("Art", t.live ? "Im laufenden Betrieb" : runs ? "Herunterfahren, kopieren, starten" : "Kopieren (ausgeschaltet)");
		line("Festplatten", std::to_string(disks.size()) + ", zusammen " + gb(size) + (t.shared ? ", auf gemeinsamem Speicher" : ""));
		if (!t.live) { line("Speicherort", t.place); line("Netzwerk", net->getItemText(net->getCurrentItem()).text()); }
		line("Original", t.live && !t.removeSource ? "Festplattendateien bleiben liegen" : t.removeSource ? "Wird gelöscht" : "Bleibt ausgeschaltet erhalten");
		std::string x;
		if (!t.live) for (auto& s : warn) x += (x.empty() ? "Zu beachten:\n- " : "\n- ") + s;
		// Lange Hinweise umbrechen
		std::string y;
		size_t col = 0;
		for (char ch : x) { if (ch == '\n') col = 0; else if (++col > 78 && ch == ' ') { ch = '\n'; col = 0; } y += ch; }
		hints->setText(y.empty() ? FXString(" ") : fx(y));
		p->recalc();
	});
	if (!w.execute(PLACEMENT_OWNER)) return false;

	hv::Side dst = side(*to);
	std::vector<std::string> notes;
	bool ok;
	{
		TransferDlg d(owner, "\"" + vm.name + "\" wird von " + h.server + " nach " + to->server + " verschoben.", [&](hv::Progress& g) { return hv::transfer(from, dst, t, g, id, notes, e); });
		d.execute(PLACEMENT_OWNER);
		ok = d.ok;
	}
	if (!ok) { fail(owner, "\"" + vm.name + "\" konnte nicht verschoben werden.", e); return false; }
	where = to;
	std::string x;
	for (auto& n : notes) x += "\n- " + n;
	ice2kui::information(owner, MBOX_OK, TITLE, "\"%s\" ist jetzt auf %s.%s%s", t.name.c_str(), to->server.c_str(), t.removeSource || t.live ? "" : "\n\nDas Original ist noch da. Starten Sie es nicht zusammen mit der Kopie: Beide haben dieselbe Netzwerkadresse.", x.empty() ? "" : ("\n\nBitte beachten:" + x).c_str());
	return true;
}

// ---------------------------------------------------------------------
// Klonen: Das Original kennt den Befehl nicht, dort geht es nur über Export und
// Import. Der Dialog ist deshalb frei gestaltet.
// ---------------------------------------------------------------------
bool cloneVm(FXWindow* owner, Host& h, const hv::Vm& vm, const std::vector<hv::Vm>& all, std::string& id) {
	hv::Proxmox* px = dynamic_cast<hv::Proxmox*>(h.backend);
	const bool live = vm.phase == hv::RUNNING || vm.phase == hv::PAUSED;
	std::vector<hv::Storage> stores;
	std::string e, number;
	double size = 0;
	if (px) {
		hv::PveConf c;
		if (!work(owner, "Der virtuelle Computer wird untersucht...", [&] { return px->conf(vm, c, e) && px->storages(vm.node, stores, e) && px->nextId(number, e); })) { fail(owner, "Der virtuelle Computer kann nicht geklont werden.", e); return false; }
		if (live && c.count("tpmstate0")) { fail(owner, "Der virtuelle Computer kann nicht geklont werden.", "Er hat ein TPM. Das kann Proxmox nur kopieren, wenn der Computer ausgeschaltet ist. Fahren Sie ihn zuerst herunter."); return false; }
		for (auto& x : c) if (hv::isDisk(x.first)) { const hv::PveProp d(x.second); if (d.get("media") != "cdrom") size += hv::pveSize(d.get("size")); }
	}
	std::string name;
	for (int i = 1; ; i++) {
		name = vm.name + (px ? "-Kopie" : " - Kopie") + (i > 1 ? (px ? "-" : " ") + std::to_string(i) : "");
		bool taken = false;
		for (auto& v : all) taken = taken || v.name == name;
		if (!taken) break;
	}

	Dlg d(owner, "Virtuellen Computer klonen");
	FXTextField *n, *dir = NULL, *num = NULL;
	FXListBox* store = NULL;
	std::string place;
	d.okCancel([&] {
		name = trimmed(n->getText());
		if (!d.fail(hv::checkName(name))) return false;
		for (auto& v : all) if (v.name == name) return d.fail("Es gibt bereits einen virtuellen Computer mit diesem Namen.");
		if (!px) {
			place = trimmed(dir->getText());
			while (place.size() > 1 && place.back() == '/') place.pop_back();
			if (!d.fail(hv::checkPath(place + "/x"))) return false;
			std::string o;
			return h.backend->run({ "test", "-d", place }, o, o, NULL) == 0 || d.fail("Geben Sie einen vorhandenen Ordner auf " + h.server + " an.");
		}
		for (unsigned char ch : name) if (!(ch < 128 && (isalnum(ch) || ch == '-' || ch == '.'))) return d.fail("Proxmox erlaubt im Namen nur Buchstaben ohne Umlaute, Ziffern, Bindestrich und Punkt.");
		number = trimmed(num->getText());
		if (number.size() < 3 || number.size() > 9 || number[0] == '0' || number.find_first_not_of("0123456789") != std::string::npos) return d.fail("Die Nummer muss zwischen 100 und 999999999 liegen.");
		for (auto& v : all) if (v.id.substr(v.id.find('/') + 1) == number) return d.fail("Die Nummer " + number + " gehört schon zu \"" + v.name + "\".");
		const int i = store->getCurrentItem() - 1;
		place = i < 0 ? "" : stores[i].id;
		if (i >= 0 && size > stores[i].free) return ice2kui::question(&d, MBOX_YES_NO, TITLE, "Auf %s sind nur %s frei, die Festplatten fassen zusammen %s.\n\nDas reicht nur, wenn sie nicht voll belegt sind. Möchten Sie fortfahren?", place.c_str(), gb(stores[i].free).c_str(), gb(size).c_str()) == MBOX_CLICKED_YES;
		return true;
	});
	text(&d, "Von \"" + fx(vm.name) + "\" entsteht eine vollständige, unabhängige Kopie mit eigener Kennung\nund eigenen Netzwerkadressen (MAC). " + fx(wordSnapshot(true)) + " werden nicht übernommen.");
	FXHorizontalFrame* r = row(&d);
	label(r, "&Name der Kopie:", 110);
	n = field(r, name);
	r = row(&d);
	if (px) {
		label(r, "N&ummer (VM-ID):", 110);
		num = field(r, number, 10);
		r = row(&d);
		label(r, "&Speicher:", 110);
		store = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
		store->appendItem("Wie beim Original");
		for (auto& s : stores) store->appendItem(fx(s.id + "  (" + s.type + ", " + gb(s.free) + " frei)"));
		store->setNumVisible(std::min(10, store->getNumItems()));
	} else {
		label(r, "&Ort:", 110);
		dir = field(r, h.disks);
		d.button(r, "&Durchsuchen...", [&] { browseDir(&d, dir); });
	}
	if (live) text(&d, "Der virtuelle Computer läuft beim Klonen weiter. Die Kopie hat den Stand, als wäre er in diesem\nMoment ausgeschaltet worden. Bei Datenbanken fahren Sie ihn besser vorher herunter.");
	text(&d, "Im Betriebssystem der Kopie sind Computername und feste IP-Adressen noch dieselben. Ändern Sie\nsie, bevor beide zugleich im Netz sind. Die Kopie bleibt nach dem Klonen ausgeschaltet.");
	d.focus(n);
	n->selectAll();
	if (!d.execute(PLACEMENT_OWNER)) return false;

	const std::string what = "\"" + vm.name + "\" wird als \"" + name + "\" geklont.";
	if (px) {
		std::string job;
		if (!work(owner, "Das Klonen wird gestartet...", [&] { return px->startClone(vm, number, name, place, job, e); })) { fail(owner, "Das Klonen konnte nicht gestartet werden.", e); return false; }
		if (watchClone(owner, px, vm, what, job)) id = vm.node + "/" + number;
		return true;                             // kann im Hintergrund weiterlaufen
	}
	hv::Side s = side(h);
	std::vector<std::string> notes;
	bool ok;
	{
		TransferDlg t(owner, what, [&](hv::Progress& g) { return hv::clone(s, vm, name, place, g, id, notes, e); }, true);
		t.execute(PLACEMENT_OWNER);
		ok = t.ok;
	}
	if (!ok) { fail(owner, "\"" + vm.name + "\" konnte nicht geklont werden.", e); return false; }
	if (!notes.empty()) information(owner, MBOX_OK, TITLE, "\"%s\" ist angelegt.\n\nBitte beachten:\n- %s", name.c_str(), joined(notes, "\n- ").c_str());
	return true;
}

// ---------------------------------------------------------------------
// Replikate
// ---------------------------------------------------------------------
static const int MINUTES[] = { 5, 15, 30, 60, 240, 1440 };
static std::string every(int m) { return m == 0 ? "nach eigenem Zeitplan" : m == 60 ? "Jede Stunde" : m == 1440 ? "Einmal am Tag" : m > 60 && m % 60 == 0 ? "Alle " + std::to_string(m / 60) + " Stunden" : "Alle " + std::to_string(m) + " Minuten"; }

static bool enableReplica(FXWindow* owner, Host& h, const std::vector<Host*>& peers, const hv::Vm& vm) {
	hv::Side from = side(h);
	std::vector<std::string> nodes;
	std::vector<Host*> to;
	std::string e;
	if (h.virt) { for (Host* p : peers) if (p->virt) to.push_back(p); }
	else {
		std::vector<hv::Storage> st;
		hv::PveConf c;
		if (!work(owner, "Die Knoten werden ermittelt...", [&] { return from.pve()->nodes(nodes, e) && from.pve()->storages(vm.node, st, e) && from.pve()->conf(vm, c, e); })) { fail(owner, "Ein Replikat ist nicht möglich.", e); return false; }
		nodes.erase(std::remove(nodes.begin(), nodes.end(), vm.node), nodes.end());
		std::string bad;
		for (auto& x : c) if (hv::isDisk(x.first) || x.first == "efidisk0" || x.first == "tpmstate0") {
			const hv::PveProp d(x.second);
			const std::string v = d.get("");
			if (d.get("media") == "cdrom" || d.get("replicate") == "0") continue;
			for (auto& s : st) if (v.compare(0, s.id.size() + 1, s.id + ":") == 0 && s.type != "zfspool") bad += "\n- " + x.first + " auf " + s.id + " (" + s.type + ")";
		}
		if (!bad.empty()) { fail(owner, "Proxmox kann nur Festplatten auf ZFS replizieren.", "Diese liegen woanders:" + bad + "\n\nVerschieben Sie sie auf einen ZFS-Speicher, den es unter demselben Namen auch auf dem Zielknoten gibt."); return false; }
	}
	if (h.virt ? to.empty() : nodes.empty()) { ice2kui::information(owner, MBOX_OK, TITLE, "%s", h.virt ? "Es gibt kein Ziel. Verbinden Sie den Hyper-V-Manager zuerst auch mit dem Server, der das Replikat aufnehmen\nsoll. Dort muss ebenfalls QEMU/KVM laufen." : "Dieser Cluster hat keinen weiteren erreichbaren Knoten."); return false; }

	Dlg d(owner, "Replikation für \"" + fx(vm.name) + "\" aktivieren");
	FXListBox *l, *iv;
	FXTextField *addr = NULL, *port = NULL, *dir = NULL;
	hv::Replica r;
	d.okCancel([&] {
		const int k = l->getCurrentItem();
		r.minutes = MINUTES[iv->getCurrentItem()];
		hv::Side dst;
		if (h.virt) {
			dst = side(*to[k]);
			r.target = trimmed(addr->getText()); r.port = atoi(port->getText().text()); r.dir = trimmed(dir->getText());
			if (r.target.empty() || r.target.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-") != std::string::npos || r.target[0] == '-') return d.fail("Geben Sie den Namen oder die IPv4-Adresse des Replikatservers ein.");
			if (r.port < 1 || r.port > 65535) return d.fail("Der SSH-Anschluss muss zwischen 1 und 65535 liegen.");
			if (r.dir.empty() || r.dir[0] != '/' || r.dir.find('\n') != std::string::npos) return d.fail("Geben Sie den Ordner mit vollständigem Pfad an.");
		} else r.target = nodes[k];
		if (!work(&d, "Die Replikation wird eingerichtet...", [&] { return hv::replicaEnable(from, dst, vm, r, e); })) return d.fail("Die Replikation konnte nicht eingerichtet werden.\n\n" + e);
		return true;
	});
	text(&d, "Ein Replikat ist eine Kopie auf einem anderen Server, die regelmäßig abgeglichen wird. Fällt\ndieser Server aus, starten Sie dort das Replikat. Verloren geht, was seit dem letzten\nAbgleich geschrieben wurde. Eine Datensicherung ersetzt das nicht.");
	FXHorizontalFrame* q = row(&d);
	label(q, h.virt ? "&Replikatserver:" : "&Zielknoten:", 150);
	l = new FXListBox(q, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	if (h.virt) for (Host* p : to) l->appendItem(fx(p->server)); else for (auto& n : nodes) l->appendItem(fx(n));
	l->setNumVisible(std::min(10, l->getNumItems()));
	if (h.virt) {
		q = row(&d);
		label(q, "&Adresse von hier aus:", 150);
		addr = field(q, "", 24);
		label(q, "SSH-A&nschluss:");
		port = field(q, "22", 6);
		q = row(&d);
		label(q, "Or&dner:", 150);
		dir = field(q, "");
		auto take = [&] { Host& p = *to[l->getCurrentItem()]; hv::Side s = side(p); remote::Target t; std::string x; addr->setText(fx(hv::ownAddress(s))); if (!p.ssh.empty() && remote::parse(p.ssh, t, x) && t.port) port->setText(fx(std::to_string(t.port))); dir->setText(fx(p.disks + "/replikate")); };
		l->setTarget(d.on(take));
		take();
	}
	q = row(&d);
	label(q, "A&bgleich:", 150);
	iv = new FXListBox(q, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	for (int m : MINUTES) iv->appendItem(fx(every(m)));
	iv->setNumVisible(6);
	iv->setCurrentItem(1);
	if (h.virt) text(&d, fx(h.server + " meldet sich dafür selbst per SSH als root am Replikatserver an, mit einem eigenen\nSchlüssel. Er wird jetzt angelegt und dort eingetragen. Auf beiden Servern ist rsync nötig.\nAm Ziel muss für jede Festplatte doppelt so viel Platz frei sein, wie sie belegt."));
	return d.execute(PLACEMENT_OWNER);
}

namespace {
class ReplicaDlg : public Dlg {
	FXDECLARE(ReplicaDlg)
	Host* h = NULL;
	hv::Side s;
	hv::Vm vm;
	hv::ReplicaState st;
	FXLabel *a, *b, *c, *d_, *err;
	FXButton *now, *fail_, *off;
protected:
	ReplicaDlg() : Dlg(NULL, "") {}
	static std::string when(time_t t) { if (!t) return "Noch nie"; char x[40]; struct tm m; localtime_r(&t, &m); strftime(x, sizeof x, "%d.%m.%Y %H:%M:%S", &m); return x; }
	void show() {
		a->setText(fx(st.r.target + (st.r.dir.empty() ? "" : ", " + st.r.dir)));
		b->setText(fx(every(st.r.minutes)));
		c->setText(fx(when(st.last) + (st.last && st.seconds ? ", Dauer " + std::to_string(st.seconds) + " Sekunden" : "")));
		d_->setText(st.running ? "Der Abgleich läuft" : !st.error.empty() ? "Fehler" : st.ok ? "Normal" : "Der erste Abgleich steht noch aus");
		std::string x;
		size_t col = 0;
		for (char ch : st.error) { if (ch == '\n') col = 0; else if (++col > 80 && ch == ' ') { ch = '\n'; col = 0; } x += ch; }
		err->setText(x.empty() ? FXString(" ") : fx(x.substr(0, 700)));
		setOn(now, !st.running);
		recalc();
		resize(getDefaultWidth(), getDefaultHeight());
	}
public:
	enum { ID_TICK = Dlg::ID_LAST };
	bool changed = false;
	ReplicaDlg(FXWindow* owner, Host& host, const hv::Vm& v, const hv::ReplicaState& r) : Dlg(owner, "Replikation von \"" + fx(v.name) + "\""), h(&host), s(side(host)), vm(v), st(r) {
		FXHorizontalFrame* q = buttons();
		button(q, "&Schließen", [this] { finish(true); }, BUTTON_DEFAULT);
		FXVerticalFrame* g = group(this, "Status");
		auto line = [&](const char* t) { FXHorizontalFrame* f = row(g); label(f, t, 130); return new FXLabel(f, " ", NULL, JUSTIFY_LEFT | LAYOUT_FIX_WIDTH, 0,0,400,0, 0,0,1,1); };
		a = line("Replikat auf:"); b = line("Abgleich:"); c = line("Letzter Stand vom:"); d_ = line("Zustand:");
		err = new FXLabel(this, " ", NULL, JUSTIFY_LEFT);
		q = row(this, LAYOUT_FILL_X | PACK_UNIFORM_WIDTH);
		now = button(q, "&Jetzt abgleichen", [this] { std::string e; if (!work(this, "Der Abgleich wird gestartet...", [&] { return hv::replicaNow(s, vm, st, e); })) ::fail(this, "Der Abgleich konnte nicht gestartet werden.", e); load(); });
		if (h->virt) fail_ = button(q, "&Geplantes Failover...", [this] {
			if (ice2kui::question(this, MBOX_YES_NO, TITLE, "\"%s\" wird heruntergefahren, ein letztes Mal abgeglichen und dann auf %s gestartet.\n\nDie Replikation endet damit. Möchten Sie fortfahren?", vm.name.c_str(), st.r.target.c_str()) != MBOX_CLICKED_YES) return;
			std::string e;
			changed = true;
			if (!work(this, "Das Failover läuft. Das kann einige Minuten dauern...", [&] { return hv::replicaFailover(s, vm, e); })) ::fail(this, "Das Failover ist fehlgeschlagen.", e);
			else ice2kui::information(this, MBOX_OK, TITLE, "\"%s\" läuft jetzt auf %s.\n\nDas Original hier ist ausgeschaltet.", vm.name.c_str(), st.r.target.c_str());
			load();
		});
		off = button(q, "Replikation &entfernen...", [this] {
			if (ice2kui::question(this, MBOX_YES_NO, TITLE, "%s", h->virt ? "Der Abgleich wird beendet. Das Replikat auf dem anderen Server bleibt mit seinem letzten Stand erhalten.\n\nMöchten Sie fortfahren?" : "Der Abgleich wird beendet, und Proxmox löscht die Kopie auf dem Zielknoten.\n\nMöchten Sie fortfahren?") != MBOX_CLICKED_YES) return;
			std::string e;
			if (!work(this, "Die Replikation wird entfernt...", [&] { return hv::replicaDisable(s, vm, st, e); })) { ::fail(this, "Die Replikation konnte nicht entfernt werden.", e); return; }
			changed = true;
			finish(true);
		});
		text(this, h->virt ? "Ist dieser Server ausgefallen, starten Sie auf dem anderen \"" + fx(vm.name) + " (Replikat)\"." : FXString("Ist dieser Knoten ausgefallen, übernimmt die Hochverfügbarkeit von Proxmox den Computer, falls sie eingerichtet ist."));
		show();
	}
	virtual ~ReplicaDlg() { getApp()->removeTimeout(this, ID_TICK); }
	virtual void create() { Dlg::create(); getApp()->addTimeout(this, ID_TICK, 3000); }
	void load() { std::string e; hv::ReplicaState n; if (hv::replicaRead(s, vm, n, e) && n.on) { st = n; show(); } }
	long onTick(FXObject*, FXSelector, void*) { if (!g_busy) load(); getApp()->addTimeout(this, ID_TICK, 3000); return 1; }
};
FXDEFMAP(ReplicaDlg) ReplicaMap[] = { FXMAPFUNC(SEL_TIMEOUT, ReplicaDlg::ID_TICK, ReplicaDlg::onTick) };
FXIMPLEMENT(ReplicaDlg, Dlg, ReplicaMap, ARRAYNUMBER(ReplicaMap))
}

bool replicaVm(FXWindow* owner, Host& h, const std::vector<Host*>& peers, const hv::Vm& vm) {
	hv::Side s = side(h);
	hv::ReplicaState st;
	std::string e;
	auto read = [&] { return work(owner, "Die Replikation wird abgefragt...", [&] { return hv::replicaRead(s, vm, st, e); }); };
	if (!read()) { fail(owner, "Der Zustand der Replikation konnte nicht gelesen werden.", e); return false; }
	if (!st.on) { if (!enableReplica(owner, h, peers, vm) || !read()) return false; }
	if (!st.on) return false;
	ReplicaDlg d(owner, h, vm, st);
	d.execute(PLACEMENT_OWNER);
	return d.changed;
}
