// shareddisk.cpp -- Assistent für gemeinsame Festplatten
//
// Hängt dieselbe Festplatte an mehrere virtuelle Computer, für Cluster mit
// gemeinsamem Speicher. Die Oberfläche von Proxmox kann das nicht.
#include "hvdialogs.h"
#include "hvparts.h"
#include "res/foxres.h"
#include "../common/ui/wizard08.h"

#include <set>

bool g_sharedWanted = false;

static std::string number(const hv::Vm& v) { return v.id.substr(v.id.find('/') + 1); }

bool sharedDiskWizard(FXWindow* owner, Host& h, const std::vector<hv::Vm>& all, const std::vector<hv::Vm>& pre) {
	hv::Proxmox* p = dynamic_cast<hv::Proxmox*>(h.backend);
	struct Found { std::string volume, text; bool mine; std::string serial, node; size_t have; };   // mine: schon gemeinsam; have: wie viele der gewählten sie haben
	std::vector<FXCheckButton*> box;
	std::vector<hv::Vm> vms;
	std::vector<hv::Storage> stores, everywhere;   // everywhere: kennen alle beteiligten Knoten als gemeinsam
	std::vector<hv::Lun> luns;
	std::vector<Found> found;
	hv::SharedDisk d;
	std::string running;                     // eingeschaltete, jeder in eigener Zeile
	std::string loaded, where, lunFail;      // lunFail: warum sich die LUNs nicht lesen ließen
	d.serial = std::string(hv::SHARED) + hv::randomPassword().substr(0, 8);

	const std::string mySerial = d.serial;
	Wizard08 w(owner, "Assistent für gemeinsame Festplatten", icon(owner->getApp(), resico_hv_head), 720, 440);
	w.onlyAtEnd = true;

	FXVerticalFrame* g = w.page("Vorbemerkungen");
	wrapped(g, "Dieser Assistent richtet eine Festplatte ein, die mehrere virtuelle Computer zugleich\nbenutzen dürfen. Das brauchen Cluster, zum Beispiel der ausfallsichere Dateiserver.\n\nSie können mit einem virtuellen Computer anfangen und weitere später anhängen: Starten Sie\ndazu den Assistenten noch einmal, und wählen Sie \"Vorhandene gemeinsame Festplatte\".");
	wrapped(g, "Auf eine gemeinsame Festplatte gehört ein Clusterdateisystem wie OCFS2. NTFS, ext4, XFS\nund btrfs gehen dabei kaputt, auch wenn nur ein Computer schreibt.");
	wrapped(g, p ? "Die virtuellen Computer sollten auf verschiedenen Knoten laufen, sonst fallen beim Ausfall\neines Knotens alle zugleich aus. Dafür muss der Speicher auf allen Knoten verfügbar sein\n(SAN mit LVM, Ceph, NFS)."
	             : "Alle virtuellen Computer laufen hier auf einem Server. Das eignet sich zum Ausprobieren.\nFällt der Server aus, fallen alle zugleich aus.");
	wrapped(g, fx(wordSnapshot(true) + " und Sicherungen von " + (p ? "Proxmox" : "QEMU/KVM") + " schließen die gemeinsame Festplatte nicht ein.\nSichern Sie ihre Dateien aus einem der virtuellen Computer heraus."));

	g = w.page("Virtuelle Computer");
	wrapped(g, "Welche virtuellen Computer bekommen die Festplatte? Einer genügt, weitere können Sie\nspäter anhängen.");
	FXPacker* f = new FXPacker(g, FRAME_SUNKEN | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	FXScrollWindow* sc = new FXScrollWindow(f, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	FXVerticalFrame* in = new FXVerticalFrame(sc, LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 6,6,6,6, 0,2);
	in->setBackColor(FXRGB(255, 255, 255));
	sc->setBackColor(FXRGB(255, 255, 255));
	for (auto& v : all) {
		FXCheckButton* b = new FXCheckButton(in, fx(v.name + (p ? "   (Nummer " + number(v) + ", Knoten " + v.node + ", " : "   (") + hv::phaseText(v.phase) + ")"));
		b->setBackColor(FXRGB(255, 255, 255));
		for (auto& x : pre) if (x.id == v.id) b->setCheck(TRUE);
		box.push_back(b);
	}
	w.leave([&] {
		vms.clear();
		std::set<std::string> nodes;
		std::string on;
		for (size_t i = 0; i < all.size(); i++) if (box[i]->getCheck()) { vms.push_back(all[i]); nodes.insert(all[i].node); if (all[i].phase != hv::OFF) on += "\n- " + all[i].name; }
		if (vms.empty()) return w.fail("Wählen Sie mindestens einen virtuellen Computer aus.");
		running = on;
		where = p && nodes.size() < vms.size() ? "Mindestens zwei liegen auf demselben Knoten" : "";
		if (!where.empty() && ice2kui::question(&w, MBOX_YES_NO, TITLE, "%s", "Mindestens zwei dieser virtuellen Computer liegen auf demselben Knoten. Fällt er aus, sind\nbeide weg.\n\nZum Ausprobieren ist das in Ordnung. Sonst verschieben Sie vorher einen davon mit\n\"Im Cluster verschieben...\".\n\nMöchten Sie trotzdem fortfahren?") != MBOX_CLICKED_YES) return false;
		return true;
	});

	g = w.page("Festplatte");
	FXRadioButton* rNew = new FXRadioButton(g, "&Neue Festplatte anlegen");
	FXVerticalFrame* fn = new FXVerticalFrame(g, LAYOUT_FILL_X, 0,0,0,0, 20,0,0,6, 0,6);
	FXHorizontalFrame* r = row(fn);
	FXListBox* store = NULL;
	FXTextField *file = NULL, *size;
	if (p) { label(r, "&Speicher:", 90); store = new FXListBox(r, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X); }
	else { label(r, "&Datei:", 90); file = field(r, h.disks + "/gemeinsam.raw"); }
	r = row(fn);
	label(r, "&Größe:", 90);
	size = field(r, "100", 8);
	label(r, "GB");
	FXRadioButton* rOld = new FXRadioButton(g, "&Vorhandene gemeinsame Festplatte, oder eine Festplatte der gewählten Computer");
	FXListBox* old = new FXListBox(g, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_FIX_X, 20);
	FXRadioButton* rLun = new FXRadioButton(g, "&LUN oder Festplatte des Servers direkt verwenden");
	FXListBox* lun = new FXListBox(g, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X | LAYOUT_FIX_X, 20);
	FXLabel* hint = wrapped(g, " \n \n ");
	rNew->setCheck(TRUE);
	auto sync = [&] {
		setOn(fn, rNew->getCheck()); setOn(old, rOld->getCheck()); setOn(lun, rLun->getCheck());
		hint->setText(rNew->getCheck() ? FXString(p && stores.empty() ? "Kein Speicher ist auf allen Knoten verfügbar. Nehmen Sie eine LUN, oder richten Sie in Proxmox\nunter Rechenzentrum, Speicher, das LVM auf dem SAN ein und haken Sie \"Gemeinsam genutzt\" an." : p ? "Die Festplatte entsteht im Format raw, qcow2 lässt sich nicht gemeinsam benutzen. Steht beim\nSpeicher nicht \"gemeinsam genutzt\", müssen alle beteiligten Computer auf demselben Knoten laufen." : "Die Datei wird sofort in voller Größe angelegt (Format raw).")
			: rOld->getCheck() ? FXString(found.empty() ? "Es gibt noch keine gemeinsame Festplatte, und keiner der gewählten Computer hat eine\npassende (SCSI-Anschluss, Format raw, nicht die mit dem Betriebssystem)." : "Die gewählten Computer bekommen diese Festplatte zusätzlich. Der Inhalt bleibt erhalten.")
			: !lunFail.empty() ? fx("Die LUNs konnten nicht gelesen werden: " + lunFail) : FXString(luns.empty() ? "Keine ganze, leere LUN ist auf allen Servern sichtbar. Platten, auf denen LVM, Partitionen\noder Dateisysteme liegen, stehen absichtlich nicht hier." : "Aufgeführt sind nur ganze, leere Platten und solche mit OCFS2, die alle Server sehen."));
	};
	w.radios({ rNew, rOld, rLun }, sync);
	auto load = [&](std::string& e) {
		std::set<std::string> nodes;
		found.clear(); stores.clear(); luns.clear(); lunFail.clear();
		std::set<std::string> seen;
		auto note = [&](const std::string& vol) { if (seen.insert(vol).second) return true; for (auto& x : found) if (x.volume == vol) x.have++; return false; };
		// Was alle gewählten schon haben, braucht niemand mehr anzuhängen
		auto clean = [&] { found.erase(std::remove_if(found.begin(), found.end(), [&](const Found& x) { return x.mine && x.have >= vms.size(); }), found.end()); };
		if (!p) {
			for (auto& v : vms) {
				hv::Config c;
				if (!h.virt->config(v.id, c, e)) return false;
				bool system = true;              // die erste Festplatte ist die mit dem Betriebssystem
				for (auto& k : c.disks) if (k.kind == hv::Disk::HARD) {
					if (!(system && !k.shared) && k.bus == "scsi" && !k.path.empty() && note(k.path)) found.push_back({ k.path, v.name + ": " + k.path + (k.shared ? "  (schon gemeinsam)" : ""), k.shared, k.serial, "", 1 });
					system = false;
				}
			}
			for (auto& v : all) if (std::none_of(vms.begin(), vms.end(), [&](const hv::Vm& x) { return x.id == v.id; })) {
				hv::Config c;
				if (!h.virt->config(v.id, c, e)) return false;
				for (auto& k : c.disks) if (k.kind == hv::Disk::HARD && k.shared && k.bus == "scsi" && !k.path.empty() && seen.insert(k.path).second) found.push_back({ k.path, v.name + ": " + k.path + "  (schon gemeinsam)", true, k.serial, "", 0 });
			}
			clean();
			h.virt->luns(luns, lunFail);
			return true;
		}
		for (auto& v : vms) {
			hv::PveConf c;
			nodes.insert(v.node);
			if (!p->conf(v, c, e)) return false;
			const hv::PveProp bo(c.count("boot") ? c["boot"] : "");
			const std::string starts = ";" + bo.get("order") + ";" + (c.count("bootdisk") ? c["bootdisk"] : "") + ";";
			for (auto& x : c) if (hv::isDisk(x.first) && x.first.compare(0, 4, "scsi") == 0) {
				if (starts.find(";" + x.first + ";") != std::string::npos) continue;      // Betriebssystem
				const hv::PveProp k(x.second);
				const std::string vol = k.get("");
				const bool mine = hv::isShared(k);
				if (k.get("media") == "cdrom" || vol.find("qcow2") != std::string::npos || k.get("format") == "qcow2" || vol.find("cloudinit") != std::string::npos || !note(vol)) continue;
				found.push_back({ vol, v.name + ", " + x.first + ": " + vol + (k.get("size").empty() ? "" : ", " + k.get("size")) + (mine ? "  (schon gemeinsam)" : ""), mine, mine ? k.get("serial") : "", v.node, 1 });
			}
		}
		// Gemeinsame Festplatten der übrigen Computer im Cluster
		std::vector<hv::SharedUse> uses;
		if (!p->sharedDisks(uses, e)) return false;
		for (auto& u : uses) {
			const hv::PveProp k(u.prop);
			if (!seen.insert(k.get("")).second) continue;
			std::string name = "Nummer " + u.number;
			for (auto& v : all) if (number(v) == u.number) name = v.name;
			found.push_back({ k.get(""), name + ", " + u.key + ": " + k.get("") + (k.get("size").empty() ? "" : ", " + k.get("size")) + "  (schon gemeinsam)", true, k.get("serial"), u.node, 0 });
		}
		clean();
		bool first = true;
		for (auto& n : nodes) {
			std::vector<hv::Storage> s;
			std::vector<hv::Lun> l;
			if (!p->storages(n, s, e)) { e = n + ": " + e; return false; }
			std::string x;
			if (!p->luns(n, l, x)) lunFail = x;
			if (first) { stores = s; luns = l; }
			else {
				auto no = [&](const hv::Lun& a) { for (auto& b : l) if (b.path == a.path && b.size == a.size) return false; return true; };
				luns.erase(std::remove_if(luns.begin(), luns.end(), no), luns.end());
				auto gone = [&](const hv::Storage& a) { for (auto& b : s) if (b.id == a.id) return false; return true; };
				stores.erase(std::remove_if(stores.begin(), stores.end(), gone), stores.end());
			}
			first = false;
		}
		// Auf mehreren Knoten zählt nur Speicher, den Proxmox als gemeinsam kennt:
		// "local-lvm" heißt überall gleich und ist doch überall ein anderer
		everywhere = stores;
		everywhere.erase(std::remove_if(everywhere.begin(), everywhere.end(), [](const hv::Storage& a) { return !a.shared; }), everywhere.end());
		if (nodes.size() > 1) stores.erase(std::remove_if(stores.begin(), stores.end(), [](const hv::Storage& a) { return !a.shared; }), stores.end());
		return true;
	};
	w.entering([&] {
		std::string ids, e;
		for (auto& v : vms) ids += v.id + " ";
		if (ids == loaded) return;
		loaded = ids;
		if (!work(&w, "Speicher und Festplatten werden ermittelt...", [&] { return load(e); })) { ::fail(&w, "Die Speicher konnten nicht ermittelt werden.", e); loaded.clear(); }
		auto fill = [](FXListBox* l, const std::vector<std::string>& t) { l->clearItems(); for (auto& x : t) l->appendItem(fx(x)); l->setNumVisible(std::max(1, std::min(10, l->getNumItems()))); };
		std::vector<std::string> t;
		if (store) { for (auto& s : stores) t.push_back(s.id + "  (" + s.type + (s.shared ? ", gemeinsam genutzt" : "") + ", " + gb(s.free) + " frei)"); fill(store, t); }
		std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b) { return a.mine > b.mine; });
		t.clear(); for (auto& x : found) t.push_back(x.text); fill(old, t);
		t.clear(); for (auto& x : luns) t.push_back(gb(x.size) + (x.model.empty() ? "" : ", " + x.model) + ": " + x.path); fill(lun, t);
		sync();
	});
	w.leave([&] {
		d.volume.clear(); d.storage.clear(); d.gb = 0;
		d.serial = mySerial;
		if (rNew->getCheck()) {
			d.gb = atol(size->getText().text());
			if (p) {
				const int i = store->getCurrentItem();
				if (i < 0 || i >= (int)stores.size()) return w.fail("Es gibt keinen Speicher, den alle ausgewählten Computer erreichen.");
				d.storage = stores[i].id;
				if (d.gb >= 1 && d.gb * 1073741824.0 > stores[i].free) return w.fail("Auf " + d.storage + " sind nur " + gb(stores[i].free) + " frei.");
			} else {
				d.storage = trimmed(file->getText());
				if (!w.fail(hv::checkPath(d.storage))) return false;
				if (d.storage.size() > 6 && d.storage.substr(d.storage.size() - 6) == ".qcow2") return w.fail("qcow2 lässt sich nicht gemeinsam benutzen. Nennen Sie die Datei zum Beispiel \"gemeinsam.raw\".");
			}
			return (d.gb >= 1 && d.gb <= 131072) || w.fail("Die Größe muss zwischen 1 und 131072 GB liegen.");
		}
		const int i = rOld->getCheck() ? old->getCurrentItem() : lun->getCurrentItem();
		if (rOld->getCheck()) { if (i < 0 || i >= (int)found.size()) return w.fail("Es gibt keine passende Festplatte."); d.volume = found[i].volume;
			if (!found[i].serial.empty()) d.serial = found[i].serial;
			if (!found[i].mine && ice2kui::question(&w, MBOX_YES_NO, TITLE, "%s", ("Die Festplatte " + d.volume + " benutzt bisher nur ein Computer.\n\nLiegt darauf schon etwas anderes als OCFS2, zum Beispiel NTFS oder ext4, gehen die Daten\nbeim gemeinsamen Benutzen kaputt.\n\nMöchten Sie sie trotzdem gemeinsam benutzen?").c_str()) != MBOX_CLICKED_YES) return false;
		}
		else { if (i < 0 || i >= (int)luns.size()) return w.fail("Es gibt keine passende LUN."); d.volume = luns[i].path; }
		// Lokaler Speicher heißt auf jedem Knoten gleich, ist aber ein anderer
		std::set<std::string> nodes;
		for (auto& v : vms) nodes.insert(v.node);
		if (rOld->getCheck()) nodes.insert(found[i].node);
		if (p && rOld->getCheck() && nodes.size() > 1 && d.volume[0] != '/') {
			bool ok = false;
			for (auto& s : everywhere) ok = ok || d.volume.compare(0, s.id.size() + 1, s.id + ":") == 0;
			if (!ok) return w.fail("Diese Festplatte liegt auf einem Speicher, den nicht alle beteiligten Knoten haben (" + d.volume.substr(0, d.volume.find(':')) + ").\n\nVerschieben Sie sie zuerst mit \"Im Cluster verschieben...\" auf gemeinsamen Speicher.");
		}
		return true;
	});

	g = w.page("Zusammenfassung");
	wrapped(g, "Der Assistent hat alle Angaben. \"Fertig stellen\" hängt die Festplatte an.");
	mmc::List* s = summary(g);
	w.entering([&] {
		s->clearItems();
		auto line = [&](const std::string& a, const std::string& b) { s->appendItem(fx(a + "\t" + b)); };
		for (size_t i = 0; i < vms.size(); i++) line(i ? "" : "Virtuelle Computer", vms[i].name + (p ? " (Knoten " + vms[i].node + ")" : ""));
		line("Festplatte", d.volume.empty() ? "Neu, " + std::to_string(d.gb) + " GB, " + (p ? "Speicher " : "") + d.storage : d.volume);
		line("Anschluss", "SCSI, Format raw, ohne Zwischenspeicher");
		line("Seriennummer", d.serial);
		if (!running.empty()) line("Hinweis", "Laufende Computer danach aus- und einschalten");
		line("Sicherung durch " + std::string(p ? "Proxmox" : "den Server"), "Ausgeschlossen");
	});
	bool changed = false;
	w.finishing([&] {
		std::vector<std::string> done;
		std::string e;
		const bool ok = work(&w, "Die Festplatte wird angehängt...", [&] { return p ? p->share(vms, d, done, e) : h.virt->share(vms, d, done, e); });
		changed = changed || !done.empty();
		if (!ok) {
			::fail(&w, "Die Festplatte konnte nicht bei allen angehängt werden.", e + (done.empty() ? "" : "\n\nSchon angehängt bei: " + joined(done, ", ") + ".\nBeheben Sie die Ursache und drücken Sie noch einmal \"Fertig stellen\"."));
			return false;
		}
		ice2kui::information(&w, MBOX_OK, TITLE, "Die gemeinsame Festplatte ist angehängt:\n\n%s\n\nSeriennummer im Gast: %s\n\n%sWeitere Computer hängen Sie mit demselben Assistenten an (\"Vorhandene gemeinsame Festplatte\").\n\nFormatieren Sie die Festplatte nicht von Hand:\nDas übernimmt der Assistent für ausfallsichere Dateiserver.", d.volume.c_str(), d.serial.c_str(), running.empty() ? "" : ("Diese Computer laufen noch. Schalten Sie sie aus und wieder ein (ein Neustart im Gast genügt\nnicht), bevor ein zweiter Computer die Festplatte benutzt:" + running + "\n\n").c_str());
		return true;
	});
	w.execute(PLACEMENT_OWNER);
	return changed;
}
