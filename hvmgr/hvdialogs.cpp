// hvdialogs.cpp -- siehe hvdialogs.h
#include "hvdialogs.h"
#include "res/foxres.h"
#include "../common/edition/edition.h"
#include "../common/ui/dlg.h"
#include "../common/ui/wizard08.h"
#include "hvparts.h"

#include <FXPNGIcon.h>
#include <algorithm>
#include <atomic>
#include <map>
#include <thread>
#include <unistd.h>

using namespace ice2kui;

const char* const TITLE = "Hyper-V-Manager";
bool g_busy = false;

std::string wordSnapshot(bool plural) { return ice2kedition::tools() >= ice2kedition::Srv12R2 ? (plural ? "Prüfpunkte" : "Prüfpunkt") : (plural ? "Snapshots" : "Snapshot"); }
std::string wordNetworks() { return ice2kedition::tools() >= ice2kedition::Srv12 ? "virtuelle Switches" : "virtuelle Netzwerke"; }

bool work(FXWindow* owner, const FXString& what, std::function<bool()> fn) {
	FXApp* app = owner->getApp();
	Dlg d(owner, TITLE);
	text(&d, what);
	FXProgressBar* bar = new FXProgressBar(&d, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,330,18);
	bar->setTotal(100);
	std::atomic<bool> done(false);
	bool ok = false;
	const bool was = g_busy;
	g_busy = true;
	remote::State* at = remote::stateHere();
	std::thread t([&, at] { remote::stateHere() = at; ok = fn(); done = true; });
	// Kurzes geht ohne Fenster
	for (int i = 0; i < 20 && !done; i++) usleep(20000);
	if (!done) {
		d.create();
		d.show(PLACEMENT_OWNER);
		int p = 0;
		while (!done) { app->runModalWhileEvents(&d); bar->setProgress(p = (p + 2) % 102); app->flush(); usleep(40000); }
		d.hide();
	}
	t.join();
	g_busy = was;
	return ok;
}

bool changePower(FXWindow* owner, const FXString& what, hv::Backend* b, hv::Libvirt* virt, const hv::Vm& vm, hv::Action a, std::string& e) {
	if (virt) virt->dhcpBusy.clear();
	auto go = [&] { return work(owner, what, [&] { return b->power(vm, a, e); }); };
	if (go()) return true;
	if (!virt || virt->dhcpBusy.empty()) return false;
	const std::string n = virt->dhcpBusy;
	if (ice2kui::question(owner, MBOX_YES_NO, TITLE, "Das virtuelle Netzwerk \"%s\" kann nicht starten, weil auf dem Server schon ein DHCP-Server läuft\n(z.B. Kea aus der DHCP-Verwaltung).\n\n"
	                      "Soll das Netzwerk künftig keine Adressen mehr verteilen? Virtuelle Computer daran\nbrauchen dann eine feste IP-Adresse. Der vorhandene DHCP-Server bleibt unverändert.", n.c_str()) != MBOX_CLICKED_YES) return false;
	e.clear();
	return virt->dropDhcp(n, e) && go();
}


bool browseFile(FXWindow* owner, const Host& h, FXTextField* f, const char* patterns) {
	if (!h.local) { information(owner, MBOX_OK, "Durchsuchen", "Die Dateien von %s lassen sich hier nicht durchsuchen.\n\nGeben Sie den Pfad direkt ein.", h.server.c_str()); return false; }
	const FXString old = f->getText();
	const FXString n = FXFileDialog::getOpenFilename(owner, "Öffnen", old.empty() ? fx(h.disks + "/") : old, patterns);
	if (!n.empty()) f->setText(n);
	return !n.empty();
}
static const char DISKS[] = "Virtuelle Festplatten (*.qcow2,*.vhdx,*.vhd,*.vmdk,*.img,*.raw)\nAlle Dateien (*)";
static const char ISOS[] = "Abbilddateien (*.iso)\nAlle Dateien (*)";
static const char FLOPPIES[] = "Virtuelle Disketten (*.img,*.vfd,*.flp)\nAlle Dateien (*)";

static FXTextField* pathRow(Dlg& d, FXComposite* p, const Host& h, const char* lab, const std::string& v, const char* patterns) {
	FXHorizontalFrame* r = row(p);
	if (lab) label(r, lab, 70);
	FXTextField* f = field(r, v);
	Dlg* dp = &d;
	d.button(r, "&Durchsuchen...", [=, &h] { browseFile(dp, h, f, patterns); });
	return f;
}

// "Zusammenfassung": Bezeichnung und Wert in zwei Spalten

static bool readableIso(Dlg& d, Host& h, const std::string& p) {
	const std::string e = hv::checkPath(p);
	if (!e.empty()) return d.fail(e);
	std::string o;
	if (h.backend->run({ "test", "-f", p }, o, o, NULL) != 0 && h.backend->run({ "test", "-b", p }, o, o, NULL) != 0) return d.fail("Die Datei \"" + p + "\" wurde auf " + h.server + " nicht gefunden.");
	return true;
}

// ---------------------------------------------------------------------
// Assistent für neue virtuelle Computer
// ---------------------------------------------------------------------
bool newVmWizard(FXWindow* owner, Host& h, std::string& id) {
	if (!h.virt) return pveNewVm(owner, h, id);
	std::vector<hv::Network> nets;
	std::string e;
	h.virt->networks(nets, e);
	std::vector<hv::Interface> ifs;
	h.virt->interfaces(ifs);

	Wizard08 w(owner, "Assistent für neue virtuelle Computer", icon(owner->getApp(), resico_hv_head));
	FXVerticalFrame* p = w.page("Vorbereitung");
	wrapped(p, "Dieser Assistent unterstützt Sie beim Erstellen eines virtuellen Computers. Virtuelle\nComputer können Sie anstelle physischer Computer für verschiedene Zwecke einsetzen.\nDie Einstellungen lassen sich später jederzeit ändern.");
	wrapped(p, "Führen Sie einen der folgenden Schritte aus:\n\n -  Klicken Sie auf \"Fertig stellen\", um mit den Vorgaben fortzufahren. Der Assistent\n    fragt dann nur noch, was fehlt.\n -  Klicken Sie auf \"Weiter\", um die Einstellungen selbst zu wählen.");
	if (!h.virt->kvm) wrapped(p, "Achtung: Der Prozessor dieses Servers bietet keine Virtualisierung an (KVM), oder sie ist im\nBIOS abgeschaltet. Virtuelle Computer laufen damit sehr langsam.");

	p = w.page("Name und Speicherort angeben");
	wrapped(p, "Wählen Sie einen Namen und einen Speicherort für den virtuellen Computer aus.");
	wrapped(p, "Der Name wird im Hyper-V-Manager angezeigt. Ein Name, der das Gastbetriebssystem oder\ndie Aufgabe nennt, erleichtert die Übersicht.");
	FXHorizontalFrame* r = row(p);
	label(r, "&Name:", 70);
	FXTextField* name = field(r, "Neuer virtueller Computer");
	FXCheckButton* other = new FXCheckButton(p, "Festplatte an einem &anderen Speicherort ablegen");
	r = row(p);
	label(r, "&Speicherort:", 70);
	FXTextField* place = field(r, h.disks);
	setOn(place, false);
	other->setTarget(w.on([&] { setOn(place, other->getCheck()); }));
	std::string lastName;
	FXTextField *dname, *dsize;
	w.leave([&] {
		const std::string n = trimmed(name->getText());
		if (!w.fail(hv::checkName(n))) return false;
		std::vector<hv::Vm> all;
		std::string x;
		h.backend->list(all, x);
		for (auto& v : all) if (v.name == n) return w.fail("Es gibt bereits einen virtuellen Computer mit diesem Namen.");
		if (trimmed(place->getText()).empty() || place->getText()[0] != '/') return w.fail("Geben Sie für den Speicherort einen vollständigen Pfad ein.");
		// Vorschlag nachführen, solange niemand daran etwas geändert hat
		if (trimmed(dname->getText()).empty() || trimmed(dname->getText()) == lastName) dname->setText(fx(lastName = n + ".qcow2"));
		return true;
	}, name);

	p = w.page("Generation angeben");
	FXRadioButton* gen1 = new FXRadioButton(p, "Generation &1");
	gen1->setCheck(TRUE);
	wrapped(p, "      BIOS, IDE und ältere Netzwerkkarte. Für 32-Bit-Systeme und alles bis Windows 7.");
	FXRadioButton* gen2 = new FXRadioButton(p, "Generation &2");
	wrapped(p, "      UEFI, auf Wunsch mit sicherem Start, Laufwerke nur am SCSI-Controller. Für 64-Bit-\n      Systeme ab Windows 8 und aktuelle Linux-Distributionen. Windows braucht schon bei\n      der Installation den SCSI-Treiber von der CD \"virtio-win\".");
	FXCheckButton* secure = new FXCheckButton(p, "&Sicheren Start aktivieren (Secure Boot)", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_FIX_X, 24);
	secure->setCheck(TRUE);
	setOn(secure, false);
	w.radios({ gen1, gen2 }, [&] { setOn(secure, gen2->getCheck()); });
	wrapped(p, "Die Generation lässt sich später nicht mehr ändern.");
	w.leave([&] {
		std::string o;
		if (gen2->getCheck() && h.backend->run({ "sh", "-c", "ls /usr/share/OVMF/OVMF_CODE*.fd /usr/share/qemu/firmware/*.json" }, o, o, NULL) != 0) return w.fail("Auf dem Server fehlt die UEFI-Firmware. Installieren Sie sie mit:\nsudo apt install ovmf");
		return true;
	});

	p = w.page("Speicher zuweisen");
	wrapped(p, "Geben Sie die Größe des Arbeitsspeichers an, der diesem virtuellen Computer zugewiesen\nwird. Er muss für das Gastbetriebssystem ausreichen und auf dem Server frei sein.");
	r = row(p);
	label(r, "&Arbeitsspeicher:", 100);
	FXTextField* mem = field(r, "1024", 8);
	label(r, "MB");
	if (h.virt->hostMemory) wrapped(p, "Der Server hat insgesamt " + fx(std::to_string(h.virt->hostMemory)) + " MB.");
	FXCheckButton* dyn = new FXCheckButton(p, "&Dynamischen Arbeitsspeicher für diesen virtuellen Computer verwenden");
	wrapped(p, "      Zwischen der Hälfte und dem Doppelten dieses Werts, je nach Bedarf des Gastes. Die\n      Grenzen lassen sich in den Einstellungen ändern.");
	hv::Config c;
	w.leave([&] {
		c.memory = atol(mem->getText().text());
		hv::Config t;
		t.memory = c.memory;
		return w.fail(hv::check(t, h.virt->hostMemory));
	}, mem);

	p = w.page("Netzwerk konfigurieren");
	wrapped(p, "Jeder neue virtuelle Computer enthält eine Netzwerkkarte. Sie können sie an ein virtuelles\nNetzwerk anschließen oder ohne Verbindung lassen.");
	r = row(p);
	label(r, "&Verbindung:", 100);
	FXListBox* net = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_CENTER_Y);
	net->appendItem("Nicht verbunden");
	for (auto& n : nets) net->appendItem(fx(n.name));
	for (auto& i : ifs) if (i.bridge) net->appendItem("Bridge " + fx(i.name));
	net->setNumVisible(std::min(10, net->getNumItems()));
	FXCheckButton* legacy = new FXCheckButton(p, "&Ältere Netzwerkkarte verwenden");
	wrapped(p, "Die normale Netzwerkkarte ist schneller und braucht im Gast einen virtio-Treiber. Linux\nbringt ihn mit. Unter Windows installieren Sie ihn nach, oder Sie nehmen die ältere Karte.");
	w.leave([&] { return true; }, net);

	p = w.page("Virtuelle Festplatte verbinden");
	wrapped(p, "Ein virtueller Computer braucht Speicherplatz für das Betriebssystem. Sie können ihn jetzt\nangeben oder später in den Einstellungen.");
	FXRadioButton* create = new FXRadioButton(p, "Virtuelle Festplatte &erstellen");
	create->setCheck(TRUE);
	FXVerticalFrame* f1 = new FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0, 0,6);
	r = row(f1);
	label(r, "Na&me:", 70);
	dname = field(r, "");
	r = row(f1);
	label(r, "&Größe:", 70);
	dsize = field(r, "127", 8);
	label(r, "GB (wächst mit dem Inhalt)");
	FXRadioButton* use = new FXRadioButton(p, "&Vorhandene virtuelle Festplatte verwenden");
	FXVerticalFrame* f2 = new FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0, 0,6);
	FXTextField* have = pathRow(w, f2, h, "&Pfad:", "", DISKS);
	FXRadioButton* later = new FXRadioButton(p, "Virtuelle Festplatte &später anfügen");
	auto diskOn = [&] { setOn(f1, create->getCheck()); setOn(f2, use->getCheck()); };
	w.radios({ create, use, later }, diskOn);
	auto target = [&] { return trimmed(place->getText()) + "/" + trimmed(dname->getText()); };
	w.leave([&] {
		std::string o;
		if (create->getCheck()) {
			if (dname->getText().find('/') >= 0) return w.fail("Der Dateiname darf keinen Schrägstrich enthalten.");
			if (!w.fail(hv::checkPath(target()))) return false;
			const long g = atol(dsize->getText().text());
			if (g < 1 || g > 65536) return w.fail("Die Größe muss zwischen 1 und 65536 GB liegen.");
			if (h.backend->run({ "test", "-e", target() }, o, o, NULL) == 0) return w.fail("Die Datei \"" + target() + "\" gibt es bereits.");
		} else if (use->getCheck()) return readableIso(w, h, trimmed(have->getText()));
		return true;
	});
	w.entering(diskOn);

	p = w.page("Installationsoptionen");
	wrapped(p, "Sie können ein Betriebssystem jetzt installieren, wenn Sie Zugriff auf das Installations-\nmedium haben, oder später.");
	FXRadioButton* ilater = new FXRadioButton(p, "Betriebssystem zu einem späteren Zeitpunkt &installieren");
	ilater->setCheck(TRUE);
	FXRadioButton* iiso = new FXRadioButton(p, "Betriebssystem von einer &Abbilddatei (ISO) installieren");
	FXVerticalFrame* f3 = new FXVerticalFrame(p, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0);
	FXTextField* iso = pathRow(w, f3, h, "Dat&ei:", "", ISOS);
	FXRadioButton* icd = new FXRadioButton(p, "Betriebssystem vom &CD/DVD-Laufwerk des Servers installieren (/dev/sr0)");
	FXRadioButton* inet = new FXRadioButton(p, "Betriebssystem von einem &Netzwerkinstallationsserver installieren (PXE)");
	auto isoOn = [&] { setOn(f3, iiso->getCheck()); };
	w.radios({ ilater, iiso, icd, inet }, isoOn);
	w.leave([&] {
		if (iiso->getCheck()) return readableIso(w, h, trimmed(iso->getText()));
		if (icd->getCheck()) return readableIso(w, h, "/dev/sr0");
		if (inet->getCheck() && net->getCurrentItem() == 0) return w.fail("Für die Installation über das Netzwerk muss die Netzwerkkarte verbunden sein.");
		return true;
	});
	w.entering(isoOn);

	p = w.page("Fertigstellen des Assistenten");
	wrapped(p, "Der Assistent legt den folgenden virtuellen Computer an.");
	mmc::List* sum = summary(p);
	FXCheckButton* start = new FXCheckButton(p, "Virtuellen Computer nach dem Fertigstellen des &Vorgangs starten");
	w.entering([&] {
		sum->clearItems();
		sum->appendItem("Name\t" + name->getText());
		sum->appendItem(FXString("Generation\t") + (gen2->getCheck() ? secure->getCheck() ? "2 (UEFI, sicherer Start)" : "2 (UEFI)" : "1"));
		sum->appendItem("Arbeitsspeicher\t" + mem->getText() + (dyn->getCheck() ? " MB, dynamisch" : " MB"));
		sum->appendItem("Netzwerk\t" + net->getItemText(net->getCurrentItem()) + (legacy->getCheck() ? " (ältere Netzwerkkarte)" : ""));
		sum->appendItem("Festplatte\t" + (create->getCheck() ? fx(target()) + " (" + dsize->getText() + " GB)" : use->getCheck() ? have->getText() : FXString("Keine")));
		sum->appendItem("Betriebssystem\t" + (iiso->getCheck() ? "Von " + iso->getText() : icd->getCheck() ? FXString("Vom CD/DVD-Laufwerk") : inet->getCheck() ? FXString("Vom Netzwerk") : FXString("Wird später installiert")));
	});
	bool boot = false;
	w.finishing([&] {
		c.name = trimmed(name->getText());
		c.disks.clear();
		c.nics.clear();
		const bool made = create->getCheck(), two = gen2->getCheck();
		c.generation = two ? 2 : 1;
		c.secureBoot = two && secure->getCheck();
		c.dynamic = dyn->getCheck();
		c.minMemory = std::max(16L, c.memory / 2);
		c.maxMemory = h.virt->hostMemory ? std::max(c.memory, std::min(c.memory * 2, h.virt->hostMemory)) : c.memory * 2;
		const std::string path = made ? target() : trimmed(have->getText());
		if (!later->getCheck()) { hv::Disk d; d.bus = two ? "scsi" : "ide"; d.dev = two ? "sda" : "hda"; d.path = path; c.disks.push_back(d); }
		hv::Disk dvd;
		dvd.kind = hv::Disk::DVD; dvd.bus = two ? "scsi" : "ide"; dvd.dev = two ? "sdb" : "hdc";
		if (iiso->getCheck()) dvd.path = trimmed(iso->getText()); else if (icd->getCheck()) dvd.path = "/dev/sr0";
		c.disks.push_back(dvd);
		hv::Nic n;
		n.model = legacy->getCheck() && !two ? "e1000" : "virtio";
		const int k = net->getCurrentItem();
		if (k > 0 && k <= (int)nets.size()) n.network = nets[k - 1].name; else if (k > 0) n.bridge = net->getItemText(k).text() + 7;
		c.nics.push_back(n);
		c.boot = inet->getCheck() ? std::vector<std::string>{ "network", "cdrom", "hd", "fd" } : std::vector<std::string>{ "cdrom", "hd", "network", "fd" };
		c.agent = true;
		std::string err;
		const std::string gb = std::to_string(atol(dsize->getText().text()));
		const bool ok = work(&w, "Der virtuelle Computer wird erstellt...", [&] {
			if (made && !h.virt->createImage(path, hv::Libvirt::DYNAMIC, gb, "", err)) return false;
			if (h.virt->create(c, err)) return true;
			if (made) { std::string o; h.backend->run({ "rm", "-f", "--", path }, o, o, NULL); }
			return false;
		});
		if (!ok) { fail(&w, "Der virtuelle Computer konnte nicht erstellt werden.", err); return false; }
		boot = start->getCheck();
		return true;
	});
	if (!w.execute(PLACEMENT_OWNER)) return false;
	id = c.id;
	if (boot) {
		hv::Vm v;
		v.id = c.id;
		std::string err;
		if (!changePower(owner, "Der virtuelle Computer wird gestartet...", h.backend, h.virt, v, hv::START, err)) fail(owner, "\"" + c.name + "\" konnte nicht gestartet werden.", err);
	}
	return true;
}

