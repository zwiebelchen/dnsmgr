// sandlg.cpp -- "Eigenschaften von MPIO" und NVMe over Fabrics, siehe sandlg.h
//
// Die Pfadliste folgt dem Register "MPIO" aus iscsicpl.dll (Server 2008 R2).
// Für NVMe over Fabrics gibt es kein Vorbild.

#include "sandlg.h"
#include "sancore.h"
#include "../mmc3/worker.h"
#include "../ui/dlg.h"

using namespace ice2kui;
using worker::str;
using worker::arr;
using worker::get;
namespace json = boost::json;

namespace san {

static int waiting(Dlg& d, disk::Runner run, const std::vector<std::string>& args, std::string& out) {
	out.clear();
	d.getApp()->beginWaitCursor();
	const int rc = run(args, out);
	d.getApp()->endWaitCursor();
	return rc;
}

// ---------------------------------------------------------------------
// MPIO
// ---------------------------------------------------------------------
static std::string policy(const std::string& s) { return s.rfind("round-robin", 0) == 0 ? "Roundrobin" : s.rfind("queue-length", 0) == 0 ? "Geringste Warteschlangentiefe" : s.rfind("service-time", 0) == 0 ? "Kürzeste Bearbeitungszeit" : s.empty() ? "" : "Herstellerspezifisch (" + s + ")"; }
static std::string about(const std::string& s) {
	return s.rfind("round-robin", 0) == 0 ? "Die Roundrobin-Richtlinie versucht, eingehende Anforderungen gleichmäßig auf alle Verarbeitungspfade zu verteilen."
	     : s.rfind("queue-length", 0) == 0 ? "Die Richtlinie \"Geringste Warteschlangentiefe\" kompensiert ungleichmäßige Lasten, indem mehr E/A-Anforderungen auf geringer belastete Verarbeitungspfade verteilt werden."
	     : s.rfind("service-time", 0) == 0 ? "Diese Richtlinie wählt den Pfad, der die Anforderung voraussichtlich am schnellsten bearbeitet. Sie ist die Vorgabe von multipath-tools." : "";
}

void mpioDialog(FXWindow* owner, disk::Runner run) {
	Dlg d(owner, "Eigenschaften von MPIO");
	std::string raw;
	const int rc = waiting(d, run, { "timeout", "15", "multipathd", "show", "maps", "json" }, raw);
	boost::system::error_code ec;
	const json::value v = json::parse(raw.substr(std::min(raw.size(), raw.find('{'))), ec);
	if (rc || ec || !v.is_object()) {
		mmc3::tell(owner, "MPIO", "Der Dienst multipathd antwortet nicht. Installieren Sie das Paket multipath-tools, und richten Sie /etc/multipath.conf nach den Angaben Ihres Speicherherstellers ein.");
		return;
	}
	const json::array& maps = arr(v, "maps");
	if (maps.empty()) { mmc3::tell(owner, "MPIO", "Es gibt keine Geräte mit mehreren Pfaden."); return; }
	text(&d, "&Geräte:");
	mmc::List* l = listBox(&d, 110, { { "Name", 110 }, { "Kennung", 260 }, { "Hersteller", 120 }, { "Pfade", 60 } });
	for (auto& m : maps) l->appendItem(fx(str(m, "name") + "\t" + str(m, "uuid") + "\t" + str(m, "vend") + " " + str(m, "prod") + "\t" + str(m, "paths")));
	text(&d, "Lastenausgleichsrichtlinie:");
	FXTextField* p = new FXTextField(&d, 40, NULL, 0, FIELD | TEXTFIELD_READONLY | LAYOUT_FILL_X);
	p->setBackColor(d.getApp()->getBaseColor());
	FXLabel* what = text(group(&d, "Beschreibung"), " \n ");
	text(&d, "Dieses Gerät hat folgende Pfade:");
	mmc::List* w = listBox(&d, 130, { { "Pfad-ID", 90 }, { "Status", 150 }, { "Gewichtung", 90 }, { "Adapter", 110 }, { "Prüfung", 110 } });
	auto show = [&] {
		const int i = l->currentRow();
		w->clearItems();
		if (i < 0 || i >= (int)maps.size()) return;
		const json::array& groups = arr(maps[i], "path_groups");
		const std::string sel = groups.empty() ? "" : str(groups[0], "selector");
		p->setText(fx(policy(sel) + (groups.size() > 1 ? ", " + std::to_string(groups.size()) + " Pfadgruppen" : "")));
		what->setText(mmc3::wrap(about(sel) + (groups.size() > 1 ? " Verwendet wird nur die aktive Gruppe; die anderen sind Standby." : ""), 520));
		for (auto& g : groups) for (auto& x : arr(g, "paths")) {
			const std::string chk = str(x, "chk_st"), st = str(g, "dm_st");
			w->appendItem(fx(str(x, "dev") + "\t" + (chk == "faulty" || chk == "shaky" ? "Fehler" : chk == "ghost" ? "Standby (Speicher)" : st == "active" ? "Aktiv" : "Standby") + "\t" + str(x, "pri") + "\t" + str(x, "host_adapter") + "\t" + str(x, "checker") + ": " + chk));
		}
		d.recalc();
	};
	l->setTarget(d.on(show, SEL_SELECTED));
	text(&d, "Die Richtlinie ändern Sie in /etc/multipath.conf, nach den Angaben des Speicherherstellers.");
	d.button(d.buttons(), "OK", [&] { d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	l->selectRow(0);
	show();
	d.execute(PLACEMENT_OWNER);
}

void devicesDialog(FXWindow* owner, disk::Runner run) {
	Dlg d(owner, "SAN-Datenträger");
	std::string raw;
	if (waiting(d, run, { "timeout", "15", "lsblk", "-J", "-b", "-o", "NAME,KNAME,PATH,TYPE,SIZE,TRAN,WWN,HCTL" }, raw)) { mmc3::fail(owner, "SAN-Datenträger", "Die Datenträger lassen sich nicht lesen."); return; }
	const auto all = disk::sanDevices(raw, run);
	if (all.empty()) { mmc3::tell(owner, "SAN-Datenträger", "An diesen Computer sind keine Datenträger aus einem SAN angeschlossen."); return; }
	mmc::List* l = listBox(&d, 260, { { "Gerät", 170 }, { "Art", 80 }, { "Anschluss", 80 }, { "Größe", 90 }, { "Kennung (WWN)", 230 }, { "Adresse", 90 } });
	for (auto& x : all) l->appendItem(fx(x.path + "\t" + (x.type == "disk" ? "Pfad" : x.type == "mpath" ? "Multipfad" : x.type == "part" ? "Partition" : x.type) + "\t" + (x.transport == "fc" ? "Fibre Channel" : x.transport == "iscsi" ? "iSCSI" : x.transport) + "\t" + disk::formatSize(x.size) + "\t" + x.wwid + "\t" + x.hctl));
	text(&d, "Diese Datenträger zeigt die Datenträgerverwaltung nicht zum Bearbeiten an, weil andere Server sie ebenfalls verwenden können.");
	d.button(d.buttons(), "OK", [&] { d.finish(true); }, BUTTON_DEFAULT | BUTTON_INITIAL);
	d.execute(PLACEMENT_OWNER);
}

// ---------------------------------------------------------------------
// NVMe over Fabrics
// ---------------------------------------------------------------------
static std::string nvmeState(const std::string& s) { return s == "live" ? "Verbunden" : s == "connecting" ? "Verbindung wird wiederhergestellt..." : s; }
static std::string anaState(const std::string& s) { return s == "optimized" ? "Aktiv" : s == "non-optimized" || s == "nonoptimized" ? "Standby" : s == "inaccessible" ? "Nicht verwendbar" : s; }

void nvmeDialog(FXWindow* owner, disk::Runner run) {
	Dlg d(owner, "Eigenschaften von NVMe over Fabrics");
	std::vector<disk::NvmePath> paths;
	std::vector<disk::NvmeTarget> found;
	std::vector<std::string> lastSearch;
	std::string raw, lastSource;

	d.button(d.buttons(), "OK", [&] { d.finish(true); }, BUTTON_DEFAULT);
	FXTabBook* t = new FXTabBook(&d, NULL, 0, TABBOOK_NORMAL | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 0,0,0,0);
	auto page = [&](const char* n) { new FXTabItem(t, n, NULL, TAB_TOP_NORMAL, 0,0,0,0, 8,8,2,2); return new FXVerticalFrame(t, FRAME_RAISED | FRAME_THICK | LAYOUT_FILL_X | LAYOUT_FILL_Y, 0,0,0,0, 10,10,10,10, 0,6); };
	FXVerticalFrame* v = page("Subsysteme");
	text(v, "Verbundene Subsysteme:");
	mmc::List* l = listBox(v, 190, { { "Subsystem (NQN)", 240 }, { "Pfad", 70 }, { "Transport", 70 }, { "Status", 90 }, { "Zugriff", 70 }, { "Adresse", 260 } });
	FXHorizontalFrame* b = row(v);
	text(v, "Name dieses Computers (Host-NQN), für die Freigabe auf dem Speicher:");
	FXTextField* host = new FXTextField(v, 60, NULL, 0, FIELD | TEXTFIELD_READONLY | LAYOUT_FILL_X);
	host->setBackColor(d.getApp()->getBaseColor());
	FXLabel* note = text(v, " ");

	auto refresh = [&] {
		paths.clear();
		l->clearItems();
		const bool ok = waiting(d, run, { "timeout", "15", "nvme", "list-subsys", "-o", "json" }, raw) == 0;
		if (ok) for (auto& q : disk::parseNvmePaths(raw)) if (q.transport != "pcie") {
			paths.push_back(q);
			l->appendItem(fx(q.nqn + "\t" + q.controller + "\t" + q.transport + "\t" + nvmeState(q.state) + "\t" + anaState(q.ana) + "\t" + q.address));
		}
		host->setText(waiting(d, run, { "cat", "/etc/nvme/hostnqn" }, raw) == 0 ? fx(raw).trim() : FXString("Nicht verfügbar"));
		note->setText(ok ? " " : "Das Paket nvme-cli ist nicht installiert.");
	};
	d.button(b, "&Zustand...", [&] {
		const int i = l->currentRow();
		if (i < 0 || i >= (int)paths.size()) { d.fail("Wählen Sie einen Pfad aus."); return; }
		const std::string c = paths[i].controller;
		if (c.rfind("nvme", 0) != 0 || !digits(c.substr(4))) return;
		if (waiting(d, run, { "timeout", "20", "nvme", "smart-log", "/dev/" + c, "-o", "json" }, raw)) { d.fail("Der Speicher liefert keine Zustandsdaten."); return; }
		boost::system::error_code ec;
		const json::value s = json::parse(raw, ec);
		if (ec) return;
		std::string o;
		for (auto& f : std::vector<std::pair<const char*, const char*> >{ { "critical_warning", "Warnungen" }, { "temperature", "Temperatur (Kelvin)" }, { "avail_spare", "Reserve (%)" }, { "percent_used", "Verbrauch (%)" }, { "media_errors", "Medienfehler" }, { "power_on_hours", "Betriebsstunden" } })
			if (!get(s, f.first).is_null()) o += std::string(f.second) + ": " + str(s, f.first) + "\n";
		mmc3::tell(&d, "Zustand von " + c, o.empty() ? "Keine Angaben." : o);
	});
	d.button(b, "&nvme-cli installieren...", [&] {
		const std::vector<std::string> sim = { "apt-get", "-s", "--no-remove", "install", "nvme-cli" };
		std::string plan;
		if (waiting(d, run, sim, plan)) { d.fail("Das Paket lässt sich nicht installieren. Prüfen Sie die Paketquellen."); return; }
		if (plan.find("\nInst ") == std::string::npos) { mmc3::tell(&d, "NVMe over Fabrics", "Das Paket ist schon installiert."); return; }
		if (!mmc3::ask(&d, "NVMe over Fabrics", "Möchten Sie das Paket nvme-cli installieren?")) return;
		if (waiting(d, run, { "env", "DEBIAN_FRONTEND=noninteractive", "apt-get", "-y", "--no-remove", "install", "nvme-cli" }, raw)) d.fail("Die Installation ist fehlgeschlagen.");
		refresh();
	});
	d.button(b, "&Aktualisieren", refresh);

	v = page("Verbinden");
	text(v, mmc3::wrap("Sucht auf einem Speicher nach Subsystemen. Verbinden Sie nur Subsysteme, die für diesen Computer freigegeben sind, und nur in einem eigenen, vertrauenswürdigen Netz: Verschlüsselung und Anmeldung richtet dieses Programm nicht ein.", 600));
	FXMatrix* m = new FXMatrix(v, 4, MATRIX_BY_COLUMNS | LAYOUT_FILL_X, 0,0,0,0, 0,0,0,0, 8,6);
	label(m, "&IP-Adresse:");
	FXTextField* addr = new FXTextField(m, 26, NULL, 0, FIELD);
	label(m, "&Port:");
	FXTextField* port = new FXTextField(m, 8, NULL, 0, FIELD);
	port->setText("4420");
	label(m, "&Transport:");
	FXListBox* tr = new FXListBox(m, NULL, 0, FIELD | LISTBOX_NORMAL | LAYOUT_FILL_X);
	tr->appendItem("TCP");
	tr->appendItem("RDMA");
	tr->setNumVisible(2);
	label(m, "&Quell-IP (wahlfrei):");
	FXTextField* src = new FXTextField(m, 26, NULL, 0, FIELD);
	b = row(v);
	mmc::List* g = listBox(v, 150, { { "Subsystem (NQN)", 330 }, { "Adresse", 160 }, { "Port", 60 }, { "Sicherheit", 180 } });
	auto query = [&] { return nvmeDiscover(tr->getCurrentItem() ? "rdma" : "tcp", trimmed(addr->getText()), trimmed(port->getText()), trimmed(src->getText())); };
	d.button(b, "&Suchen", [&] {
		const auto args = query();
		if (args.empty()) { d.fail("Geben Sie eine gültige IP-Adresse und einen Port an."); return; }
		g->clearItems();
		found.clear();
		lastSearch.clear();
		if (waiting(d, run, args, raw)) { d.fail("Der Speicher antwortet nicht. Prüfen Sie Netzwerk und Freigabe für diesen Computer."); return; }
		found = disk::parseNvmeDiscovery(raw);
		lastSearch = args;
		lastSource = trimmed(src->getText());
		for (auto& x : found) g->appendItem(fx(x.nqn + "\t" + x.address + "\t" + x.service + "\t" + (nvmeAllowed(x) ? "Keine" : x.security + " " + x.sectype)));
		if (found.empty()) mmc3::tell(&d, "NVMe over Fabrics", "Der Speicher bietet diesem Computer keine Subsysteme an.");
	});
	d.button(b, "&Verbinden...", [&] {
		const int i = g->currentRow();
		if (i < 0 || i >= (int)found.size() || lastSearch.empty() || query() != lastSearch) { d.fail("Suchen Sie zuerst, und wählen Sie dann ein Subsystem aus."); return; }
		const auto x = found[i];
		const auto args = nvmeConnect(x, lastSource);
		if (args.empty()) { d.fail("Dieses Subsystem verlangt eine Anmeldung oder Verschlüsselung, die dieses Programm nicht einrichtet."); return; }
		if (!mmc3::ask(&d, "NVMe over Fabrics", "Möchten Sie \"" + x.nqn + "\" auf " + x.address + " verbinden?\n\nNach einem Neustart besteht die Verbindung nicht mehr.")) return;
		if (waiting(d, run, args, raw)) d.fail("Die Verbindung ist fehlgeschlagen."); else mmc3::tell(&d, "NVMe over Fabrics", "Das Subsystem ist verbunden.");
		refresh();
	});
	refresh();
	d.execute(PLACEMENT_OWNER);
}

} // namespace san
