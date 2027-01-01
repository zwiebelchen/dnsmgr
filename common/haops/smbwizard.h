// smbwizard.h -- Assistent für den ausfallsicheren Dateiserver
//
// Richtet alle Server von einer Stelle aus ein: Der erste ist der Server, den
// das Programm gerade verwaltet, die übrigen verbindet der Assistent mit SSH
// (../remote). Jeder Schritt prüft selbst, was schon erledigt ist; nach einem
// Fehler kann man "Fertig stellen" noch einmal drücken.
#pragma once

#include "../mmc3/worker.h"
#include "../remote/connect.h"
#include "../ui/wizard08.h"

namespace haops {

class ClusterWizard : public ice2kui::Wizard08 {
	typedef boost::json::object Obj;
	typedef mmc3::Field Field;
	static constexpr const char* TITLE = "Assistent für ausfallsichere Dateiserver";
	struct Node { remote::State at; std::string address; boost::json::value info; };

	const worker::Where W = { "haops", "smb_worker.py", "ice2k-cli", true, "-I", "result" };
	std::vector<Node> nodes;
	std::vector<std::pair<std::string, boost::json::value> > disks;
	mmc::List *servers, *versions, *disk;
	mmc3::Fields storage, clients, failure, domain, confirm;
	FXLabel *notes, *joinText, *sum;
	bool erase = false;

	// Ein Aufruf auf einem bestimmten Server
	worker::Reply on(size_t i, const std::string& busy, const std::string& action, const Obj& d = Obj(), bool quiet = false) {
		const remote::State keep = remote::state();
		remote::state() = nodes[i].at;
		worker::Reply r = worker::call(this, nodes.size() > 1 ? host(i) + ": " + busy : busy, W, action, d);
		remote::state() = keep;
		if (!r.ok && !quiet) fail(i, r.error);
		return r;
	}
	bool fail(size_t i, const std::string& what) { mmc3::fail(this, TITLE, host(i) + "\n\n" + what); return false; }
	bool stop(const std::string& what) { mmc3::fail(this, TITLE, what); return false; }
	std::string host(size_t i) const { const std::string h = worker::str(nodes[i].info, "host"); return h.empty() ? nodes[i].at.host.empty() ? "Dieser Server" : nodes[i].at.host : h; }
	static std::string version(const boost::json::value& info) { std::string o; for (auto& x : worker::arr(info, "version")) o += (o.empty() ? "" : ".") + worker::str(x); return o; }
	static bool recent(const boost::json::value& info) { const auto& v = worker::arr(info, "version"); return v.size() == 3 && (v[0].to_number<int>() > 4 || (v[0].to_number<int>() == 4 && v[1].to_number<int>() >= 25)); }
	static std::string size(const boost::json::value& d) { char b[40]; const double g = atof(worker::str(d, "size").c_str()) / 1073741824; snprintf(b, sizeof b, g >= 1024 ? "%.1f TB" : "%.0f GB", g >= 1024 ? g / 1024 : g); for (char* c = b; *c; c++) if (*c == '.') *c = ','; return b; }