// ---------------------------------------------------------------------
// Assistent für neue virtuelle Festplatten
// ---------------------------------------------------------------------
bool askShrink(FXWindow* owner, const std::string& name, const hv::DiskLayout& l, long gb) {
	const std::string to = std::to_string(gb) + " GB";
	std::string t = name + " wird von " + hv::sizeText(l.size) + " auf " + to + " verkleinert.\n\n";
	if (l.kind == hv::DiskLayout::EMPTY) t += "Die Festplatte ist am Anfang leer, sie enthält keine Partitionen.";
	else if (l.kind == hv::DiskLayout::UNKNOWN) t += "ACHTUNG: Auf der Festplatte sind Daten, aber keine lesbare Partitionstabelle. Ob hinter " + to + "\nnoch etwas liegt, lässt sich nicht feststellen. Haben Sie das Dateisystem nicht vorher\nverkleinert, gehen Daten verloren.";
	else if (l.end <= 0) t += "Die Festplatte hat eine Partitionstabelle, aber keine Partitionen.";
	else t += "Die letzte Partition endet bei " + hv::sizeText(l.end) + ", abgeschnitten wird nur freier Platz.";
	return ice2kui::question(owner, MBOX_YES_NO, TITLE, "%s", (t + "\n\nDer Vorgang lässt sich nicht rückgängig machen. Haben Sie eine Sicherung?\n\nMöchten Sie fortfahren?").c_str()) == MBOX_CLICKED_YES;
}