	bool inspect(size_t i) {
		worker::Reply r = on(i, "Der Server wird untersucht...", "inspect");
		if (r.ok) nodes[i].info = r.v;
		return r.ok;
	}
	void fill() {
		servers->clearItems();
		versions->clearItems();
		for (size_t i = 0; i < nodes.size(); i++) {
			const std::string v = version(nodes[i].info);
			servers->appendItem(ice2kui::fx(host(i) + "\t" + nodes[i].address));
			versions->appendItem(ice2kui::fx(host(i) + "\t" + (v.empty() ? "Nicht installiert" : v) + "\t" + (recent(nodes[i].info) ? "Bereit" : "Samba 4.25 fehlt")));
		}
	}
	// Adresse für die Verbindung der Server untereinander
	bool chooseAddress(size_t i) {
		std::vector<std::pair<std::string, std::string> > c;
		for (auto& l : worker::arr(nodes[i].info, "links")) for (auto& a : worker::arr(l, "addresses")) { const std::string t = worker::str(a); c.push_back({ t.substr(0, t.find('/')), t.substr(0, t.find('/')) + "  (" + worker::str(l, "name") + ")" }); }
		if (c.empty()) return fail(i, "Der Server hat keine IPv4-Adresse.");
		mmc3::Values v;
		if (!mmc3::form(this, "Adresse von " + host(i), "Über diese Adresse prüfen sich die Server gegenseitig. Am besten ist ein eigenes Netz nur für die Server.", { { "a", "&Adresse:", nodes[i].address.empty() ? c[0].first : nodes[i].address, Field::CHOICE, c } }, v)) return false;
		nodes[i].address = v["a"];
		return true;
	}
	void addServer() {
		std::string target;
		if (!remote::chooseComputer(this, target)) return;
		if (target.empty()) { stop("Der erste Server steht schon in der Liste. Geben Sie einen anderen Computer an."); return; }
		const remote::State keep = remote::state();
		remote::state() = remote::State();
		const bool ok = remote::connectTo(this, getApp(), target);
		Node n;
		n.at = remote::state();
		remote::state() = keep;
		if (!ok) return;
		if (n.at.root == remote::NO_ROOT) { stop("Auf diesem Server fehlen Root-Rechte."); return; }
		nodes.push_back(n);
		const size_t i = nodes.size() - 1;
		bool good = inspect(i);
		if (good) for (size_t k = 0; k < i; k++) if (host(k) == host(i)) { stop("Der Server " + host(i) + " steht schon in der Liste."); good = false; break; }
		if (good) good = chooseAddress(i);
		if (!good) nodes.pop_back();
		fill();
	}
	void removeServer() {
		const int r = servers->currentRow();
		if (r < 1) { stop("Der erste Server lässt sich nicht entfernen. Er ist der Server, den Sie gerade verwalten."); return; }
		nodes.erase(nodes.begin() + r);
		fill();
	}

	// Samba 4.25 aus den Backports
	void upgrade() {
		bool some = false;
		for (size_t i = 0; i < nodes.size(); i++) {
			worker::Reply p = on(i, "Die Pakete werden gesucht...", "upgrade-plan", { { "cluster", true } });
			if (!p.ok) break;
			if (!worker::yes(p.v, "needed")) continue;
			some = true;
			std::string t = "Samba: " + (worker::str(p.v, "from").empty() ? "nicht installiert" : worker::str(p.v, "from")) + "  ->  " + worker::str(p.v, "to") + "\n\n";
			if (worker::yes(p.v, "source_added")) t += "Die Paketquelle trixie-backports wurde eingetragen.\n\n";
			for (auto& n : worker::arr(p.v, "notes")) t += "- " + worker::str(n) + "\n";
			t += "\nPakete:\n";
			std::istringstream in(worker::str(p.v, "plan"));
			for (std::string l; std::getline(in, l); ) if (l.compare(0, 5, "Inst ") == 0) t += l.substr(5) + "\n";
			if (!mmc3::report(this, "Samba 4.25 auf " + host(i), "Samba wird dafür beendet. Vorher sichert der Assistent Konfiguration und Datenbanken nach /var/backups/ice2k-samba. Ihre smb.conf bleibt; entfallene Einstellungen werden auskommentiert.", t, "&Installieren")) break;
			worker::Reply r = on(i, "Samba 4.25 wird installiert...", "upgrade", { { "cluster", true }, { "hash", worker::get(p.v, "hash") } });
			if (!r.ok) break;
			if (!worker::arr(r.v, "changed").empty()) mmc3::tell(this, TITLE, host(i) + ": Diese Einstellungen gibt es nicht mehr, sie sind in der smb.conf auskommentiert:\n\n" + worker::joined(r.v, "changed", "\n"));
			if (!inspect(i)) break;
		}
		fill();
		if (!some) mmc3::tell(this, TITLE, "Alle Pakete sind schon auf dem neuesten Stand.");
	}