bool newDiskWizard(FXWindow* owner, Host& h, std::string& result) {
	Wizard08 w(owner, "Assistent für neue virtuelle Festplatten", icon(owner->getApp(), resico_hv_head), 690, 380);
	FXVerticalFrame* p = w.page("Vorbereitung");
	wrapped(p, "Dieser Assistent unterstützt Sie beim Erstellen einer neuen virtuellen Festplatte.\n\nDas Format qcow2 wächst mit dem Inhalt und kann " + fx(wordSnapshot(true)) + " speichern. raw ist\netwas schneller und die Voraussetzung für gemeinsame Festplatten.\n\nAndere Formate (VHD, VHDX, VMDK) wandelt \"Datenträger bearbeiten\" um.");
	p = w.page("Datenträgertyp auswählen");
	wrapped(p, "Welche Art von virtueller Festplatte möchten Sie erstellen?");
	FXRadioButton* fixed = new FXRadioButton(p, "&Feste Größe");
	wrapped(p, "Die Datei belegt von Anfang an die volle Größe. Geeignet für Datenbanken und andere\nAnwendungen, die viel schreiben.")->setPadLeft(20);
	FXRadioButton* dyn = new FXRadioButton(p, "&Dynamisch erweiterbar");
	dyn->setCheck(TRUE);
	wrapped(p, "Die Datei ist anfangs klein und wächst, wenn der virtuelle Computer Daten schreibt.")->setPadLeft(20);
	FXRadioButton* diff = new FXRadioButton(p, "Differen&zierung");
	wrapped(p, "Die Datei speichert nur die Unterschiede zu einer übergeordneten Festplatte. Diese darf\ndanach nicht mehr geändert werden.")->setPadLeft(20);
	w.radios({ fixed, dyn, diff });
	p = w.page("Name und Pfad angeben");
	wrapped(p, "Geben Sie den Namen und den Speicherort der virtuellen Festplattendatei an.");
	FXHorizontalFrame* r = row(p);
	label(r, "&Name:", 70);
	FXTextField* name = field(r, "Neue virtuelle Festplatte.qcow2");
	r = row(p);
	label(r, "&Pfad:", 70);
	FXTextField* place = field(r, h.disks);
	r = row(p);
	label(r, "&Format:", 70);
	FXListBox* fm = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	fm->appendItem("qcow2 (wächst mit dem Inhalt, kann Snapshots)");
	fm->appendItem("raw (schneller, ohne Snapshots)");
	fm->setNumVisible(2);
	auto target = [&] { return trimmed(place->getText()) + "/" + trimmed(name->getText()); };
	w.leave([&] {
		if (name->getText().find('/') >= 0) return w.fail("Der Dateiname darf keinen Schrägstrich enthalten.");
		std::string n = trimmed(name->getText());
		const bool raw = fm->getCurrentItem() == 1;
		if (raw && diff->getCheck()) return w.fail("Eine Differenzierung ist nur im Format qcow2 möglich.");
		for (const std::string x : { ".qcow2", ".raw" }) if (n.size() > x.size() && n.compare(n.size() - x.size(), x.size(), x) == 0) n.resize(n.size() - x.size());
		if (!n.empty()) name->setText(fx(n + (raw ? ".raw" : ".qcow2")));
		std::string o;
		if (!w.fail(hv::checkPath(target()))) return false;
		if (h.backend->run({ "test", "-e", target() }, o, o, NULL) == 0) return w.fail("Die Datei \"" + target() + "\" gibt es bereits.");
		return true;
	}, name);
	p = w.page("Datenträger konfigurieren");
	FXSwitcher* sw = new FXSwitcher(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	FXVerticalFrame* a = new FXVerticalFrame(sw, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,8);
	wrapped(a, "Neue leere virtuelle Festplatte:");
	r = row(a);
	label(r, "&Größe:", 70);
	FXTextField* size = field(r, "127", 8);
	label(r, "GB (höchstens 65536)");
	FXVerticalFrame* b = new FXVerticalFrame(sw, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,8);
	wrapped(b, "Übergeordnete virtuelle Festplatte:");
	FXTextField* parent = pathRow(w, b, h, "Pf&ad:", "", DISKS);
	w.leave([&] {
		if (diff->getCheck()) return readableIso(w, h, trimmed(parent->getText()));
		const long g = atol(size->getText().text());
		return w.fail(g < 1 || g > 65536 ? "Die Größe muss zwischen 1 und 65536 GB liegen." : "");
	});
	w.entering([&] { sw->setCurrent(diff->getCheck() ? 1 : 0); });
	p = w.page("Fertigstellen des Assistenten");
	mmc::List* sum = summary(p);
	w.entering([&] {
		sum->clearItems();
		sum->appendItem(FXString("Typ\t") + (fixed->getCheck() ? "Feste Größe" : diff->getCheck() ? "Differenzierung" : "Dynamisch erweiterbar"));
		sum->appendItem("Datei\t" + fx(target()));
		sum->appendItem(diff->getCheck() ? "Übergeordnet\t" + parent->getText() : "Größe\t" + size->getText() + " GB");
	});
	w.finishing([&] {
		std::string err;
		const std::string t = target(), g = std::to_string(atol(size->getText().text())), pa = trimmed(parent->getText());
		const hv::Libvirt::DiskType k = fixed->getCheck() ? hv::Libvirt::FIXED : diff->getCheck() ? hv::Libvirt::DIFFERENCING : hv::Libvirt::DYNAMIC;
		if (!work(&w, "Die virtuelle Festplatte wird erstellt...", [&] { return h.virt->createImage(t, k, g, pa, err); })) { fail(&w, "Die virtuelle Festplatte konnte nicht erstellt werden.", err); return false; }
		result = t;
		return true;
	});
	return w.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Datenträger bearbeiten und überprüfen
// ---------------------------------------------------------------------
void editDiskWizard(FXWindow* owner, Host& h, const std::string& path) {
	Wizard08 w(owner, "Assistent zum Bearbeiten virtueller Festplatten", icon(owner->getApp(), resico_hv_head), 690, 400);
	FXVerticalFrame* p = w.page("Datenträger suchen");
	wrapped(p, "Wo befindet sich die virtuelle Festplattendatei? Der virtuelle Computer, der sie benutzt,\nmuss ausgeschaltet sein.");
	FXTextField* file = pathRow(w, p, h, "&Pfad:", path, DISKS);
	hv::ImageInfo info;
	w.leave([&] {
		std::string e;
		return readableIso(w, h, trimmed(file->getText())) && w.fail(h.virt->imageInfo(trimmed(file->getText()), info, e) ? "" : e);
	}, file);
	p = w.page("Aktion auswählen");
	wrapped(p, "Welche Aktion möchten Sie ausführen?");
	FXRadioButton* compact = new FXRadioButton(p, "&Komprimieren");
	compact->setCheck(TRUE);
	wrapped(p, "Gibt Speicherplatz frei, den der virtuelle Computer nicht mehr benutzt.")->setPadLeft(20);
	FXRadioButton* convert = new FXRadioButton(p, "Konver&tieren");
	wrapped(p, "Kopiert den Inhalt in eine neue Datei mit anderem Format.")->setPadLeft(20);
	FXRadioButton* grow = new FXRadioButton(p, "&Erweitern");
	wrapped(p, "Vergrößert die Festplatte. Die Partitionen passen Sie danach im Gast an.")->setPadLeft(20);
	FXRadioButton* less = new FXRadioButton(p, "&Verkleinern");
	wrapped(p, "Schneidet freien Platz am Ende ab. Die Partitionen müssen Sie vorher im Gast verkleinern.")->setPadLeft(20);
	hv::DiskLayout cut;
	w.radios({ compact, convert, grow, less });
	p = w.page("Datenträger konfigurieren");
	FXSwitcher* sw = new FXSwitcher(p, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	wrapped(new FXVerticalFrame(sw), "Für das Komprimieren sind keine weiteren Angaben nötig.\n\nAuf dem Datenträger muss kurzzeitig Platz für eine Kopie sein.");
	FXVerticalFrame* b = new FXVerticalFrame(sw, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,8);
	FXHorizontalFrame* r = row(b);
	label(r, "&Format:", 90);
	FXListBox* fmt = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
	static const char* const F[][3] = { { "qcow2 (QEMU, KVM, Proxmox)", "qcow2", ".qcow2" }, { "VHDX (Hyper-V ab 2012)", "vhdx", ".vhdx" }, { "VHD (Hyper-V ab 2008)", "vpc", ".vhd" }, { "VMDK (VMware)", "vmdk", ".vmdk" }, { "raw (Abbild ohne Kopf)", "raw", ".img" } };
	for (auto& f : F) fmt->appendItem(f[0]);
	fmt->setNumVisible(5);
	r = row(b);
	label(r, "&Neue Datei:", 90);
	FXTextField* to = field(r, "");
	auto suggest = [&] { std::string s = trimmed(file->getText()); const size_t d = s.rfind('.'), l = s.rfind('/'); if (d != std::string::npos && d > l) s = s.substr(0, d); s += F[fmt->getCurrentItem()][2]; if (s == trimmed(file->getText())) s.insert(s.rfind('.'), "-neu"); to->setText(fx(s)); };
	fmt->setTarget(w.on(suggest));
	b = new FXVerticalFrame(sw, LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 0,8);
	FXLabel* now = wrapped(b, " ");
	r = row(b);
	label(r, "Neue &Größe:", 90);
	FXTextField* size = field(r, "", 8);
	label(r, "GB");
	w.leave([&] {
		if (convert->getCheck()) return w.fail(hv::checkPath(trimmed(to->getText())));
		if (grow->getCheck() && atol(size->getText().text()) * 1073741824.0 <= info.size) return w.fail("Die neue Größe muss über der bisherigen liegen.");
		if (less->getCheck()) {
			std::string e;
			const long g = atol(size->getText().text());
			if (!work(&w, "Die Partitionen werden gelesen...", [&] { return h.virt->shrinkInfo(trimmed(file->getText()), cut, e); })) return w.fail(e);
			return w.fail(hv::shrinkProblem(cut, g)) && askShrink(&w, "Die Festplatte", cut, g);
		}
		return true;
	});
	w.entering([&] { sw->setCurrent(compact->getCheck() ? 0 : convert->getCheck() ? 1 : 2); if (to->getText().empty()) suggest(); now->setText("Aktuelle Größe: " + fx(hv::sizeText(info.size))); });
	p = w.page("Fertigstellen des Assistenten");
	mmc::List* sum = summary(p);
	w.entering([&] {
		sum->clearItems();
		sum->appendItem("Datei\t" + file->getText());
		sum->appendItem("Format\t" + fx(info.format));
		sum->appendItem(compact->getCheck() ? FXString("Aktion\tKomprimieren") : convert->getCheck() ? "Aktion\tKonvertieren in " + to->getText() : FXString("Aktion\t") + (less->getCheck() ? "Verkleinern" : "Erweitern") + " auf " + size->getText() + " GB");
	});
	w.finishing([&] {
		std::string err;
		const std::string f = trimmed(file->getText()), t = trimmed(to->getText());
		const int act = compact->getCheck() ? 0 : convert->getCheck() ? 1 : less->getCheck() ? 3 : 2, k = fmt->getCurrentItem();
		const long g = atol(size->getText().text());
		if (work(&w, "Die virtuelle Festplatte wird bearbeitet...", [&] { return act == 0 ? h.virt->compactImage(f, err) : act == 1 ? h.virt->convertImage(f, t, F[k][1], err) : act == 3 ? h.virt->shrink(cut, g, err) : h.virt->growImage(f, g, err); })) return true;
		fail(&w, "Die virtuelle Festplatte konnte nicht bearbeitet werden.", err);
		return false;
	});
	w.execute(PLACEMENT_OWNER);
}

void inspectDisk(FXWindow* owner, Host& h, std::string path) {
	if (path.empty()) {
		Dlg d(owner, "Datenträger überprüfen");
		FXTextField* f;
		d.okCancel([&] { path = trimmed(f->getText()); return readableIso(d, h, path); });
		text(&d, "Virtuelle Festplattendatei:");
		FXHorizontalFrame* r = row(&d);
		f = field(r, h.disks + "/", 46);
		d.button(r, "&Durchsuchen...", [&] { browseFile(&d, h, f, DISKS); });
		d.focus(f);
		if (!d.execute(PLACEMENT_OWNER)) return;
	}
	hv::ImageInfo i;
	std::string e;
	if (!h.virt->imageInfo(path, i, e)) { fail(owner, "Die virtuelle Festplatte konnte nicht überprüft werden.", e); return; }
	Dlg d(owner, "Eigenschaften der virtuellen Festplatte");
	new FXFrame(&d, FRAME_NONE | LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,360,1);      // sonst passt der Titel nicht
	d.button(d.buttons(), "Schließen", [&] { d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	FXMatrix* m = new FXMatrix(&d, 2, MATRIX_BY_COLUMNS, 0,0,0,0, 0,0,0,0, 14,6);
	auto line = [&](const char* a, const std::string& b) { label(m, a); label(m, fx(b)); };
	line("Format:", i.format == "vpc" ? "VHD" : i.format);
	line("Typ:", i.backing.empty() ? i.used >= i.size * 0.99 ? "Feste Größe" : "Dynamisch erweiterbar" : "Differenzierung");
	line("Speicherort:", path.substr(0, path.rfind('/')));
	line("Dateiname:", path.substr(path.rfind('/') + 1));
	line("Aktuelle Dateigröße:", hv::sizeText(i.used));
	line("Maximale Größe:", hv::sizeText(i.size));
	line((wordSnapshot(true) + ":").c_str(), i.snapshots ? std::to_string(i.snapshots) : "Keine");
	if (i.dirty) line("Zustand:", "Nicht sauber geschlossen");
	if (!i.backing.empty()) { line("Übergeordnet:", i.backing); d.button(&d, "Übergeordnete ü&berprüfen...", [&] { inspectDisk(&d, h, i.backing); }); }
	d.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Einstellungen eines virtuellen Computers
// ---------------------------------------------------------------------
namespace {
class Settings : public Dlg {
	enum Page { ADD, BIOS, MEMORY, CPU, IDE0, IDE1, SCSI, OTHERBUS, DISK, NIC, NAME, INTEGRATION, SNAPDIR, AUTOSTART, HEADING, SECURITY, COM, AUTOSTOP, DISPLAY };
	struct Ref { Page page; int index; };
	Host& h;
	const hv::Vm vm;
	const bool off;                        // nur dann ist alles änderbar
	hv::Config old, now;
	std::vector<hv::Network> nets;
	std::vector<hv::Interface> ifs;
	FXTreeList* tree;
	FXVerticalFrame* right;
	FXLabel *caption, *hint;
	std::map<FXTreeItem*, Ref> refs;
	std::function<bool()> take;            // Eingaben der Seite übernehmen
	FXTreeItem* shownItem = NULL;
	FXObject* pending = NULL;
	bool scsiWanted = false;
public:
	bool saved = false;
	virtual ~Settings() { if (pending) getApp()->removeChore(pending, 0); }

	Settings(FXWindow* owner, Host& host, const hv::Vm& v, const hv::Config& c) : Dlg(owner, "Einstellungen für " + fx(v.name) + " auf " + fx(host.server)), h(host), vm(v), off(v.phase == hv::OFF), old(c), now(c) {
		std::string e;
		h.virt->networks(nets, e);
		h.virt->interfaces(ifs);
		FXHorizontalFrame* b = buttons();
		enter = [this] { if (apply()) finish(true); };
		button(b, "OK", enter, BUTTON_DEFAULT | BUTTON_INITIAL);
		button(b, "Abbrechen", [this] { finish(false); });
		button(b, "Ü&bernehmen", [this] { if (apply()) rebuild(); });
		FXHorizontalFrame* f = new FXHorizontalFrame(this, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,740,450, 0,0,0,0, 10,0);
		FXPacker* t = new FXPacker(f, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FILL_Y, 0,0,250,0, 0,0,0,0);
		tree = new FXTreeList(t, NULL, 0, TREELIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
		tree->setTarget(on([this] { change(); }, SEL_CHANGED));
		FXVerticalFrame* o = new FXVerticalFrame(f, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,6);
		caption = new FXLabel(o, " ", NULL, ICON_BEFORE_TEXT | JUSTIFY_LEFT | LAYOUT_FILL_X, 0,0,0,0, 6,6,3,3);
		caption->setBackColor(getApp()->getSelbackColor());
		caption->setTextColor(getApp()->getSelforeColor());
		right = new FXVerticalFrame(o, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 4,4,4,4, 0,8);
		hint = new FXLabel(o, " ", NULL, JUSTIFY_LEFT | LAYOUT_FILL_X | LAYOUT_SIDE_BOTTOM);
		fill();
	}
	virtual void create() { Dlg::create(); select(find(vm.phase == hv::OFF ? MEMORY : NAME, 0)); }

private:
	FXIcon* ic(const unsigned char* d) { return ::icon(getApp(), d); }
	FXTreeItem* find(Page p, int i) { for (auto& r : refs) if (r.second.page == p && r.second.index == i) return r.first; return tree->getFirstItem(); }
	void select(FXTreeItem* i) { tree->killSelection(); tree->setCurrentItem(i); tree->selectItem(i); tree->makeItemVisible(i); showItem(i); }

	void fill() {
		tree->clearItems();
		refs.clear();
		shownItem = NULL;
		auto add = [&](FXTreeItem* p, const std::string& t, const unsigned char* i, Page g, int n = 0) { FXTreeItem* x = tree->appendItem(p, fx(t), ic(i), ic(i)); refs[x] = Ref{ g, n }; return x; };
		FXTreeItem* hw = add(NULL, "Hardware", resico_hv_ctrl, HEADING);
		add(hw, "Hardware hinzufügen", resico_hv_add, ADD);
		const bool gen2 = now.generation == 2;
		add(hw, gen2 ? "Firmware" : "BIOS", resico_hv_bios, BIOS);
		if (gen2) add(hw, "Sicherheit", resico_hv_settings, SECURITY);
		add(hw, "Arbeitsspeicher (" + std::to_string(now.memory) + " MB)", resico_hv_mem, MEMORY);
		add(hw, "Prozessor (" + std::to_string(now.cpus) + ")", resico_hv_cpu, CPU);
		auto disks = [&](FXTreeItem* p, std::function<bool(const hv::Disk&)> which) {
			for (int i = 0; i < (int)now.disks.size(); i++) if (which(now.disks[i])) {
				const hv::Disk& d = now.disks[i];
				const std::string f = d.path.empty() ? "" : d.path.substr(d.path.rfind('/') + 1);
				add(p, d.kind == hv::Disk::DVD ? "DVD-Laufwerk (" + (f.empty() ? std::string("Keins") : f) + ")" : d.kind == hv::Disk::FLOPPY ? "Diskettenlaufwerk (" + (f.empty() ? std::string("Keins") : f) + ")" : "Festplatte (" + f + ")", d.kind == hv::Disk::DVD ? resico_hv_dvd : d.kind == hv::Disk::FLOPPY ? resico_hv_floppy : resico_hv_disk, DISK, i);
			}
			tree->expandTree(p);
		};
		if (!gen2) disks(add(hw, "IDE-Controller 0", resico_hv_ctrl, IDE0), [](const hv::Disk& d) { return d.dev == "hda" || d.dev == "hdb"; });
		if (!gen2) disks(add(hw, "IDE-Controller 1", resico_hv_ctrl, IDE1), [](const hv::Disk& d) { return d.dev == "hdc" || d.dev == "hdd"; });
		bool scsi = scsiWanted || gen2, rest = false;
		for (auto& d : now.disks) { scsi = scsi || d.bus == "scsi"; rest = rest || (d.bus != "scsi" && d.bus != "ide" && d.bus != "fdc"); }
		if (scsi) disks(add(hw, "SCSI-Controller", resico_hv_ctrl, SCSI), [](const hv::Disk& d) { return d.bus == "scsi"; });
		if (rest) disks(add(hw, "Weitere Controller", resico_hv_ctrl, OTHERBUS), [](const hv::Disk& d) { return d.bus != "scsi" && d.bus != "ide" && d.bus != "fdc"; });
		for (int i = 0; i < (int)now.nics.size(); i++) add(hw, std::string(now.nics[i].legacy() ? "Ältere Netzwerkkarte (" : "Netzwerkkarte (") + netName(now.nics[i]) + ")", resico_hv_nic, NIC, i);
		for (int i = 0; i < 2; i++) add(hw, "COM " + std::to_string(i + 1) + " (" + comText(now.com[i]) + ")", resico_hv_ctrl, COM, i);
		disks(hw, [](const hv::Disk& d) { return d.bus == "fdc"; });
		add(hw, "Anzeige und Ton (" + std::string(now.display == "vnc" ? "VNC" : now.display == "spice" ? "SPICE" : now.display.empty() ? "Keine" : now.display) + (now.sound ? ", Ton" : "") + ")", resico_hv_connect, DISPLAY);
		FXTreeItem* m = add(NULL, "Verwaltung", resico_hv_settings, HEADING, 1);
		add(m, "Name", resico_hv_name, NAME);
		add(m, "Integrationsdienste", resico_hv_integration, INTEGRATION);
		add(m, "Speicherort der " + wordSnapshot() + "dateien", resico_hv_snap, SNAPDIR);
		add(m, "Automatische Startaktion", resico_hv_autostart, AUTOSTART);
		add(m, "Automatische Stoppaktion", resico_hv_off, AUTOSTOP);
		tree->expandTree(hw);
		tree->expandTree(m);
	}
	static std::string comText(const hv::Com& c) { return c.type == hv::Com::NONE ? "Keiner" : c.type == hv::Com::PIPE ? c.target.substr(c.target.rfind('/') + 1) : c.type == hv::Com::TCP ? c.target : "anderer Typ"; }
	static std::string netName(const hv::Nic& n) { return !n.network.empty() ? n.network : !n.bridge.empty() ? "Bridge " + n.bridge : "Nicht verbunden"; }

	void change() {
		FXTreeItem* i = tree->getCurrentItem();
		if (!i || i == shownItem) return;
		if (take && !take()) { FXTreeItem* b = shownItem; tree->killSelection(); tree->setCurrentItem(b); tree->selectItem(b); return; }
		const Ref r = refs[i];
		later(r.page, r.index);        // der Baum arbeitet noch mit seinen Einträgen
	}
	void reselect(Page p, int i) { take = nullptr; fill(); select(find(p, i)); }
	// Aus einer Schaltfläche der Seite heraus: Sie wird dabei gelöscht, also erst danach
	void later(Page p, int i) { getApp()->removeChore(pending, 0); pending = on([=] { pending = NULL; reselect(p, i); }, SEL_CHORE); getApp()->addChore(pending, 0); }
	void rebuild() { const Ref r = refs[shownItem]; reselect(r.page, r.index); }

	bool apply() {
		if (take && !take()) return false;
		if (!fail(hv::check(now, h.virt->hostMemory))) return false;
		if (!fail(hv::checkName(now.name))) return false;
		std::string e;
		const bool run = vm.phase == hv::RUNNING || vm.phase == hv::PAUSED;
		if (!work(this, "Die Einstellungen werden übernommen...", [&] { return h.virt->save(old, now, run, e); })) return fail("Die Einstellungen konnten nicht übernommen werden.\n\n" + e);
		hv::Config c;
		if (h.virt->config(vm.id, c, e)) old = now = c;
		scsiWanted = false;
		saved = true;
		return true;
	}

	void addDisk(const std::string& bus, int controller, hv::Disk::Kind kind) {
		hv::Disk d;
		d.kind = kind;
		d.bus = bus;
		d.dev = hv::freeDev(now, bus, controller);
		if (d.dev.empty()) { fail("An diesem Controller ist kein Platz mehr frei."); return; }
		now.disks.push_back(d);
		later(DISK, (int)now.disks.size() - 1);
	}
	void controllerPage(const std::string& bus, int n) {
		wrapped(right, "Wählen Sie den Typ des Laufwerks aus, das an den Controller angeschlossen werden\nsoll, und klicken Sie auf \"Hinzufügen\".");
		mmc::List* l = listBox(right, 100, { { "Laufwerk", 300 } });
		l->appendItem("Festplatte", NULL, ic(resico_hv_disk));
		l->appendItem("DVD-Laufwerk", NULL, ic(resico_hv_dvd));
		l->selectRow(0);
		FXButton* b = button(right, "&Hinzufügen", [=] { addDisk(bus, n, l->currentRow() == 1 ? hv::Disk::DVD : hv::Disk::HARD); }, LAYOUT_RIGHT);
		if (bus == "scsi") wrapped(right, "Laufwerke am SCSI-Controller sind schneller, brauchen im Gast aber einen virtio-Treiber.\nLinux bringt ihn mit. Von diesem Controller aus kann der Computer auch starten.");
		setOn(l, off); setOn(b, off);
	}

	void showItem(FXTreeItem* item) {
		shownItem = item;
		take = nullptr;
		while (right->getFirst()) delete right->getFirst();
		const Ref r = refs[item];
		std::string t = item->getText().text();
		const size_t p = t.find(" (");
		caption->setText(fx(p == std::string::npos ? t : t.substr(0, p)));
		caption->setIcon(item->getOpenIcon());
		bool always = false;                 // auch im Betrieb änderbar
		page(r, always);
		if (!off && !always) for (FXWindow* c = right->getFirst(); c; c = c->getNext()) setOn(c, false);
		hint->setText(off || always ? " " : "Diese Einstellungen können nur geändert werden, wenn der virtuelle Computer\nausgeschaltet ist.");
		right->create();
		right->recalc();
		right->layout();
	}

	void page(const Ref& r, bool& always) {
		switch (r.page) {
		case HEADING: wrapped(right, "Wählen Sie links eine Einstellung aus."); always = true; break;
		case ADD: {
			wrapped(right, "Wählen Sie die Geräte aus, die hinzugefügt werden sollen, und klicken Sie auf\n\"Hinzufügen\".");
			mmc::List* l = listBox(right, 130, { { "Gerät", 300 } });
			l->appendItem("SCSI-Controller", NULL, ic(resico_hv_ctrl));
			l->appendItem("Netzwerkkarte", NULL, ic(resico_hv_nic));
			if (now.generation == 1) {
				l->appendItem("Ältere Netzwerkkarte", NULL, ic(resico_hv_nic));
				l->appendItem("Diskettenlaufwerk", NULL, ic(resico_hv_floppy));
			}
			l->appendItem("Gemeinsame Festplatte für mehrere Computer", NULL, ic(resico_hv_disk));
			const int share = l->getNumItems() - 1;
			l->selectRow(1);
			button(right, "&Hinzufügen", [=] {
				const int k = l->currentRow();
				if (k == share) {
					if (ice2kui::question(this, MBOX_OK_CANCEL, TITLE, "Der Assistent legt eine gemeinsame Festplatte an oder hängt eine vorhandene an diesen\nvirtuellen Computer. Weitere Computer können Sie jederzeit später anhängen.\n\nDieses Fenster wird geschlossen und der Assistent geöffnet. Änderungen, die Sie hier noch nicht\nübernommen haben, gehen verloren.") == MBOX_CLICKED_OK) { g_sharedWanted = true; finish(false); }
					return;
				}
				if (k == 0) { scsiWanted = true; later(SCSI, 0); }
				else if (k == 1 || k == 2) { hv::Nic n; n.model = k == 1 ? "virtio" : "e1000"; now.nics.push_back(n); later(NIC, (int)now.nics.size() - 1); }
				else if (k == 3) addDisk("fdc", 0, hv::Disk::FLOPPY);
			}, LAYOUT_RIGHT);
			wrapped(right, "Festplatten und DVD-Laufwerke fügen Sie beim jeweiligen Controller hinzu.");
			break;
		}
		case BIOS: {
			wrapped(right, "Startreihenfolge: Legen Sie fest, in welcher Reihenfolge der Computer die Geräte\nnach einem Betriebssystem absucht.");
			FXHorizontalFrame* f = row(right);
			mmc::List* l = listBox(f, 120, { { "Gerät", 240 } }, LAYOUT_FIX_WIDTH);
			l->getParent()->setWidth(260);
			auto put = [=](int sel) { l->clearItems(); for (auto& b : now.boot) l->appendItem(b == "cdrom" ? "CD" : b == "hd" ? "Festplatte" : b == "network" ? "Netzwerkkarte" : "Diskette"); l->selectRow(sel); };
			FXVerticalFrame* v = new FXVerticalFrame(f, PACK_UNIFORM_WIDTH, 0,0,0,0, 0,0,0,0, 0,6);
			auto move = [=](int by) { const int i = l->currentRow(), j = i + by; if (i < 0 || j < 0 || j >= (int)now.boot.size()) return; std::swap(now.boot[i], now.boot[j]); put(j); };
			button(v, "Nach &oben", [=] { move(-1); });
			button(v, "Nach &unten", [=] { move(1); });
			put(0);
			break;
		}
		case SECURITY: {
			FXVerticalFrame* g = group(right, "Sicherer Start");
			FXCheckButton* sb = new FXCheckButton(g, "&Sicheren Start aktivieren (Secure Boot)");
			sb->setCheck(now.secureBoot);
			wrapped(g, "Es startet dann nur ein Betriebssystem, das Microsoft signiert hat. Windows und die\ngroßen Linux-Distributionen sind das. Nach einer Änderung vergisst der Computer seine\nUEFI-Einträge und sucht das Betriebssystem neu.");
			g = group(right, "Verschlüsselungsunterstützung");
			FXCheckButton* t = new FXCheckButton(g, "&Trusted Platform Module aktivieren (TPM 2.0)");
			t->setCheck(now.tpm);
			wrapped(g, "Windows 11 verlangt es. Auf dem Server ist dafür das Paket swtpm-tools nötig.\nBeim Entfernen gehen darin gespeicherte Schlüssel verloren, zum Beispiel von BitLocker.");
			take = [=] {
				std::string o;
				if (t->getCheck() && !now.tpm && h.backend->run({ "sh", "-c", "command -v swtpm_setup" }, o, o, NULL) != 0) return fail("Auf dem Server fehlt das Paket swtpm-tools. Installieren Sie es mit:\nsudo apt install swtpm swtpm-tools");
				now.secureBoot = sb->getCheck(); now.tpm = t->getCheck();
				return true;
			};
			break;
		}
		case COM: {
			const int k = r.index;
			wrapped(right, "Über den COM-Anschluss erreichen Sie die serielle Konsole des Gastbetriebssystems.");
			FXRadioButton* a = new FXRadioButton(right, "&Keiner");
			FXRadioButton* b = new FXRadioButton(right, "&Benannte Pipe (Socket-Datei auf dem Server):");
			FXTextField* p = field(right, now.com[k].type == hv::Com::PIPE ? now.com[k].target : "/run/ice2k-com-" + vm.id.substr(0, 8) + "-" + std::to_string(k + 1));
			FXRadioButton* c = new FXRadioButton(right, "&Netzwerk (Telnet), Adresse:Anschluss:");
			FXTextField* n = field(right, now.com[k].type == hv::Com::TCP ? now.com[k].target : "127.0.0.1:" + std::to_string(4555 + k));
			wrapped(right, "Verbinden: socat -,raw,echo=0 UNIX-CONNECT:<Datei>  oder  telnet <Adresse> <Anschluss>\nTelnet ist unverschlüsselt und ohne Kennwort. Mit 127.0.0.1 erreicht den Anschluss nur\nder Server selbst.");
			const bool other = now.com[k].type == hv::Com::OTHER;
			FXRadioButton* x = other ? new FXRadioButton(right, "So &lassen, wie ihn ein anderes Programm angelegt hat (" + fx(now.com[k].target) + ")") : NULL;
			(now.com[k].type == hv::Com::PIPE ? b : now.com[k].type == hv::Com::TCP ? c : x ? x : a)->setCheck(TRUE);
			std::vector<FXRadioButton*> all = { a, b, c };
			if (x) all.push_back(x);
			auto sync = [=] { setOn(p, b->getCheck()); setOn(n, c->getCheck()); };
			radios(all, sync);
			sync();
			take = [=] {
				if (x && x->getCheck()) return true;
				hv::Com v;
				if (b->getCheck()) { v.type = hv::Com::PIPE; v.target = trimmed(p->getText()); }
				if (c->getCheck()) { v.type = hv::Com::TCP; v.target = trimmed(n->getText()); }
				hv::Config t;
				t.com[k] = v;
				if (!fail(hv::check(t, 0))) return false;
				now.com[k] = v;
				return true;
			};
			break;
		}
		case MEMORY: {
			wrapped(right, "Geben Sie an, wie viel Arbeitsspeicher diesem virtuellen Computer zugewiesen wird.");
			FXHorizontalFrame* f = row(right);
			label(f, "&RAM beim Start:", 110);
			FXTextField* m = field(f, std::to_string(now.memory), 8);
			label(f, "MB");
			if (h.virt->hostMemory) label(f, "(Der Server hat " + fx(std::to_string(h.virt->hostMemory)) + " MB.)");
			FXVerticalFrame* g = group(right, "Dynamischer Arbeitsspeicher");
			FXCheckButton* dy = new FXCheckButton(g, "&Dynamischen Arbeitsspeicher aktivieren");
			dy->setCheck(now.dynamic);
			FXVerticalFrame* in = new FXVerticalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0, 0,4);
			auto num = [&](const char* t, long v, const char* u) { FXHorizontalFrame* l = row(in); label(l, t, 130); FXTextField* x = field(l, std::to_string(v), 8); label(l, u); return x; };
			FXTextField* lo = num("&Minimaler RAM:", now.dynamic ? now.minMemory : std::min(512L, now.memory), "MB");
			FXTextField* hi = num("Ma&ximaler RAM:", now.dynamic ? now.maxMemory : now.memory * 2, "MB");
			FXTextField* bu = num("&Puffer:", now.buffer, "Prozent bleiben im Gast frei");
			setOn(in, now.dynamic);
			dy->setTarget(on([=] { setOn(in, dy->getCheck()); }));
			wrapped(g, "Der Server teilt laufend so viel zu, wie der Gast braucht. Der Gast braucht dafür den\nBalloon-Treiber; Linux bringt ihn mit, für Windows liegt er auf der CD \"virtio-win\".");
			take = [=] {
				hv::Config c;
				c.memory = atol(m->getText().text());
				c.dynamic = dy->getCheck();
				if (c.dynamic) { c.minMemory = atol(lo->getText().text()); c.maxMemory = atol(hi->getText().text()); c.buffer = atoi(bu->getText().text()); }
				if (!fail(hv::check(c, h.virt->hostMemory))) return false;
				now.memory = c.memory; now.dynamic = c.dynamic;
				if (c.dynamic) { now.minMemory = c.minMemory; now.maxMemory = c.maxMemory; now.buffer = c.buffer; }
				return true;
			};
			break;
		}
		case CPU: {
			wrapped(right, "Sie können die Anzahl der virtuellen Prozessoren an die des Servers anpassen.");
			FXHorizontalFrame* f = row(right);
			label(f, "&Anzahl virtueller Prozessoren:");
			FXSpinner* s = new FXSpinner(f, 4, NULL, 0, FIELD | SPIN_NORMAL | LAYOUT_CENTER_Y);
			s->setRange(1, std::max(now.cpus, h.virt->hostCpus));
			s->setValue(now.cpus);
			wrapped(right, "Der Server hat " + fx(std::to_string(h.virt->hostCpus)) + " logische Prozessoren.");
			take = [=] { now.cpus = s->getValue(); return true; };
			break;
		}
		case IDE0: controllerPage("ide", 0); break;
		case IDE1: controllerPage("ide", 1); break;
		case SCSI: controllerPage("scsi", 0); break;
		case OTHERBUS: wrapped(right, "Diese Laufwerke hat ein anderes Programm angelegt. Sie können hier bearbeitet und\nentfernt werden."); break;
		case DISK: diskPage(r.index, always); break;
		case NIC: nicPage(r.index, always); break;
		case NAME: {
			always = true;
			text(right, "&Name:");
			FXTextField* n = field(right, now.name);
			text(right, "N&otizen:");
			FXPacker* f = new FXPacker(right, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
			FXText* o = new FXText(f, NULL, 0, TEXT_WORDWRAP | LAYOUT_FILL_X | LAYOUT_FILL_Y);
			o->setText(fx(now.notes));
			take = [=] { const std::string v = trimmed(n->getText()); if (!fail(hv::checkName(v))) return false; now.name = v; now.notes = trimmed(o->getText()); return true; };
			break;
		}
		case INTEGRATION: {
			wrapped(right, "Wählen Sie die Dienste aus, die der Server diesem virtuellen Computer anbieten soll.");
			FXCheckButton* a = new FXCheckButton(right, "&Gastagent (Herunterfahren, IP-Adressen, Datenaustausch)");
			a->setCheck(now.agent);
			wrapped(right, "Im Gast muss dafür das Paket qemu-guest-agent installiert sein.")->setPadLeft(20);
			FXCheckButton* l = new FXCheckButton(right, "&Uhr in Ortszeit stellen (für Windows-Gäste)");
			l->setCheck(now.localtime);
			take = [=] { now.agent = a->getCheck(); now.localtime = l->getCheck(); return true; };
			break;
		}
		case SNAPDIR: wrapped(right, fx(wordSnapshot(true)) + " liegen in den Festplattendateien selbst (Format qcow2). Ein eigener\nSpeicherort ist deshalb nicht nötig."); always = true; break;
		case AUTOSTART: {
			always = true;
			wrapped(right, "Welche automatische Startaktion soll ausgeführt werden, wenn der Server hochfährt?");
			FXRadioButton* a = new FXRadioButton(right, "&Keine Aktion");
			FXRadioButton* b = new FXRadioButton(right, "Diesen virtuellen Computer immer &automatisch starten");
			(now.autostart ? b : a)->setCheck(TRUE);
			radios({ a, b });
			take = [=] { now.autostart = b->getCheck(); return true; };
			break;
		}
		case DISPLAY: {
			wrapped(right, "Legen Sie fest, wie das Verbindungsfenster an das Bild kommt.");
			FXRadioButton* a = new FXRadioButton(right, "&VNC");
			wrapped(right, "Nur das Bild. Genügsam und überall vorhanden.")->setPadLeft(20);
			FXRadioButton* b = new FXRadioButton(right, "&SPICE");
			wrapped(right, "Bild und Ton. QEMU braucht dafür auf dem Server unter Debian das Paket\nqemu-system-modules-spice.")->setPadLeft(20);
			const bool other = now.display != "vnc" && now.display != "spice";
			FXRadioButton* x = other ? new FXRadioButton(right, now.display.empty() ? "&Keine Anzeige" : "So &lassen (" + fx(now.display) + ")") : NULL;
			(x ? x : now.display == "spice" ? b : a)->setCheck(TRUE);
			std::vector<FXRadioButton*> all = { a, b };
			if (x) all.push_back(x);
			radios(all);
			FXVerticalFrame* g = group(right, "Ton");
			FXCheckButton* s = new FXCheckButton(g, "Virtuelle Soundkarte &hinzufügen");
			s->setCheck(now.sound);
			wrapped(g, "Zu hören ist der Ton im Verbindungsfenster, und nur mit SPICE. Windows ab Vista und\nLinux erkennen die Karte (Intel HD Audio) ohne weiteren Treiber.");
			take = [=] {
				const std::string v = x && x->getCheck() ? now.display : b->getCheck() ? "spice" : "vnc";
				std::string o;
				if (v == "spice" && now.display != "spice" && h.backend->run({ "sh", "-c", "virsh domcapabilities | grep -q '<value>spice</value>'" }, o, o, NULL) != 0) return fail("QEMU kann auf diesem Server kein SPICE. Installieren Sie es unter Debian mit:\nsudo apt install qemu-system-modules-spice");
				if (s->getCheck() && v != "spice" && !now.sound && ice2kui::question(this, MBOX_YES_NO, TITLE, "Über VNC ist der Ton nicht zu hören. Soll die Anzeige auf SPICE umgestellt werden?") == MBOX_CLICKED_YES) { b->setCheck(TRUE); a->setCheck(FALSE); if (x) x->setCheck(FALSE); return take(); }
				now.display = v;
				now.sound = s->getCheck();
				return true;
			};
			break;
		}
		case AUTOSTOP: {
			always = true;
			wrapped(right, "Welche automatische Stoppaktion soll dieser virtuelle Computer ausführen, wenn der\nServer heruntergefahren wird?");
			std::vector<FXRadioButton*> all;
			for (const char* t : { "&Vorgabe des Servers (Dienst libvirt-guests)", "&Zustand des virtuellen Computers speichern", "Virtuellen Computer &ausschalten", "&Gastbetriebssystem herunterfahren" }) all.push_back(new FXRadioButton(right, t));
			all[now.stop]->setCheck(TRUE);
			radios(all);
			wrapped(right, "Zum Speichern muss auf der Festplatte so viel Platz frei sein, wie der Computer\nArbeitsspeicher hat. Reagiert das Gastbetriebssystem zwei Minuten lang nicht auf das\nHerunterfahren, wird es stattdessen gespeichert.");
			take = [=] { for (int i = 0; i < 4; i++) if (all[i]->getCheck()) now.stop = (hv::Config::Stop)i; return true; };
			break;
		}
		}
	}

	void diskPage(int i, bool& always) {
		hv::Disk& d = now.disks[i];
		if (d.kind != hv::Disk::HARD) {
			const bool dvd = d.kind == hv::Disk::DVD;
			always = d.node >= 0 && vm.phase != hv::SAVED;       // Medien lassen sich im Betrieb wechseln
			wrapped(right, dvd ? "Wählen Sie das Medium aus, das mit dem virtuellen CD/DVD-Laufwerk verwendet wird." : "Wählen Sie die virtuelle Diskette aus.");
			FXRadioButton* none = new FXRadioButton(right, "&Keine");
			FXRadioButton* file = new FXRadioButton(right, "&Abbilddatei:");
			FXVerticalFrame* f = new FXVerticalFrame(right, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,0);
			const bool phys = d.path == "/dev/sr0";
			FXTextField* p = pathRow(*this, f, h, NULL, phys ? "" : d.path, dvd ? ISOS : FLOPPIES);
			std::vector<FXRadioButton*> all = { none, file };
			FXRadioButton* real = dvd ? new FXRadioButton(right, "&Physisches CD/DVD-Laufwerk des Servers (/dev/sr0)") : NULL;
			if (real) all.push_back(real);
			(d.path.empty() ? none : phys ? real : file)->setCheck(TRUE);
			auto sync = [=] { setOn(f, file->getCheck()); };
			radios(all, sync);
			sync();
			FXButton* rm = button(right, "&Entfernen", [=] { now.disks.erase(now.disks.begin() + i); later(ADD, 0); }, LAYOUT_RIGHT);
			setOn(rm, off);
			take = [=] {
				std::string n = none->getCheck() ? "" : real && real->getCheck() ? "/dev/sr0" : trimmed(p->getText());
				if (!none->getCheck() && n != now.disks[i].path && !readableIso(*this, h, n)) return false;
				now.disks[i].path = n;
				return true;
			};
			return;
		}
		wrapped(right, "Sie können ändern, wie diese virtuelle Festplatte angeschlossen ist. Enthält sie ein\nBetriebssystem, startet der Computer danach womöglich nicht mehr.");
		FXHorizontalFrame* r = row(right);
		label(r, "&Controller:", 80);
		FXListBox* c = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y);
		// Der jetzige Platz und alle, an denen noch einer frei ist
		std::vector<std::pair<std::string, std::string> > places;
		auto offer = [&](const char* t, const std::string& bus, int n, bool here) { const std::string dev = here ? d.dev : hv::freeDev(now, bus, n); if (dev.empty()) return; c->appendItem(FXString(t)); places.emplace_back(bus, dev); if (here) c->setCurrentItem(c->getNumItems() - 1); };
		offer("IDE-Controller 0", "ide", 0, d.dev == "hda" || d.dev == "hdb");
		offer("IDE-Controller 1", "ide", 1, d.dev == "hdc" || d.dev == "hdd");
		offer("SCSI-Controller", "scsi", 0, d.bus == "scsi");
		if (d.bus != "ide" && d.bus != "scsi") offer(d.bus.c_str(), d.bus, 0, true);
		c->setNumVisible(c->getNumItems());
		text(right, "&Virtuelle Festplattendatei:");
		FXTextField* p = pathRow(*this, right, h, NULL, d.path, DISKS);
		r = row(right, LAYOUT_RIGHT | PACK_UNIFORM_WIDTH);
		button(r, "&Neu...", [=] { std::string n; if (newDiskWizard(this, h, n)) p->setText(fx(n)); });
		button(r, "&Bearbeiten...", [=] { editDiskWizard(this, h, trimmed(p->getText())); });
		button(r, "&Überprüfen...", [=] { inspectDisk(this, h, trimmed(p->getText())); });
		wrapped(right, "\"Entfernen\" trennt die Festplatte vom virtuellen Computer. Die Datei bleibt erhalten.");
		button(right, "&Entfernen", [=] { now.disks.erase(now.disks.begin() + i); later(ADD, 0); }, LAYOUT_RIGHT);
		take = [=] {
			const std::string n = trimmed(p->getText());
			if (off && n != now.disks[i].path && !readableIso(*this, h, n)) return false;
			if (off && n.empty()) return fail("Geben Sie eine Festplattendatei an, oder entfernen Sie die Festplatte.");
			now.disks[i].path = n;
			now.disks[i].bus = places[c->getCurrentItem()].first;
			now.disks[i].dev = places[c->getCurrentItem()].second;
			return true;
		};
	}

	void nicPage(int i, bool& always) {
		hv::Nic& n = now.nics[i];
		// Das Kabel lässt sich im Betrieb umstecken, die Karte selbst nicht tauschen
		const bool run = !off && n.node >= 0 && vm.phase != hv::SAVED;
		always = run;
		wrapped(right, "Geben Sie die Konfiguration der Netzwerkkarte an, oder entfernen Sie sie.");
		FXHorizontalFrame* r = row(right);
		label(r, "&Netzwerk:", 80);
		FXListBox* l = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_CENTER_Y | LAYOUT_FILL_X);
		std::vector<std::pair<std::string, std::string> > all = { { "", "" } };
		for (auto& x : nets) all.emplace_back(x.name, "");
		for (auto& x : ifs) if (x.bridge) all.emplace_back("", x.name);
		if (std::find(all.begin(), all.end(), std::make_pair(n.network, n.bridge)) == all.end()) all.emplace_back(n.network, n.bridge);
		for (auto& a : all) { hv::Nic t; t.network = a.first; t.bridge = a.second; l->appendItem(fx(netName(t))); if (a.first == n.network && a.second == n.bridge) l->setCurrentItem(l->getNumItems() - 1); }
		l->setNumVisible(std::min(10, l->getNumItems()));
		r = row(right);
		FXCheckButton* vl = new FXCheckButton(r, "&VLAN-ID verwenden:", NULL, 0, CHECKBUTTON_NORMAL | LAYOUT_CENTER_Y);
		FXTextField* vid = field(r, n.vlan ? std::to_string(n.vlan) : "", 6);
		label(r, "(1 bis 4094, braucht libvirt ab 11.0)");
		vl->setCheck(n.vlan != 0);
		setOn(vid, n.vlan != 0);
		vl->setTarget(on([=] { setOn(vid, vl->getCheck()); }));
		FXVerticalFrame* g = group(right, "MAC-Adresse");
		FXRadioButton* dyn = new FXRadioButton(g, "&Dynamisch");
		FXRadioButton* fix = new FXRadioButton(g, "&Statisch:");
		FXTextField* mac = field(g, n.mac, 20);
		(n.mac.empty() ? dyn : fix)->setCheck(TRUE);
		setOn(mac, !n.mac.empty());
		radios({ dyn, fix }, [=] { setOn(mac, fix->getCheck()); });
		wrapped(right, n.legacy() ? "Diese Karte erkennen auch Betriebssysteme ohne virtio-Treiber. Sie ist langsamer." : "Im Gast ist ein virtio-Treiber nötig. Linux bringt ihn mit; für Windows gibt es ihn auf der\nCD \"virtio-win\". Ohne Treiber nehmen Sie die ältere Netzwerkkarte.");
		FXButton* rm = button(right, "&Entfernen", [=] { now.nics.erase(now.nics.begin() + i); later(ADD, 0); }, LAYOUT_RIGHT);
		if (run) { setOn(g, false); setOn(rm, false); }
		take = [=] {
			const int id = vl->getCheck() ? atoi(vid->getText().text()) : 0;
			if (vl->getCheck() && (id < 1 || id > 4094)) return fail("Die VLAN-ID muss zwischen 1 und 4094 liegen.");
			if (run) {
				now.nics[i].network = all[l->getCurrentItem()].first;
				now.nics[i].bridge = all[l->getCurrentItem()].second;
				now.nics[i].vlan = id;
				return true;
			}
			std::string m = fix->getCheck() ? trimmed(mac->getText()) : "";
			for (char& c : m) c = c == '-' ? ':' : (char)tolower(c);
			unsigned b[6]; char x;
			if (fix->getCheck() && (m.size() != 17 || sscanf(m.c_str(), "%2x:%2x:%2x:%2x:%2x:%2x%c", b, b+1, b+2, b+3, b+4, b+5, &x) != 6 || (b[0] & 1))) return fail("Geben Sie eine gültige MAC-Adresse ein, zum Beispiel 52:54:00:12:34:56.");
			if (!fix->getCheck() && !now.nics[i].mac.empty()) { const std::string model = now.nics[i].model; now.nics[i] = hv::Nic(); now.nics[i].model = model; }   // neue Karte, neue Adresse
			else now.nics[i].mac = m;
			now.nics[i].network = all[l->getCurrentItem()].first;
			now.nics[i].bridge = all[l->getCurrentItem()].second;
			now.nics[i].vlan = id;
			return true;
		};
	}
};
}

bool vmSettings(FXWindow* owner, Host& h, const hv::Vm& vm) {
	if (!h.virt) return pveSettings(owner, h, vm);
	hv::Config c;
	std::string e;
	if (!h.virt->config(vm.id, c, e)) { fail(owner, "Die Einstellungen konnten nicht gelesen werden.", e); return false; }
	Settings s(owner, h, vm, c);
	s.execute(PLACEMENT_OWNER);
	return s.saved;
}

// ---------------------------------------------------------------------
// Manager für virtuelle Netzwerke
// ---------------------------------------------------------------------
void networkManager(FXWindow* owner, Host& h) {
	const bool sw = ice2kedition::tools() >= ice2kedition::Srv12;
	const FXString one = sw ? "Virtueller Switch" : "Virtuelles Netzwerk";
	Dlg d(owner, "Manager für " + fx(wordNetworks()) + " auf " + fx(h.server));
	std::vector<hv::Network> nets;
	std::vector<hv::Interface> ifs;
	h.virt->interfaces(ifs);
	std::string e;
	if (!h.virt->networks(nets, e)) { fail(owner, "Die Netzwerke konnten nicht gelesen werden.", e); return; }
	FXHorizontalFrame* b = d.buttons();
	d.button(b, "Schließen", [&] { d.finish(true); });
	FXHorizontalFrame* f = new FXHorizontalFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,700,390, 0,0,0,0, 10,0);
	FXPacker* t = new FXPacker(f, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FIX_WIDTH | LAYOUT_FILL_Y, 0,0,220,0, 0,0,0,0);
	FXTreeList* tree = new FXTreeList(t, NULL, 0, TREELIST_BROWSESELECT | LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXVerticalFrame* v = new FXVerticalFrame(f, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,7);
	FXHorizontalFrame* r = row(v);
	label(r, "&Name:", 70);
	FXTextField* name = field(r, "");
	FXVerticalFrame* g = group(v, "Verbindungstyp");
	FXRadioButton* ext = new FXRadioButton(g, "&Extern: mit dem Netz des Servers verbunden, über");
	FXListBox* card = new FXListBox(g, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FIX_WIDTH, 24,0,330,0);
	std::vector<std::string> cards;
	for (auto& i : ifs) { cards.push_back(i.bridge ? "bridge:" + i.name : i.name); card->appendItem((i.bridge ? "Bridge " : "Netzwerkkarte ") + fx(i.name)); }
	card->setNumVisible(std::max(1, std::min(8, (int)cards.size())));
	FXRadioButton* in = new FXRadioButton(g, "&Intern: Server und virtuelle Computer erreichen sich");
	FXRadioButton* priv = new FXRadioButton(g, "&Privat: nur die virtuellen Computer erreichen sich");
	FXRadioButton* nat = new FXRadioButton(g, "NA&T (Zusatz): wie intern, dazu Zugang nach außen über den Server");
	FXHorizontalFrame* a = row(v);
	label(a, "&Adresse des Servers:", 130);
	FXTextField* addr = field(a, "", 20);
	label(a, "z.B. 192.168.100.1/24");
	FXCheckButton* dhcp = new FXCheckButton(v, "Adressen über D&HCP verteilen (Zusatz)");
	FXLabel* note = wrapped(v, " \n \n ");
	r = row(v, LAYOUT_RIGHT | LAYOUT_BOTTOM | PACK_UNIFORM_WIDTH);
	int cur = -1;                              // -1: neues Netzwerk
	std::vector<FXTreeItem*> items;
	FXTreeItem* fresh = NULL;
	auto type = [&] { return ext->getCheck() ? hv::Network::EXTERNAL : in->getCheck() ? hv::Network::INTERNAL : nat->getCheck() ? hv::Network::NAT : hv::Network::PRIVATE; };
	auto sync = [&] {
		setOn(card, ext->getCheck());
		const bool ip = in->getCheck() || nat->getCheck();
		setOn(a, ip); setOn(dhcp, ip);
		const std::string c = ext->getCheck() && card->getNumItems() ? cards[card->getCurrentItem()] : "";
		note->setText(ext->getCheck() && c.compare(0, 7, "bridge:") != 0 ? "Über eine Netzwerkkarte erreichen sich der Server selbst und seine virtuellen Computer\nnicht direkt. Brauchen Sie das, richten Sie auf dem Server eine Bridge ein, und wählen\nSie diese hier aus." : " \n \n ");
	};
	auto load = [&](int i) {
		cur = i;
		hv::Network n;
		if (i >= 0) n = nets[i]; else { n.name = sw ? "Neuer virtueller Switch" : "Neues virtuelles Netzwerk"; n.type = cards.empty() ? hv::Network::PRIVATE : hv::Network::EXTERNAL; n.address = "192.168.100.1/24"; if (!cards.empty()) n.device = cards[0]; }
		name->setText(fx(n.name));
		setOn(name, i < 0);                    // Der Name ist zugleich die Kennung in den Computern
		for (FXRadioButton* x : { ext, in, priv, nat }) x->setCheck(FALSE);
		(n.type == hv::Network::EXTERNAL ? ext : n.type == hv::Network::INTERNAL ? in : n.type == hv::Network::NAT ? nat : priv)->setCheck(TRUE);
		for (int k = 0; k < (int)cards.size(); k++) if (cards[k] == n.device || cards[k] == "bridge:" + n.device) card->setCurrentItem(k);
		addr->setText(fx(n.address));
		dhcp->setCheck(n.dhcp);
		sync();
		if (n.type == hv::Network::OTHER_TYPE) note->setText("Dieses Netzwerk hat eine Betriebsart, die hier nicht vorkommt. Beim Übernehmen\nginge sie verloren.");
	};
	auto fillTree = [&](const std::string& sel) {
		tree->clearItems();
		items.clear();
		FXTreeItem* root = tree->appendItem(NULL, sw ? "Virtuelle Switches" : "Virtuelle Netzwerke", icon(d.getApp(), resico_hv_net), icon(d.getApp(), resico_hv_net));
		fresh = tree->appendItem(root, sw ? "Neuer virtueller Switch" : "Neues virtuelles Netzwerk", icon(d.getApp(), resico_hv_add), icon(d.getApp(), resico_hv_add));
		int k = -1;
		for (int i = 0; i < (int)nets.size(); i++) { items.push_back(tree->appendItem(root, fx(nets[i].name) + (nets[i].active ? "" : " (beendet)"), icon(d.getApp(), resico_hv_net), icon(d.getApp(), resico_hv_net))); if (nets[i].name == sel) k = i; }
		tree->expandTree(root);
		FXTreeItem* c = k < 0 ? fresh : items[k];
		tree->setCurrentItem(c);
		tree->selectItem(c);
		load(k);
	};
	FXButton* del = d.button(r, "&Entfernen", [&] {
		if (cur < 0 || ice2kui::question(&d, MBOX_YES_NO, TITLE, "Möchten Sie \"%s\" wirklich entfernen?\n\nVirtuelle Computer, die daran angeschlossen sind, starten danach nicht mehr, bis Sie ihre\nNetzwerkkarte neu verbinden.", nets[cur].name.c_str()) != MBOX_CLICKED_YES) return;
		if (!h.virt->removeNetwork(nets[cur], e)) fail(&d, "Das Netzwerk konnte nicht entfernt werden.", e);
		h.virt->networks(nets, e);
		fillTree("");
	});
	(void)del;
	d.button(r, "Ü&bernehmen", [&] {
		hv::Network n;
		n.name = trimmed(name->getText());
		n.type = type();
		if (n.type == hv::Network::EXTERNAL && card->getNumItems()) n.device = cards[card->getCurrentItem()];
		if (n.type == hv::Network::INTERNAL || n.type == hv::Network::NAT) { n.address = trimmed(addr->getText()); n.dhcp = dhcp->getCheck(); }
		if (!d.fail(hv::check(n))) return;
		if (cur < 0) for (auto& x : nets) if (x.name == n.name) { d.fail("Diesen Namen gibt es bereits."); return; }
		if (cur >= 0 && nets[cur].active && ice2kui::question(&d, MBOX_YES_NO, TITLE, "Das Netzwerk wird neu gestartet. Laufende virtuelle Computer verlieren dabei ihre\nVerbindung, bis sie aus- und wieder eingeschaltet werden.\n\nMöchten Sie fortfahren?") != MBOX_CLICKED_YES) return;
		if (!work(&d, "Das Netzwerk wird eingerichtet...", [&] { return h.virt->saveNetwork(cur < 0 ? NULL : &nets[cur], n, e); })) fail(&d, "Die Änderungen konnten nicht übernommen werden.", e);
		std::string x;
		h.virt->networks(nets, x);
		fillTree(n.name);
	});
	d.radios({ ext, in, priv, nat }, sync);
	card->setTarget(d.on(sync));
	tree->setTarget(d.on([&] { FXTreeItem* c = tree->getCurrentItem(); int k = -1; for (int i = 0; i < (int)items.size(); i++) if (items[i] == c) k = i; load(k); }, SEL_CHANGED));
	if (cards.empty()) setOn(ext, false);
	fillTree("");
	d.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// Hyper-V-Einstellungen, Export, Import
// ---------------------------------------------------------------------
bool hostSettings(FXWindow* owner, Host& h) {
	Dlg d(owner, "Hyper-V-Einstellungen für " + fx(h.server));
	FXTextField* p;
	d.okCancel([&] {
		std::string v = trimmed(p->getText()), o, e;
		while (v.size() > 1 && v.back() == '/') v.pop_back();
		if (!d.fail(hv::checkPath(v))) return false;
		if (h.backend->run({ "test", "-d", v }, o, o, NULL) != 0) return d.fail("Den Ordner \"" + v + "\" gibt es auf " + h.server + " nicht.");
		const std::string t = "# Hyper-V-Manager (ice2k)\ndisks=" + v + "\n";
		if (h.backend->run({ "sh", "-c", "mkdir -p /etc/ice2k && cat > /etc/ice2k/hvmgr.conf && chmod 644 /etc/ice2k/hvmgr.conf", "sh" }, o, e, &t) != 0) return d.fail("Die Einstellungen konnten nicht gespeichert werden.\n\n" + e);
		h.disks = v;
		return true;
	});
	FXVerticalFrame* g = group(&d, "Virtuelle Festplatten");
	text(g, "&Standardordner zum Speichern virtueller Festplattendateien:");
	p = field(g, h.disks, 56);
	g = group(&d, "Virtuelle Computer");
	text(g, "Die Beschreibungen der virtuellen Computer verwaltet libvirt unter /etc/libvirt/qemu.");
	g = group(&d, "Server");
	text(g, "Virtualisierung: " + FXString(h.virt->kvm ? "KVM (durch den Prozessor beschleunigt)" : "nur Emulation, KVM steht nicht zur Verfügung"));
	text(g, "Prozessoren: " + fx(std::to_string(h.virt->hostCpus)) + ", Arbeitsspeicher: " + fx(std::to_string(h.virt->hostMemory)) + " MB");
	d.focus(p);
	return d.execute(PLACEMENT_OWNER);
}

bool exportDialog(FXWindow* owner, Host& h, const hv::Vm& vm) {
	Dlg d(owner, "Virtuellen Computer exportieren");
	FXTextField* p;
	std::string dir;
	d.okCancel([&] {
		std::string o;
		dir = trimmed(p->getText());
		if (dir.empty() || dir[0] != '/' || h.backend->run({ "test", "-d", dir }, o, o, NULL) != 0) return d.fail("Geben Sie einen vorhandenen Ordner auf " + h.server + " an.");
		return true;
	});
	text(&d, "Geben Sie an, wo die Dateien gespeichert werden sollen. Darin entsteht ein Ordner mit\ndem Namen des virtuellen Computers. " + fx(wordSnapshot(true)) + " werden nicht mit übernommen.");
	FXHorizontalFrame* r = row(&d);
	label(r, "&Ort:");
	p = field(r, "", 46);
	d.button(r, "&Durchsuchen...", [&] { browseDir(&d, p); });
	d.focus(p);
	if (!d.execute(PLACEMENT_OWNER)) return false;
	std::string e;
	if (!work(owner, "\"" + fx(vm.name) + "\" wird exportiert...", [&] { return h.virt->exportTo(vm, dir, e); })) { fail(owner, "Der virtuelle Computer konnte nicht exportiert werden.", e); return false; }
	information(owner, MBOX_OK, TITLE, "\"%s\" wurde nach %s exportiert.", vm.name.c_str(), (dir + "/" + vm.name).c_str());
	return true;
}

// ---------------------------------------------------------------------
// Verschieben (Proxmox)
// ---------------------------------------------------------------------
class MoveDlg : public Dlg {
	FXDECLARE(MoveDlg)
	hv::Proxmox* p = NULL;
	hv::Vm vm;
	std::string job, noun;                // "Verschieben" oder "Klonen"
	FXLabel *line, *time_, *hint;
	FXProgressBar* bar;
	FXButton *stop, *close_;
	const time_t began = ::time(NULL);
	int bad = 0;
protected:
	MoveDlg() : Dlg(NULL, "") {}
public:
	hv::MoveStatus s;
	enum { ID_TICK = Dlg::ID_LAST };
	MoveDlg(FXWindow* owner, hv::Proxmox* b, const hv::Vm& v, const std::string& what, const std::string& j, bool copy = false) : Dlg(owner, copy ? "Virtuellen Computer klonen" : "Virtuellen Computer verschieben"), p(b), vm(v), job(j), noun(copy ? "Klonen" : "Verschieben") {
		FXHorizontalFrame* r = buttons();
		stop = button(r, "&Abbrechen", [this] {
			if (ice2kui::question(this, MBOX_YES_NO, TITLE, "Soll das %s abgebrochen werden?\n\n%s", noun.c_str(), noun == "Klonen" ? "Proxmox löscht dann die unfertige Kopie. Das Original bleibt unverändert." : "Der virtuelle Computer bleibt dann, wo er ist.") != MBOX_CLICKED_YES) return;
			std::string e;
			if (!work(this, fx("Das " + noun + " wird abgebrochen..."), [&] { return p->cancelMove(vm, job, e); })) ::fail(this, "Das " + noun + " ließ sich nicht abbrechen.", e);
		});
		close_ = button(r, "&Schließen", [this] { finish(true); }, BUTTON_DEFAULT);
		text(this, fx(what));
		bar = new FXProgressBar(this, NULL, 0, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,20);
		bar->setTotal(100);
		line = new FXLabel(this, " ", NULL, JUSTIFY_LEFT | LAYOUT_FIX_WIDTH, 0,0,520,0, 0,0,1,1);
		time_ = text(this, " ");
		hint = text(this, fx("Das " + noun + " läuft auf dem Server weiter, auch wenn Sie dieses Fenster schließen."));
	}
	virtual ~MoveDlg() { getApp()->removeTimeout(this, ID_TICK); }
	virtual void create() { Dlg::create(); getApp()->addTimeout(this, ID_TICK, 500); }
	long onTick(FXObject*, FXSelector, void*) {
		if (g_busy) { getApp()->addTimeout(this, ID_TICK, 500); return 1; }
		std::string e;
		if (p->moveStatus(job, s, e)) bad = 0; else if (++bad > 10) { hint->setText("Der Server antwortet nicht mehr. Den Stand zeigt die Oberfläche von Proxmox."); return 1; }
		std::string t = s.line;
		if (t.size() > 90) t = t.substr(0, 87) + "...";
		line->setText(t.empty() ? FXString(" ") : fx(t));
		if (s.percent >= 0) bar->setProgress(s.percent);
		const long n = (long)(::time(NULL) - began);
		time_->setText(FXStringFormat("Vergangen: %ld:%02ld:%02ld", n / 3600, n / 60 % 60, n % 60));
		if (!s.done) { getApp()->addTimeout(this, ID_TICK, 1500); return 1; }
		stop->disable();
		hint->setText(fx("Das " + noun + (s.ok ? " ist abgeschlossen." : " ist fehlgeschlagen.")));
		if (s.ok) p->endMove(job);
		else ::fail(this, "\"" + vm.name + (noun == "Klonen" ? "\" konnte nicht geklont werden." : "\" konnte nicht verschoben werden."), s.error);
		return 1;
	}
};
FXDEFMAP(MoveDlg) MoveMap[] = { FXMAPFUNC(SEL_TIMEOUT, MoveDlg::ID_TICK, MoveDlg::onTick) };
FXIMPLEMENT(MoveDlg, Dlg, MoveMap, ARRAYNUMBER(MoveMap))

bool watchClone(FXWindow* owner, hv::Proxmox* p, const hv::Vm& vm, const std::string& what, const std::string& job) {
	MoveDlg d(owner, p, vm, what, job, true);
	d.execute(PLACEMENT_OWNER);
	return d.s.ok;
}

bool moveVm(FXWindow* owner, Host& h, const hv::Vm& vm, std::string& id) {
	hv::Proxmox* px = dynamic_cast<hv::Proxmox*>(h.backend);
	hv::MoveInfo m;
	std::string e;
	if (!px) return false;
	if (!work(owner, "Die Ziele werden ermittelt...", [&] { return px->moveInfo(vm, m, e); })) { fail(owner, "Der virtuelle Computer kann nicht verschoben werden.", e); return false; }
	const bool live = vm.phase == hv::RUNNING || vm.phase == hv::PAUSED;
	bool any = false;
	for (auto& t : m.targets) any = any || t.why.empty();
	Wizard08 w(owner, "Assistent zum Verschieben von \"" + fx(vm.name) + "\"", icon(owner->getApp(), resico_hv_head), 720, 400);
	w.onlyAtEnd = true;
	std::vector<hv::Storage> st;
	std::string stNode;
	FXListBox* where;
	mmc::List* nodes;
	std::vector<FXCheckButton*> disks;
	FXCheckButton* keep;
	FXLabel *sum, *note;
	FXSwitcher* sw;

	FXVerticalFrame* p = w.page("Verschiebungstyp auswählen");
	FXRadioButton* host = new FXRadioButton(p, "Virtuellen &Computer verschieben");
	wrapped(p, live ? "      Auf einen anderen Knoten des Clusters, im laufenden Betrieb (Livemigration)." : "      Auf einen anderen Knoten des Clusters.");
	if (m.targets.empty()) wrapped(p, "      Nicht möglich: Dieser Cluster hat nur einen Knoten.");
	else if (!any) wrapped(p, "      Nicht möglich: Zurzeit kommt kein anderer Knoten in Frage.");
	FXRadioButton* store = new FXRadioButton(p, "&Speicher des virtuellen Computers verschieben");
	wrapped(p, "      Die virtuellen Festplatten wandern auf einen anderen Speicher. Der Knoten bleibt\n      derselbe, auch das geht im laufenden Betrieb.");
	w.radios({ host, store });
	(any ? host : store)->setCheck(TRUE);
	if (!any) setOn(host, false);
	if (m.disks.empty()) setOn(store, false);
	w.leave([&] {
		if (host->getCheck() && !m.blockers.empty()) { std::string b; for (auto& x : m.blockers) b += "\n- " + x; return w.fail("Auf einen anderen Knoten geht es so nicht:\n" + b); }
		return (host->getCheck() && any) || (store->getCheck() && !m.disks.empty()) || w.fail("Für diesen virtuellen Computer gibt es nichts zu verschieben.");
	});

	auto loadStorages = [&](const std::string& node) {
		if (stNode == node) return true;
		if (!work(&w, "Die Speicher werden ermittelt...", [&] { return px->storages(node, st, e); })) return w.fail("Die Speicher von " + node + " konnten nicht gelesen werden.\n\n" + e);
		stNode = node;
		return true;
	};
	auto target = [&] { const int r = nodes->currentRow(); return r < 0 ? hv::MoveTarget() : m.targets[r]; };

	p = w.page("Was und wohin");
	sw = new FXSwitcher(p, LAYOUT_FILL_X | LAYOUT_FIX_HEIGHT, 0,0,0,150, 0,0,0,0);
	FXVerticalFrame* a = new FXVerticalFrame(sw, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,4);
	text(a, "&Zielknoten:");
	nodes = listBox(a, 0, { { "Knoten", 130 }, { "Status", 300 } });
	for (auto& t : m.targets) nodes->appendItem(fx(t.node + "\t" + (!t.why.empty() ? "Nicht möglich: " + t.why : t.missing.empty() ? "Bereit" : "Bereit, Zielspeicher nötig (dort fehlt " + t.missing + ")")), icon(w.getApp(), resico_hv_server), icon(w.getApp(), resico_hv_server));
	for (int i = (int)m.targets.size() - 1; i >= 0; i--) if (m.targets[i].why.empty()) nodes->selectRow(i);
	FXVerticalFrame* b = new FXVerticalFrame(sw, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0, 0,2);
	text(b, "Virtuelle Festplatten:");
	for (auto& d : m.disks) { disks.push_back(new FXCheckButton(b, fx(d.key + ": " + d.volume + (d.size > 0 ? ", " + gb(d.size) : "")))); disks.back()->setCheck(TRUE); }
	text(p, "Z&ielspeicher:");
	where = new FXListBox(p, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	keep = new FXCheckButton(p, "&Original nach dem Kopieren behalten (als unbenutzte Festplatte)");
	note = wrapped(p, " \n ");
	auto fillStorages = [&] {
		const bool mv = host->getCheck();
		where->clearItems();
		if (mv) where->appendItem("Wie bisher (gleichnamiger Speicher)");
		for (auto& s : st) where->appendItem(fx(s.id + "  (" + s.type + (s.shared ? ", gemeinsam genutzt" : "") + ", " + gb(s.free) + " frei)"));
		where->setNumVisible(std::max(1, std::min(10, where->getNumItems())));
		if (!mv) for (size_t i = 0; i < st.size(); i++) if (st[i].id != m.disks[0].storage) { where->setCurrentItem((FXint)i); break; }
	};
	auto onNode = [&] {
		const hv::MoveTarget t = target();
		if (!host->getCheck() || t.node.empty() || !t.why.empty()) return;
		if (loadStorages(t.node)) fillStorages();
		if (!t.missing.empty() && where->getNumItems() > 1) where->setCurrentItem(1);
	};
	nodes->setTarget(w.on(onNode, SEL_COMMAND));
	w.entering([&] {
		const bool mv = host->getCheck();
		sw->setCurrent(mv ? 0 : 1);
		if (mv) { keep->hide(); onNode(); } else { keep->show(); if (loadStorages(vm.node)) fillStorages(); }
		note->setText(mv && !m.local.empty() ? "Die Festplatten liegen auf lokalem Speicher und werden mit kopiert. Das kann je nach\nGröße lange dauern." : mv ? "Die Festplatten liegen auf gemeinsamem Speicher. Nur der Arbeitsspeicher wird übertragen." : " \n ");
		p->recalc();
	});
	auto storage = [&]() -> std::string { const int i = where->getCurrentItem() - (host->getCheck() ? 1 : 0); return i < 0 || i >= (int)st.size() ? "" : st[i].id; };
	hv::Move mv;
	w.leave([&] {
		mv = hv::Move();
		mv.live = live;
		mv.storage = storage();
		double need = 0;
		if (host->getCheck()) {
			const hv::MoveTarget t = target();
			if (t.node.empty()) return w.fail("Wählen Sie einen Zielknoten aus.");
			if (!t.why.empty()) return w.fail(t.node + " kommt nicht in Frage: " + t.why);
			if (!t.missing.empty() && mv.storage.empty()) return w.fail("Auf " + t.node + " fehlt der Speicher " + t.missing + ". Wählen Sie einen Zielspeicher aus.");
			mv.node = t.node;
			mv.localDisks = !m.local.empty() || !mv.storage.empty();
			return true;
		}
		if (mv.storage.empty()) return w.fail("Wählen Sie einen Zielspeicher aus.");
		for (size_t i = 0; i < disks.size(); i++) if (disks[i]->getCheck() && m.disks[i].storage != mv.storage) { mv.disks.push_back(m.disks[i].key); need += m.disks[i].size; }
		if (mv.disks.empty()) return w.fail("Es ist keine Festplatte ausgewählt, die nicht schon auf " + mv.storage + " liegt.");
		mv.keep = keep->getCheck();
		for (auto& s : st) if (s.id == mv.storage && need > s.free) return ice2kui::question(&w, MBOX_YES_NO, TITLE, "Auf %s sind nur %s frei, die Festplatten fassen zusammen %s.\n\nDas reicht nur, wenn sie nicht voll belegt sind. Möchten Sie fortfahren?", s.id.c_str(), gb(s.free).c_str(), gb(need).c_str()) == MBOX_CLICKED_YES;
		return true;
	});
	p = w.page("Zusammenfassung");
	sum = wrapped(p, " \n \n \n \n ");
	w.entering([&] {
		std::string t;
		if (!mv.node.empty()) t = "Virtueller Computer: " + vm.name + "\nVon Knoten: " + vm.node + "\nNach Knoten: " + mv.node + "\nSpeicher: " + (mv.storage.empty() ? "wie bisher" : mv.storage) + "\nArt: " + (live ? "im laufenden Betrieb" : "ausgeschaltet");
		else { std::string d; for (auto& x : mv.disks) d += (d.empty() ? "" : ", ") + x; t = "Virtueller Computer: " + vm.name + "\nFestplatten: " + d + "\nNach Speicher: " + mv.storage + "\nOriginal: " + (mv.keep ? "wird behalten" : "wird nach dem Kopieren gelöscht") + "\nArt: " + (live ? "im laufenden Betrieb" : "ausgeschaltet"); }
		sum->setText(fx(t + "\n\nKlicken Sie auf \"Fertig stellen\", um zu beginnen."));
	});
	if (!w.execute(PLACEMENT_OWNER)) return false;
	std::string job;
	if (!work(owner, "Das Verschieben wird gestartet...", [&] { return px->startMove(vm, mv, job, e); })) { fail(owner, "Das Verschieben konnte nicht gestartet werden.", e); return false; }
	MoveDlg d(owner, px, vm, mv.node.empty() ? "Die Festplatten von \"" + vm.name + "\" werden nach " + mv.storage + " verschoben." : "\"" + vm.name + "\" wird von " + vm.node + " nach " + mv.node + " verschoben.", job);
	d.execute(PLACEMENT_OWNER);
	if (d.s.ok && !mv.node.empty()) id = mv.node + vm.id.substr(vm.id.find('/'));
	return true;
}

bool importDialog(FXWindow* owner, Host& h) {
	Dlg d(owner, "Virtuellen Computer importieren");
	FXTextField* p;
	FXRadioButton *same, *fresh;
	d.okCancel([&] {
		std::string e, dir = trimmed(p->getText());
		while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
		if (dir.empty() || dir[0] != '/') return d.fail("Geben Sie den Ordner mit dem exportierten virtuellen Computer an.");
		const bool id = fresh->getCheck();
		if (!work(&d, "Der virtuelle Computer wird importiert...", [&] { return h.virt->importFrom(dir, id, h.disks, e); })) { fail(&d, "Der virtuelle Computer konnte nicht importiert werden.", e); return false; }
		return true;
	});
	text(&d, "Geben Sie den Ordner an, in dem der exportierte virtuelle Computer liegt. Importieren\nSie nur Computer aus einer Quelle, der Sie vertrauen.");
	FXHorizontalFrame* r = row(&d);
	label(r, "&Ort:");
	p = field(r, "", 46);
	d.button(r, "&Durchsuchen...", [&] { browseDir(&d, p); });
	FXVerticalFrame* g = group(&d, "Einstellungen");
	same = new FXRadioButton(g, "Virtuellen Computer &verschieben oder wiederherstellen (vorhandene Kennung verwenden)");
	fresh = new FXRadioButton(g, "Virtuellen Computer &kopieren (neue eindeutige Kennung erstellen)");
	fresh->setCheck(TRUE);
	d.radios({ same, fresh });
	text(&d, "Die Festplatten werden nach " + fx(h.disks) + " kopiert.");
	d.focus(p);
	return d.execute(PLACEMENT_OWNER);
}