	// Proxmox und QEMU nennen Platten ohne Seriennummer in jedem Computer gleich
	// ("...HARDDISK_drive-scsi1"). Gleich heißt dort nicht dieselbe Platte; dann
	// zählt nur die Kennung des Dateisystems.
	static bool nameless(const boost::json::value& d) { return worker::str(d, "path").find("QEMU_HARDDISK_drive-") != std::string::npos; }
	static std::string diskId(const boost::json::value& d) {
		if (nameless(d)) return worker::str(d, "uuid");
		const std::string i = worker::str(d, "uuid"), w = worker::str(d, "id"); return worker::str(d, "path").find("/dev/disk/by-id/") == 0 || worker::str(d, "path").find("/dev/mapper/") == 0 ? worker::str(d, "path") : !w.empty() ? w : i;
	}
	void fillDisks() {
		disks.clear();
		disk->clearItems();
		for (auto& d : worker::arr(nodes[0].info, "disks")) {
			size_t seen = 0;
			for (auto& n : nodes) for (auto& e : worker::arr(n.info, "disks")) if (!diskId(d).empty() && diskId(e) == diskId(d) && worker::str(e, "size") == worker::str(d, "size")) { seen++; break; }
			if (seen < nodes.size()) continue;
			const std::string fs = worker::str(d, "fs");
			disks.push_back({ worker::str(d, "path"), d });
			disk->appendItem(ice2kui::fx(worker::str(d, "name") + "\t" + size(d) + "\t" + (fs.empty() ? "Leer" : fs == "ocfs2" ? "OCFS2 (wird übernommen)" : "Enthält Daten: " + fs) + "\t" + worker::str(d, "path")));
		}
		if (!disks.empty()) disk->selectRow(0);
		notes->setText(mmc3::wrap(disks.empty() ? "Kein Datenträger ist auf allen Servern sichtbar. Verbinden Sie dieselbe SAN-LUN mit allen Servern (virtuelle Computer: Hyper-V-Manager, \"Gemeinsame Festplatte...\"), und drücken Sie \"Neu einlesen\"." : "Aufgeführt sind nur Datenträger, die alle Server sehen. Virtuelle Festplatten brauchen dafür eine Seriennummer; der Hyper-V-Manager vergibt sie.", 480));
	}
	bool leaveStorage() {
		const int r = disk->currentRow();
		if (r < 0) return stop("Wählen Sie den gemeinsamen Datenträger aus.");
		const std::string fs = worker::str(disks[r].second, "fs"), path = disks[r].first;
		erase = false;
		if (storage.get("mount").empty()) return stop("Geben Sie den Ordner an.");
		if (fs == "ocfs2") return true;
		if (fs.empty()) return true;
		if (!mmc3::typed(this, "Datenträger formatieren", "Auf " + path + " (" + size(disks[r].second) + ") sind Daten (" + fs + "). Beim Fertigstellen werden sie unwiderruflich gelöscht.", worker::str(disks[r].second, "name"))) return false;
		erase = true;
		return true;
	}

	Obj object() {
		boost::json::array n, p;
		for (size_t i = 0; i < nodes.size(); i++) n.push_back(Obj{ { "name", host(i) }, { "address", nodes[i].address } });
		for (auto& a : ice2kui::words(clients.get("public"))) p.push_back(boost::json::value(a));
		Obj o = { { "cluster", failure.get("cluster") }, { "nodes", n }, { "public", p }, { "interface", clients.get("interface") }, { "netbios", clients.get("netbios") },
		          { "mount", storage.get("mount") }, { "speed", failure.get("speed") }, { "durability", failure.get("durability") }, { "users", worker::get(nodes[0].info, "users") } };
		const int r = disk->currentRow();
		if (r >= 0) o["device"] = disks[r].first;
		return o;
	}
	bool ads() const { const std::string s = worker::str(nodes[0].info, "security"); return s == "ADS" || s == "ads" || s == "DOMAIN" || s == "domain"; }
	bool checkAll() {
		const Obj o = object();
		std::string bad;
		for (size_t i = 0; i < nodes.size(); i++) {
			worker::Reply r = on(i, "Die Angaben werden geprüft...", "check", o);
			if (!r.ok) return false;
			for (auto& p : worker::arr(r.v, "problems")) bad += host(i) + ": " + worker::str(p) + "\n";
		}
		return bad.empty() || stop("Vor dem Einrichten ist noch etwas zu tun:\n\n" + bad);
	}

	bool apply() {
		if (confirm.get("a").empty()) return stop("Bestätigen Sie, dass die Freigaben nur über SMB verwendet werden.");
		if (!checkAll()) return false;
		Obj o = object();
		const std::string device = worker::str(boost::json::value(o), "device");
		for (size_t i = 0; i < nodes.size(); i++) if (!on(i, "Die Cluster-Mitgliedschaft wird eingerichtet...", "storage", o).ok) return false;
		Obj f = o;
		f["format"] = device;
		if (erase) f["erase"] = device;
		if (!on(0, "Der gemeinsame Datenträger wird vorbereitet...", "format", f).ok) return false;
		std::string fsid, uuid;
		for (size_t i = 0; i < nodes.size(); i++) {
			worker::Reply r = on(i, "Der gemeinsame Datenträger wird eingehängt...", "mount", o);
			if (!r.ok) return false;
			if (i == 0) { fsid = worker::str(r.v, "fsid"); uuid = worker::str(r.v, "uuid"); }
			else if (fsid != worker::str(r.v, "fsid") || uuid != worker::str(r.v, "uuid")) return fail(i, "Dieser Server sieht ein anderes Dateisystem als " + host(0) + ". Es wurde nichts weiter geändert.");
		}
		// Sperren müssen zwischen allen Servern wirken, sonst droht Datenverlust
		Obj h = o;
		h["hold"] = true;
		if (!on(0, "Die Dateisperren werden geprüft...", "lock-probe", h).ok) return false;
		for (size_t i = 1; i < nodes.size(); i++) {
			worker::Reply r = on(i, "Die Dateisperren werden geprüft...", "lock-probe", o);
			if (!r.ok) return false;
			if (!worker::yes(r.v, "blocked")) return fail(i, "Dateisperren von " + host(0) + " wirken hier nicht. Ein Dateiservercluster würde Daten beschädigen; die Einrichtung ist abgebrochen.");
		}
		o["uuid"] = uuid;
		for (size_t i = 0; i < nodes.size(); i++) {
			Obj c = o;
			if (i == 0) c["first"] = true;
			worker::Reply r = on(i, "Samba und CTDB werden eingerichtet...", "configure", c);
			if (!r.ok) return false;
			if (i == 0) o["smbconf"] = worker::get(r.v, "smbconf");
		}
		for (size_t i = 0; i < nodes.size(); i++) if (!on(i, "CTDB wird gestartet...", "ha-start").ok) return false;
		if (ads()) {
			worker::Reply r = on(0, "Der Dateiserver tritt der Domäne bei...", "join", { { "user", domain.get("user") }, { "password", domain.get("password") } });
			if (!r.ok) return false;
			if (!worker::yes(r.v, "already") && !worker::yes(r.v, "dns")) mmc3::tell(this, TITLE, "Der Name " + worker::str(r.v, "name") + " ließ sich nicht im DNS eintragen. Legen Sie dort für jede Clientadresse einen A-Eintrag mit diesem Namen an.");
		}
		for (size_t i = 0; i < nodes.size(); i++) if (!on(i, "Der Dateiserver wird gestartet...", "services").ok) return false;
		return on(0, "Der Cluster wird geprüft...", "wait", { { "seconds", 180 } }).ok;
	}

	std::string summary() {
		std::string t = "Server: ";
		for (size_t i = 0; i < nodes.size(); i++) t += (i ? ", " : "") + host(i) + " (" + nodes[i].address + ")";
		const int r = disk->currentRow();
		if (r >= 0) t += "\nDatenträger: " + disks[r].first + (worker::str(disks[r].second, "fs") == "ocfs2" ? ", wird übernommen" : ", WIRD FORMATIERT") + "\nOrdner: " + storage.get("mount");
		t += "\nName für Clients: \\\\" + clients.get("netbios") + "\nAdressen: " + ice2kui::joined(ice2kui::words(clients.get("public")), ", ") + " an " + clients.get("interface");
		return t;
	}

public:
	ClusterWizard(FXWindow* owner, FXIcon* icon) : Wizard08(owner, TITLE, icon, 760, 470) {
		using namespace ice2kui;
		onlyAtEnd = true;
		nodes.push_back(Node());
		nodes[0].at = remote::state();

		FXVerticalFrame* p = page("Vorbemerkungen");
		text(p, mmc3::wrap("Mehrere Server bieten dieselben Freigaben unter einem Namen an. Fällt einer aus, übernehmen die anderen. Offene Dateien bleiben offen: Windows verbindet sich selbst neu und setzt dort fort, wo es unterbrochen wurde. Während der Übernahme pausieren Zugriffe für einige Sekunden.", 500));
		text(p, mmc3::wrap("Das brauchen Sie:\n- mindestens zwei Server mit Debian 13, keine Domänencontroller\n- eine SAN-LUN, die alle Server gleichzeitig sehen; bei zwei Wegen mit Multipath\n- je eine freie Adresse für Clients pro Server\n- Clients ab Windows 8 oder Server 2012 (SMB 3)", 500));
		text(p, mmc3::wrap("Die Übernahme offener Dateien (Persistent Handles) ist neu in Samba 4.25 und gilt dort noch als Versuch. Testen Sie den Ausfall jedes Servers mit Ihren Programmen, bevor Sie wichtige Daten darauf legen. Das SAN selbst muss redundant sein.", 500));
		leave([this] {
			if (nodes[0].info.is_object()) return true;
			if (!inspect(0) || !chooseAddress(0)) { nodes[0].info = nullptr; return false; }
			fill();
			// Ist schon ein Cluster von Hand eingerichtet, dessen Angaben vorschlagen
			const boost::json::value& e = worker::get(nodes[0].info, "existing");
			if (!worker::str(e, "cluster").empty()) failure.set("cluster", worker::str(e, "cluster"));
			for (const char* k : { "netbios", "interface" }) if (!worker::str(e, k).empty()) clients.set(k, worker::str(e, k));
			if (!worker::arr(e, "public").empty()) clients.set("public", worker::joined(e, "public", "\n"));
			if (!worker::str(e, "mount").empty()) storage.set("mount", worker::str(e, "mount"));
			return true;
		});

		p = page("Server");
		text(p, mmc3::wrap("Fügen Sie alle Server des Clusters hinzu. Ein laufender Samba-Dienst wird erst beim Installieren oder Fertigstellen beendet. Freigaben und Benutzer übernimmt der Assistent vom ersten Server.", 500));
		servers = listBox(p, 190, { { "Server", 200 }, { "Adresse", 180 } });
		FXHorizontalFrame* b = row(p);
		button(b, "&Hinzufügen...", [this] { addServer(); });
		button(b, "&Entfernen", [this] { removeServer(); });
		leave([this] { return nodes.size() >= 2 || stop("Fügen Sie mindestens einen weiteren Server hinzu."); });

		p = page("Samba 4.25");
		text(p, mmc3::wrap("Debian 13 enthält Samba 4.22. Die nahtlose Übernahme braucht Samba 4.25 aus den Backports (trixie-backports). Der Assistent richtet die Paketquelle ein, sichert die Konfiguration und passt sie an.", 500));
		versions = listBox(p, 170, { { "Server", 180 }, { "Samba", 120 }, { "Status", 150 } });
		b = row(p);
		button(b, "Samba 4.25 &installieren...", [this] { upgrade(); });
		leave([this] { for (size_t i = 0; i < nodes.size(); i++) if (!recent(nodes[i].info)) return stop("Auf " + host(i) + " fehlt Samba 4.25."); return true; });

		p = page("Gemeinsamer Datenträger");
		disk = listBox(p, 170, { { "Gerät", 110 }, { "Größe", 70 }, { "Inhalt", 150 }, { "Dauerhafter Name", 260 } });
		notes = text(p, " ");
		b = row(p);
		button(b, "Neu &einlesen", [this] { for (size_t i = 0; i < nodes.size(); i++) if (!inspect(i)) return; fillDisks(); });
		storage.build(p, { { "mount", "&Ordner auf allen Servern:", "/srv/cluster" } });
		entering([this] { fillDisks(); });
		leave([this] { return leaveStorage(); });

		p = page("Zugriff für Clients");
		text(p, mmc3::wrap("Unter diesem Namen und diesen Adressen erreichen Clients den Dateiserver. CTDB verteilt die Adressen auf die Server, die gerade laufen. Tragen Sie im DNS alle Adressen unter dem Namen ein; in einer Domäne macht das der Assistent.", 500));
		clients.build(p, { { "netbios", "&Name des Dateiservers:", "DATEIEN" }, { "public", "&Adressen mit Präfix, je Zeile eine:", "", Field::LINES }, { "interface", "Netzwerk&verbindung:", "" } });
		// Vorschlag: das Netz, in dem die Server sich nicht gegenseitig prüfen
		entering([this] {
			if (!clients.get("interface").empty()) return;
			std::string own, other;
			for (auto& l : worker::arr(nodes[0].info, "links")) {
				bool here = false;
				for (auto& a : worker::arr(l, "addresses")) here |= worker::str(a).find(nodes[0].address + "/") == 0;
				if (here) own = worker::str(l, "name");
				else if (other.empty() && !worker::arr(l, "addresses").empty()) other = worker::str(l, "name");
			}
			clients.set("interface", other.empty() ? own : other);
		});
		leave([this] { return clients.get("netbios").empty() || words(clients.get("public")).empty() || clients.get("interface").empty() ? stop("Füllen Sie alle Felder aus.") : true; });

		p = page("Verhalten bei einem Ausfall");
		failure.build(p, { { "cluster", "Name des &Clusters (intern):", "dateien" },
		                   { "speed", "&Ausfall erkennen nach:", "normal", Field::CHOICE, { { "instant", "etwa 4 Sekunden (nur ohne Multipath)" }, { "fast", "etwa 14 Sekunden" }, { "normal", "etwa 30 Sekunden (empfohlen)" }, { "slow", "etwa 60 Sekunden" } } },
		                   { "durability", "Offene Dateien ü&berstehen:", "full_outage", Field::CHOICE, { { "full_outage", "auch den Ausfall aller Server" }, { "partial_outage", "den Ausfall einzelner Server (schneller)" } } } });
		text(p, mmc3::wrap("Die Zeit gilt für einen Absturz oder Stromausfall. Erst danach ist sicher, dass der alte Server nicht mehr schreibt, und die anderen dürfen weitermachen. Bei geplanter Wartung dauert der Wechsel nur ein bis zwei Sekunden.\n\nDie Zeit muss länger sein als ein Pfadwechsel im SAN: Ein Server, der den Datenträger so lange nicht erreicht, startet sich selbst neu. Nach 60 Sekunden geben Windows-Clients offene Dateien auf; bei \"60 Sekunden\" kann das knapp werden.", 500));

		p = page("Domäne");
		joinText = text(p, " ");
		domain.build(p, { { "user", "&Benutzername:", "Administrator" }, { "password", "&Kennwort:", "", Field::SECRET } });
		entering([this] {
			const bool a = ads();
			joinText->setText(mmc3::wrap(a ? "Der Dateiserver bekommt in der Domäne " + worker::str(nodes[0].info, "workgroup") + " ein eigenes Computerkonto mit dem Namen " + clients.get("netbios") + ". Geben Sie ein Konto an, das Computer aufnehmen darf." : "Der erste Server gehört zu keiner Domäne. Hier ist nichts anzugeben. Benutzer müssen auf allen Servern mit derselben UID vorhanden sein.", 500));
			setOn(domain.widget("user"), a);
			setOn(domain.widget("password"), a);
		});
		leave([this] { return ads() && (domain.get("user").empty() || domain.get("password").empty()) ? stop("Geben Sie Benutzername und Kennwort an.") : true; });

		p = page("Bestätigung");
		sum = text(p, " ");
		b = row(p);
		button(b, "&Konfiguration anzeigen...", [this] { worker::Reply r = on(0, "Die Konfiguration wird berechnet...", "preview", object()); if (r.ok) mmc3::report(this, "Konfiguration", "Diese Dateien schreibt der Assistent auf allen Servern:", worker::str(r.v, "files")); });
		button(b, "Jetzt &prüfen", [this] { if (checkAll()) mmc3::tell(this, TITLE, "Alle Server sind bereit."); });
		confirm.build(p, { { "a", "Auf die Dateien wird nur über SMB zugegriffen, nicht über NFS oder lokale Programme.", "", Field::CHECK } });
		entering([this] { sum->setText(mmc3::wrap(summary(), 500)); });
		finishing([this] { return apply(); });
	}
};

} // namespace haops
