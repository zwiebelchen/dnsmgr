// test_hvcore.cpp -- Prüfungen für hvcore. "./test_hvcore --libvirt" spielt
// zusätzlich alles an einem wirklichen libvirt durch (als root, legt den
// virtuellen Computer "ice2k-test" an und räumt ihn wieder weg).
#include "hvcore.h"
#include <cstdio>
#include <cstring>
#include <unistd.h>
#include "../common/remote/remote.h"

static int n = 0, bad = 0;
static bool ok(bool c, const char* what, const std::string& more = "") { n++; if (!c) { bad++; printf("FEHLER: %s %s\n", what, more.c_str()); } return c; }

static int direct(const hv::Args& a, std::string& o, std::string& e, const std::string* in) { return remote::run(a, o, &e, true, in); }

static void live() {
	hv::Libvirt v(direct);
	std::string e;
	std::vector<hv::Vm> all;
	ok(hv::probe(direct) == hv::LIBVIRT, "libvirt gefunden");
	if (!ok(v.list(all, e), "Liste", e)) return;
	const std::string D = "/var/lib/libvirt/images/ice2k-test";
	unlink((D + ".qcow2").c_str()); unlink((D + "-2.qcow2").c_str()); unlink((D + "-d.qcow2").c_str());
	ok(v.createImage(D + ".qcow2", hv::Libvirt::DYNAMIC, "2", "", e), "Festplatte", e);
	ok(!v.createImage(D + ".qcow2", hv::Libvirt::DYNAMIC, "2", "", e), "nicht überschreiben");
	ok(v.createImage(D + "-2.qcow2", hv::Libvirt::FIXED, "1", "", e), "feste Größe", e);
	hv::ImageInfo i;
	ok(v.imageInfo(D + "-2.qcow2", i, e) && i.format == "qcow2" && i.size == 1073741824.0 && i.used > 1e9, "Angaben", e);
	ok(v.growImage(D + "-2.qcow2", 3, e) && v.imageInfo(D + "-2.qcow2", i, e) && i.size == 3221225472.0, "erweitern", e);
	ok(!v.growImage(D + "-2.qcow2", 3, e), "nicht verkleinern");
	ok(v.compactImage(D + "-2.qcow2", e) && v.imageInfo(D + "-2.qcow2", i, e) && i.used < 1e8, "komprimieren", e);
	hv::Config c;
	c.name = "ice2k-test";
	c.memory = 96;
	hv::Disk d; d.bus = "ide"; d.dev = "hda"; d.path = D + ".qcow2"; c.disks.push_back(d);
	hv::Disk r; r.kind = hv::Disk::DVD; r.bus = "ide"; r.dev = "hdc"; c.disks.push_back(r);
	hv::Nic x; x.model = "virtio"; c.nics.push_back(x);
	c.agent = true;
	if (!ok(v.create(c, e), "anlegen", e)) return;
	hv::Config g;
	ok(v.config(c.id, g, e) && g.name == "ice2k-test" && g.memory == 96 && g.cpus == 1 && g.disks.size() == 2 && g.nics.size() == 1 && g.agent && g.boot[0] == "cdrom", "zurücklesen", e);
	hv::Config h = g;
	h.cpus = 2; h.memory = 128; h.notes = "Zeile <1> & \"2\"\nZeile 2"; h.autostart = true; h.localtime = true;
	h.boot = { "hd", "cdrom", "network", "fd" };
	hv::Disk s; s.bus = "scsi"; s.dev = "sda"; s.path = D + "-2.qcow2"; h.disks.push_back(s);
	hv::Nic y; y.model = "e1000"; h.nics.push_back(y);
	ok(v.save(g, h, false, e), "ändern", e);
	ok(v.config(c.id, g, e) && g.cpus == 2 && g.memory == 128 && g.notes == h.notes && g.autostart && g.localtime && g.boot[0] == "hd" && g.disks.size() == 3 && g.nics.size() == 2 && g.nics[1].legacy() && !g.nics[0].mac.empty(), "geändert", e);
	hv::Vm m;
	m.id = c.id;
	m.name = c.name;
	auto see = [&] { v.list(all, e); for (auto& q : all) if (q.id == c.id) m = q; return m.phase; };
	ok(see() == hv::OFF, "aus");
	ok(v.power(m, hv::START, e), "starten", e);
	ok(see() == hv::RUNNING && m.memory == 128 && m.uptime >= 0, "läuft");
	sleep(2);
	see();
	ok(m.cpu >= 0 && m.cpu <= 100, "Auslastung");
	std::string img;
	ok(v.screenshot(m.id, img) && img.size() > 100, "Bildschirmfoto");
	hv::Console k;
	ok(v.console(m.id, k, e) && k.port >= 5900 && k.password.size() == 8, "Konsole", e);
	ok(v.power(m, hv::PAUSE, e) && see() == hv::PAUSED, "anhalten", e);
	ok(v.power(m, hv::RESUME, e) && see() == hv::RUNNING, "fortsetzen", e);
	std::vector<hv::Snapshot> t;
	ok(v.takeSnapshot(m, "ice2k-test - (28.12.2026 - 12:00:00)", e), "Snapshot", e);
	sleep(1);
	ok(v.takeSnapshot(m, "zweiter", e), "Snapshot 2", e);
	ok(v.snapshots(m, t, e) && t.size() == 2 && t[0].name == "ice2k-test - (28.12.2026 - 12:00:00)" && t[1].parent == t[0].key && t[1].current, "Snapshots", e);
	ok(v.renameSnapshot(m, t[0], "erster", e), "Snapshot umbenennen", e);
	ok(v.snapshots(m, t, e) && t.size() == 2 && t[0].name == "erster" && t[1].current, "umbenannt", e);
	ok(v.applySnapshot(m, t[0], e) && v.snapshots(m, t, e) && t[0].current, "anwenden", e);
	ok(v.rename(m, "Titel ä b", e) && (see(), m.name == "Titel ä b"), "umbenennen im Betrieb", e + m.name);
	std::string none;
	direct({ "truncate", "-s", "1M", D + ".iso" }, none, none, NULL);
	ok(v.insert(m.id, "hdc", D + ".iso", e) && v.config(m.id, g, e) && g.disks[1].path == D + ".iso", "DVD einlegen", e);
	ok(v.insert(m.id, "hdc", "", e) && v.config(m.id, g, e) && g.disks[1].path.empty(), "DVD auswerfen", e);
	ok(v.power(m, hv::SAVE, e) && see() == hv::SAVED, "speichern", e);
	ok(v.power(m, hv::START, e) && see() == hv::RUNNING, "aus Speicherstand starten", e);
	ok(v.removeSnapshot(m, t[0], true, e) && v.snapshots(m, t, e) && t.empty(), "Unterstruktur löschen", e);
	ok(v.power(m, hv::RESET, e), "zurücksetzen", e);
	ok(v.power(m, hv::TURN_OFF, e) && see() == hv::OFF, "ausschalten", e);
	std::string o;
	direct({ "rm", "-rf", "/tmp/hvx" }, o, o, NULL);
	direct({ "mkdir", "/tmp/hvx" }, o, o, NULL);
	ok(v.exportTo(m, "/tmp/hvx", e), "exportieren", e);
	ok(!v.exportTo(m, "/tmp/hvx", e), "Export nicht überschreiben");
	ok(!v.importFrom("/tmp/hvx/" + m.name, false, "/var/lib/libvirt/images", e), "gleiche Kennung abgelehnt");
	ok(v.importFrom("/tmp/hvx/" + m.name, true, "/var/lib/libvirt/images", e), "importieren", e);
	hv::Vm copy;
	v.list(all, e);
	for (auto& q : all) if (q.name == "Titel ä b - Kopie") copy = q;
	ok(!copy.id.empty() && v.config(copy.id, g, e) && g.disks.size() == 3 && v.power(copy, hv::START, e) && v.power(copy, hv::TURN_OFF, e), "Kopie läuft", e);
	if (!copy.id.empty()) { ok(v.remove(copy, e), "Kopie löschen", e); for (auto& q : g.disks) if (q.kind == hv::Disk::HARD) unlink(q.path.c_str()); }
	direct({ "rm", "-rf", "/tmp/hvx" }, o, o, NULL);
	ok(v.createImage(D + "-d.qcow2", hv::Libvirt::DIFFERENCING, "", D + ".qcow2", e) && v.imageInfo(D + "-d.qcow2", i, e) && i.backing == D + ".qcow2", "Differenzierung", e);
	ok(v.remove(m, e) && access((D + ".qcow2").c_str(), F_OK) == 0, "löschen, Festplatte bleibt", e);
	unlink((D + ".qcow2").c_str()); unlink((D + "-2.qcow2").c_str()); unlink((D + "-d.qcow2").c_str()); unlink((D + ".iso").c_str());

	{	// 2. Generation, dynamischer Speicher, COM, VLAN, Karte im Betrieb umstecken
		hv::Config n;
		n.name = "ice2k-test2"; n.generation = 2; n.secureBoot = true; n.memory = 256;
		n.dynamic = true; n.minMemory = 128; n.maxMemory = 512; n.stop = hv::Config::STOP_SAVE;
		n.com[0].type = hv::Com::PIPE; n.com[0].target = "/run/ice2k-test-com1"; n.com[1].type = hv::Com::TCP; n.com[1].target = "127.0.0.1:4577";
		hv::Disk k; k.bus = "scsi"; k.dev = "sda"; k.kind = hv::Disk::DVD; n.disks.push_back(k);
		hv::Nic c0; c0.model = "virtio"; c0.network = "default"; n.nics.push_back(c0);
		if (ok(v.create(n, e), "2. Generation anlegen", e)) {
			hv::Config g2;
			ok(v.config(n.id, g2, e) && g2.generation == 2 && g2.secureBoot && g2.dynamic && g2.memory == 256 && g2.minMemory == 128 && g2.maxMemory == 512 && g2.stop == hv::Config::STOP_SAVE, "Gen 2 zurücklesen", e);
			ok(g2.com[0] == n.com[0] && g2.com[1] == n.com[1], "COM-Anschlüsse", g2.com[0].target + " " + g2.com[1].target);
			hv::Vm m2; m2.id = n.id;
			ok(v.power(m2, hv::START, e), "Gen 2 starten", e);
			ok(v.config(n.id, g2, e) && g2.memory == 256, "Startspeicher bleibt");
			hv::Config g3 = g2;
			g3.nics[0].network.clear();
			ok(v.save(g2, g3, true, e), "Kabel im Betrieb ziehen", e);
			ok(v.config(n.id, g2, e) && g2.nics[0].network.empty(), "gezogen", e);
			g3 = g2; g3.nics[0].network = "default";
			ok(v.save(g2, g3, true, e) && v.config(n.id, g2, e) && g2.nics[0].network == "default", "wieder einstecken", e);
			ok(v.power(m2, hv::TURN_OFF, e), "Gen 2 ausschalten", e);
			v.config(n.id, g2, e);
			g3 = g2; g3.secureBoot = false; g3.dynamic = false; g3.stop = hv::Config::STOP_DEFAULT; g3.com[0] = g3.com[1] = hv::Com();
			ok(v.save(g2, g3, false, e) && v.config(n.id, g2, e) && !g2.secureBoot && !g2.dynamic && g2.generation == 2 && g2.com[0].type == hv::Com::NONE, "zurücknehmen", e);
			ok(v.power(m2, hv::START, e) && v.power(m2, hv::TURN_OFF, e), "ohne Secure Boot starten", e);
			ok(v.remove(m2, e), "Gen 2 löschen", e);
		}
	}

	std::vector<hv::Network> w;
	hv::Network q;
	q.name = "ice2k-testnetz";
	q.type = hv::Network::INTERNAL;
	q.address = "10.77.0.1/24";
	q.dhcp = false;
	ok(v.saveNetwork(NULL, q, e), "Netz anlegen", e);
	auto net = [&] { v.networks(w, e); for (auto& z : w) if (z.name == q.name) return z; return hv::Network(); };
	hv::Network z = net();
	ok(z.active && z.autostart && z.type == hv::Network::INTERNAL && z.address == "10.77.0.1/24", "Netz", e);
	hv::Network z2 = z;
	z2.type = hv::Network::PRIVATE;
	ok(v.saveNetwork(&z, z2, e) && net().type == hv::Network::PRIVATE, "Netz ändern", e);
	ok(v.removeNetwork(net(), e) && net().name.empty(), "Netz löschen", e);
	std::vector<hv::Interface> f;
	ok(v.interfaces(f), "Netzwerkkarten");
}

int main(int argc, char* argv[]) {
	const std::string X = "<?xml version='1.0'?><!-- c --><domain type='kvm'><name>srv &amp; 1</name><uuid>u-1</uuid><memory unit='KiB'>1048576</memory><currentMemory unit='KiB'>1048576</currentMemory><vcpu placement='static'>2</vcpu>"
		"<metadata><x:fremd xmlns:x='http://x/'>bleibt &lt;so&gt;</x:fremd></metadata><os><type>hvm</type></os><devices>"
		"<disk type='file' device='disk'><driver name='qemu' type='raw' cache='none'/><source file='/a.img'/><target dev='vda' bus='virtio'/><boot order='2'/></disk>"
		"<disk type='file' device='cdrom'><target dev='hdc' bus='ide'/><readonly/><boot order='1'/></disk>"
		"<interface type='bridge'><mac address='52:54:00:00:00:01'/><source bridge='br0'/><model type='virtio'/></interface>"
		"<hostdev mode='subsystem'/></devices></domain>";
	hv::Config c;
	ok(hv::readConfig(X, c), "lesen");
	ok(c.name == "srv & 1" && c.memory == 1024 && c.cpus == 2 && c.disks.size() == 2 && c.nics.size() == 1 && c.nics[0].bridge == "br0", "Werte");
	ok(c.boot.size() == 4 && c.boot[0] == "cdrom" && c.boot[1] == "hd", "Reihenfolge aus Geräten");
	std::string t = hv::writeConfig(c);
	ok(t.find("cache='none'") != std::string::npos && t.find("bleibt &lt;so&gt;") != std::string::npos && t.find("<hostdev") != std::string::npos && t.find("<boot order='2'") != std::string::npos, "Unbekanntes bleibt");
	hv::Config d = c;
	d.boot = { "hd", "cdrom", "network", "fd" };
	d.disks[1].path = "/x.iso";
	d.nics[0].bridge.clear(); d.nics[0].network = "default";
	t = hv::writeConfig(d);
	ok(t.find("order=") == std::string::npos && t.find("<boot dev='hd'/>") != std::string::npos, "Reihenfolge neu");
	ok(t.find("<source file='/x.iso'/>") != std::string::npos && t.find("<source network='default'/>") != std::string::npos && t.find("bridge") == std::string::npos, "Medium und Netz");
	d = c;
	d.disks.erase(d.disks.begin());
	t = hv::writeConfig(d);
	ok(t.find("/a.img") == std::string::npos && t.find("hdc") != std::string::npos, "Festplatte entfernen");
	d = c;
	d.name = "neu"; d.notes = "a\nb";
	hv::Config e;
	ok(hv::readConfig(hv::writeConfig(d), e) && e.name == "neu" && e.notes == "a\nb" && hv::writeConfig(d).find("<name>srv &amp; 1</name>") != std::string::npos, "Name als Titel");
	ok(!hv::readConfig("<domain><name>x</domain>", e) && !hv::readConfig("", e), "kaputtes XML");
	ok(hv::freeDev(c, "ide", 0) == "hda" && hv::freeDev(c, "ide", 1) == "hdd" && hv::freeDev(c, "scsi", 0) == "sda", "freie Plätze");
	ok(hv::check(c, 512) != "" && hv::check(c, 4096) == "", "Speicher prüfen");
	ok(hv::checkName("a/b") != "" && hv::checkName("-x") != "" && hv::checkName("Büro 1") == "" && hv::checkPath("x") != "" && hv::checkPath("/a/b") == "", "Namen");
	ok(hv::uptimeText(3661) == "01:01:01" && hv::uptimeText(90061) == "1.01:01:01" && hv::uptimeText(-1) == "", "Betriebszeit");
	ok(hv::randomPassword().size() == 8 && hv::randomPassword() != hv::randomPassword(), "Kennwort");
	const std::string nd = hv::newDomain(c, true, "geheim");
	ok(nd.find("passwd='geheim'") != std::string::npos && nd.find("listen='127.0.0.1'") != std::string::npos && nd.find("type='kvm'") != std::string::npos, "neuer Computer");

	hv::Network w;
	w.name = "lan"; w.type = hv::Network::NAT; w.address = "192.168.100.1/24"; w.dhcp = true;
	ok(hv::check(w) == "" && hv::networkXml(w).find("<range start='192.168.100.2' end='192.168.100.254'/>") != std::string::npos, "NAT", hv::networkXml(w));
	xml::Node nn;
	hv::Network r;
	ok(xml::parse(hv::networkXml(w), nn) && hv::readNetwork(nn, r) && r.type == w.type && r.address == w.address && r.dhcp, "Netz lesen");
	w.address = "192.168.100.0/24";
	ok(hv::check(w) != "", "Netzadresse abgelehnt");
	w.type = hv::Network::EXTERNAL; w.device = "bridge:br0";
	ok(xml::parse(hv::networkXml(w), nn) && hv::readNetwork(nn, r) && r.type == hv::Network::EXTERNAL && r.device == "br0", "extern");
	w.device = "eth0";
	ok(xml::parse(hv::networkXml(w), nn) && hv::readNetwork(nn, r) && r.type == hv::Network::EXTERNAL && r.device == "eth0", "extern, Karte");

	{	// Starten schaltet das Netzwerk ein, das der Computer braucht -- und nur das
		std::vector<std::string> did;
		std::string netErr;
		hv::Libvirt l([&](const hv::Args& a, std::string& o, std::string& e, const std::string*) {
			std::string all;
			for (auto& x : a) all += x + " ";
			if (all.find("dumpxml --inactive --security-info") != std::string::npos) o = "<domain type='kvm'><name>x</name><memory unit='KiB'>524288</memory><vcpu>1</vcpu><devices><interface type='network'><mac address='52:54:00:00:00:01'/><source network='default'/><model type='virtio'/></interface></devices></domain>";
			else if (all.find("dominfo") != std::string::npos) o = "Autostart: disable\n";
			else if (all.find("net-list") != std::string::npos) o = "<network><name>default</name><uuid>u-1</uuid><forward mode='nat'/><bridge name='virbr0'/><ip address='192.168.122.1' netmask='255.255.255.0'/></network><info>Active: no\nAutostart: no\n</info><network><name>anderes</name><uuid>u-2</uuid></network><info>Active: no\nAutostart: no\n</info>";
			else { did.push_back(all.substr(all.find("system ") + 7)); if (all.find("net-start") != std::string::npos && !netErr.empty()) { e = netErr; return 1; } }
			return 0;
		});
		hv::Vm m;
		m.id = "vm-1";
		std::string e;
		ok(l.power(m, hv::START, e) && did == std::vector<std::string>({ "net-start u-1 ", "net-autostart u-1 ", "start vm-1 " }), "Netzwerk mitstarten", e);
		did.clear();
		netErr = "Cannot check dnsmasq binary dnsmasq: No such file or directory";
		ok(!l.power(m, hv::START, e) && did.size() == 1 && e.find("dnsmasq-base") != std::string::npos, "Netzwerk geht nicht: Grund nennen", e);
		ok(l.dhcpBusy.empty(), "kein DHCP-Konflikt");
		netErr = "dnsmasq: failed to bind DHCP server socket: Address already in use";
		ok(!l.power(m, hv::START, e) && l.dhcpBusy == "default" && e.find("DHCP-Server") != std::string::npos, "DHCP-Konflikt erkannt", e);
		hv::Network n;
		n.bridge = "virbr0"; n.type = hv::Network::NAT; n.address = "192.168.122.1/24";
		ok(hv::vmDhcpConfig(n).find("192.168.122.2 - 192.168.122.254") != std::string::npos && hv::vmDhcpConfig(n).find("routers") != std::string::npos, "eigener DHCP-Server", hv::vmDhcpConfig(n));
		n.type = hv::Network::INTERNAL;
		ok(hv::vmDhcpConfig(n).find("routers") == std::string::npos, "intern ohne Gateway");
		did.clear();
		ok(l.power(m, hv::TURN_OFF, e) && did.size() == 1, "Ausschalten ohne Netzwerk", e);
	}

	// Proxmox: Antworten im Format der API
	std::vector<hv::Args> calls;
	hv::Proxmox p([&](const hv::Args& a, std::string& o, std::string&, const std::string*) {
		calls.push_back(a);
		if (a[1] == "get" && a[2] == "/cluster/resources") o = "[{\"vmid\":100,\"name\":\"web\",\"node\":\"pve1\",\"type\":\"qemu\",\"status\":\"running\",\"cpu\":0.137,\"maxcpu\":4,\"maxmem\":4294967296,\"uptime\":93784,\"template\":0},{\"vmid\":101,\"name\":\"alt\",\"node\":\"pve2\",\"type\":\"qemu\",\"status\":\"stopped\",\"lock\":\"suspended\"},{\"vmid\":102,\"node\":\"pve1\",\"type\":\"lxc\",\"status\":\"running\"},{\"vmid\":103,\"name\":\"vorlage\",\"node\":\"pve1\",\"type\":\"qemu\",\"status\":\"stopped\",\"template\":1}]";
		else if (a[1] == "get" && a[2] == "/nodes/pve1/qemu/100/snapshot") o = "[{\"name\":\"vor\",\"snaptime\":1700000000,\"description\":\"Name: vor dem Update\\n\"},{\"name\":\"nach\",\"parent\":\"vor\",\"snaptime\":1700001000,\"description\":\"\"},{\"name\":\"current\",\"parent\":\"nach\",\"running\":1}]";
		return 0;
	});
	std::vector<hv::Vm> v;
	std::string err;
	ok(p.list(v, err) && v.size() == 2 && v[0].name == "alt" && v[0].phase == hv::SAVED && v[1].cpu == 14 && v[1].memory == 4096 && v[1].uptime == 93784, "Proxmox: Liste");
	std::vector<hv::Snapshot> s;
	ok(p.snapshots(v[1], s, err) && s.size() == 2 && s[0].name == "vor dem Update" && s[1].current && s[1].name == "nach", "Proxmox: Snapshots");
	{	// pvesh endet auch bei gescheiterten Aufgaben mit 0
		std::string st = "OK", seen;
		hv::Proxmox t([&](const hv::Args& a, std::string& o, std::string&, const std::string*) {
			if (a[1] == "create") o = "log\nUPID:pve1:0001:00:67:qmsnapshot:100:root@pam:\n"; else { seen = a[2]; o = "{\"status\":\"stopped\",\"exitstatus\":\"" + st + "\"}"; }
			return 0;
		});
		std::string e;
		ok(t.takeSnapshot(v[1], "x", e) && seen == "/nodes/pve1/tasks/UPID:pve1:0001:00:67:qmsnapshot:100:root@pam:/status", "Proxmox: Aufgabe geklappt", seen);
		st = "snapshot feature is not available";
		ok(!t.takeSnapshot(v[1], "x", e) && e.find(st) != std::string::npos, "Proxmox: gescheiterte Aufgabe bemerkt", e);
		hv::Move m;
		m.node = "pve2"; m.live = m.localDisks = true;
		ok(hv::moveCommands(v[1], m) == std::vector<hv::Args>({ { "pvesh", "create", "/nodes/pve1/qemu/100/migrate", "--target", "pve2", "--online", "1", "--with-local-disks", "1" } }), "Livemigration");
		m.live = false; m.storage = "san";
		ok(hv::moveCommands(v[1], m)[0] == hv::Args({ "pvesh", "create", "/nodes/pve1/qemu/100/migrate", "--target", "pve2", "--targetstorage", "san" }), "ausgeschaltet verschieben");
		m = hv::Move(); m.storage = "san"; m.disks = { "scsi0", "efidisk0" };
		ok(hv::moveCommands(v[1], m).size() == 2 && hv::moveCommands(v[1], m)[1].back() == "1", "Speicher verschieben");
		hv::MoveStatus z = hv::readMove("migration active, transferred 1.0 GiB of 4.0 GiB VM-state, 112.5 MiB/s\n");
		ok(!z.done && z.percent == 25, "Fortschritt Speicher");
		z = hv::readMove("drive-scsi0: transferred 1.2 GiB of 32.0 GiB (3.75%) in 10s\n2026-12-28 13:20:02 ERROR: migration aborted (duration 00:00:01): no space\nTASK ERROR: migration aborted\n\"UPID:x\"\nICE2K-GRUND migration aborted\nICE2K-FEHLER\n");
		ok(z.done && !z.ok && z.error == "ERROR: migration aborted (duration 00:00:01): no space" && z.percent == 3, "Fehler beim Verschieben", z.error);
	}
	{	// Gemeinsame Festplatten
		ok(hv::owner("san:vm-101-disk-1") == "101" && hv::owner("nfs:101/vm-101-disk-0.raw") == "101" && hv::owner("/dev/mapper/vm-1-x").empty() && hv::owner("san:abc").empty() && hv::owner("none").empty(), "Besitzer eines Volumes");
		hv::PveConf c = { { "scsi0", "san:vm-7-disk-0,size=32G" }, { "scsi1", "san:vm-7-disk-1,cache=writeback,size=9G" }, { "args", "-foo" } };
	// Verkleinern an echten Abbildern; ohne sfdisk/sgdisk ausgelassen
	if (system("command -v sfdisk sgdisk qemu-img qemu-io >/dev/null") == 0) for (const std::string f : { "raw", "qcow2" }) for (const std::string t : { "gpt", "dos" }) {
		auto sh = [](const hv::Args& a, std::string& o, const std::string& in) {
			{ FILE* x = fopen("/tmp/hvt.in", "w"); fwrite(in.data(), 1, in.size(), x); fclose(x); }
			std::string c;
			for (auto& y : a) { c += "'"; for (char z : y) if (z == '\'') c += "'\\''"; else c += z; c += "' "; }
			FILE* p = popen((c + "</tmp/hvt.in").c_str(), "r");
			char b[4096];
			for (size_t n; (n = fread(b, 1, sizeof b, p)) > 0; ) o.append(b, n);
			return pclose(p) == 0;
		};
		const std::string d = "/tmp/hvt." + f;
		ok(system(("rm -f /tmp/hvt.r " + d + "; truncate -s 3G /tmp/hvt.r; printf 'label: " + t + "\\n,1G\\n,512M\\n' | sfdisk -q /tmp/hvt.r && qemu-img convert -f raw -O " + f + " /tmp/hvt.r " + d).c_str()) == 0, "Testplatte");
		std::string o, e, p, b;
		hv::DiskLayout l;
		ok(sh(hv::shrinkReadArgs(d, f), o, "") && hv::parseShrinkRead(o, l, e), "Partitionen lesen", e);
		ok(l.kind == (t == "gpt" ? hv::DiskLayout::GPT : hv::DiskLayout::MBR) && l.size == 3221225472.0 && l.end == 1611661312.0, "Ende der Partitionen");
		ok(!hv::shrinkProblem(l, 1).empty() && !hv::shrinkProblem(l, 3).empty() && hv::shrinkProblem(l, 2).empty(), "zu klein erkannt");
		if (t == "gpt") ok(hv::moveGpt(l.head, 2147483648.0, p, b), "GPT umziehen");
		o.clear();
		ok(sh(hv::shrinkCutArgs(d, f, 2147483648.0, p.size(), b.size()), o, p + b), "verkleinern", f + " " + t);
		ok(system(("rm -f /tmp/hvt.r; qemu-img convert -f " + f + " -O raw " + d + " /tmp/hvt.r && [ $(stat -c %s /tmp/hvt.r) = 2147483648 ] && sfdisk -q --verify /tmp/hvt.r >/dev/null" + (t == "gpt" ? " && sgdisk -v /tmp/hvt.r | grep -q 'No problems found'" : "") + "; r=$?; rm -f /tmp/hvt.*; exit $r").c_str()) == 0, "Tabelle danach gültig", f + " " + t);
	}
	{
		hv::PveConf c0 = { { "scsi1", "local:9/vm-9-disk-1.raw,size=10G" }, { "args", "-device x" } };
		const hv::PveConf c1 = hv::sharePve(c0, "scsi1", "local:9/vm-9-disk-1.raw", "shared-abc");
		ok(hv::isShared(hv::PveProp(c1.at("scsi1"))) && c1.at("args") != "-device x", "gemeinsam gesetzt");
		ok(hv::unsharePve(c1, "scsi1") == c0, "gemeinsam zurückgenommen");
		std::vector<hv::SharedUse> u;
		hv::parseShared("/etc/pve/nodes/pve1/qemu-server/116.conf|scsi2: san:vm-9-disk-1,serial=shared-abc,size=1G\n/etc/pve/nodes/a/qemu-server/1.conf|description: serial=shared-x\n", u);
		ok(u.size() == 1 && u[0].node == "pve1" && u[0].number == "116" && u[0].key == "scsi2", "gemeinsame im Cluster gelesen");
	}
		hv::PveConf n = hv::sharePve(c, "scsi1", "san:vm-7-disk-1", "shared-1");
		ok(n["scsi1"] == "san:vm-7-disk-1,size=9G,serial=shared-1,backup=0" && n["args"] == "-foo -global scsi-hd.share-rw=on" && n["scsi0"] == c["scsi0"], "Proxmox: teilen", n["scsi1"] + " " + n["args"]);
		ok(hv::sharePve(n, "scsi1", "san:vm-7-disk-1", "shared-1") == n, "Proxmox: zweimal teilen ändert nichts");
		n = hv::sharePve({}, "scsi1", "/dev/disk/by-id/wwn-1", "s");
		ok(n["scsi1"] == "/dev/disk/by-id/wwn-1,serial=s,backup=0,shared=1" && n["scsihw"] == "virtio-scsi-single", "Proxmox: LUN teilen", n["scsi1"]);
		std::map<std::string, std::string> cfg = { { "pve1/101", "{\"scsi0\":\"san:vm-101-disk-0\"}" }, { "pve2/102", "{\"scsi0\":\"san:vm-102-disk-0\",\"scsi1\":\"san:vm-102-disk-1\"}" } };
		std::vector<std::string> did;
		bool refuse = false;
		hv::Proxmox q([&](const hv::Args& a, std::string& o, std::string& e, const std::string*) {
			if (a[2] == "/cluster/resources") { o = "[{\"vmid\":101,\"name\":\"a\",\"node\":\"pve1\",\"type\":\"qemu\",\"status\":\"stopped\"},{\"vmid\":102,\"name\":\"b\",\"node\":\"pve2\",\"type\":\"qemu\",\"status\":\"stopped\"}]"; return 0; }
			const std::string k = a[2].find("/102/") != std::string::npos ? "pve2/102" : "pve1/101";
			if (a[1] == "get" && a[2].find("/config") != std::string::npos) o = cfg[k];
			if (a[1] == "create") {
				if (refuse && k == "pve2/102") { e = "nein"; return 2; }
				std::string t = k;
				for (size_t i = 3; i + 1 < a.size(); i += 2) { t += " " + a[i] + "=" + a[i + 1]; if (a[i] == "--scsi2" && k == "pve1/101") cfg[k] = "{\"scsi0\":\"san:vm-101-disk-0\",\"scsi2\":\"san:vm-101-disk-1,size=5G,serial=shared-x\"}"; }
				did.push_back(t);
			}
			return 0;
		});
		std::vector<hv::Vm> two(2);
		two[0].id = "pve1/101"; two[0].node = "pve1"; two[0].name = "a"; two[1].id = "pve2/102"; two[1].node = "pve2"; two[1].name = "b";
		hv::SharedDisk sd;
		sd.storage = "san"; sd.gb = 5; sd.serial = "shared-x";
		std::vector<std::string> done;
		std::string e;
		refuse = true;
		ok(!q.share(two, sd, done, e) && done.size() == 1 && sd.volume == "san:vm-101-disk-1" && e == "b: nein", "Proxmox: zweiter scheitert", e);
		refuse = false;
		did.clear();
		ok(q.share(two, sd, done, e) && done.size() == 2 && !did.empty() && did.back().find("pve2/102 ") == 0 && did.back().find("--scsi2=san:vm-101-disk-1,") != std::string::npos, "Proxmox: noch einmal, ohne neue Festplatte", did.empty() ? e : did.back());
		cfg["pve2/102"] = "{\"scsi2\":\"san:vm-101-disk-1,size=5G\"}";
		ok(q.borrowers(two[0], done, e) && done == std::vector<std::string>({ "b" }) && q.borrowers(two[1], done, e) && done.empty(), "Proxmox: wer benutzt sie mit?");
		std::vector<hv::Lun> lu;
		hv::parseLuns("/dev/disk/by-id/dm-uuid-mpath-36|/dev/dm-3|1099511627776|Unity SAN\n/dev/disk/by-id/wwn-36|/dev/dm-3|1099511627776|\n/dev/disk/by-id/wwn-5|/dev/sdb|0|x\n", lu);
		ok(lu.size() == 1 && lu[0].path.find("mpath") != std::string::npos && lu[0].model == "Unity SAN", "LUNs: jede nur einmal");
		hv::Config k;
		hv::readConfig("<domain type='kvm'><name>x</name><memory>1</memory><vcpu>1</vcpu><devices/></domain>", k);
		hv::Disk h;
		h.bus = "scsi"; h.dev = "sda"; h.path = "/srv/g.raw"; h.shared = true; h.serial = "shared-1";
		k.disks.push_back(h);
		const std::string t = hv::writeConfig(k);
		hv::Config z;
		ok(t.find("<shareable/>") != std::string::npos && t.find("cache='none'") != std::string::npos && t.find("<serial>shared-1</serial>") != std::string::npos && hv::readConfig(t, z) && z.disks.size() == 1 && z.disks[0].shared && z.disks[0].serial == "shared-1" && hv::writeConfig(z) == t, "QEMU/KVM: teilen", t);
	}
	{	// Klonen
		ok(hv::cloneCommands(v[1], "105", "web-Kopie", "", false) == std::vector<hv::Args>({ { "pvesh", "create", "/nodes/pve1/qemu/100/clone", "--newid", "105", "--name", "web-Kopie", "--full", "1" } }), "Proxmox: klonen");
		const std::vector<hv::Args> k = hv::cloneCommands(v[1], "105", "x", "san", true);
		ok(k.size() == 2 && k[0][k[0].size() - 2] == "--storage" && k[1] == hv::Args({ "pvesh", "set", "/nodes/pve1/qemu/105/config", "--onboot", "0" }), "Proxmox: Kopie startet nicht automatisch");
		const std::string D = "<domain type='kvm' id='3'><name>alt</name><uuid>u-1</uuid><title>Alt</title><genid>g-1</genid><metadata><x:fremd xmlns:x='http://x/'>bleibt</x:fremd></metadata>"
			"<sysinfo type='smbios'><system><entry name='uuid'>u-1</entry><entry name='serial'>s-1</entry></system></sysinfo><os><nvram template='/t'>/n/alt</nvram></os><devices>"
			"<disk type='block' device='disk'><driver name='qemu' type='raw' cache='none'/><source dev='/dev/vg/a'/><target dev='vda' bus='virtio'/></disk>"
			"<disk type='file' device='disk'><source file='/gemeinsam'/><target dev='vdb' bus='virtio'/><shareable/></disk>"
			"<disk type='file' device='cdrom'><source file='/x.iso'/><target dev='sda' bus='sata'/><readonly/></disk>"
			"<interface type='network'><mac address='52:54:00:00:00:01'/><source network='default'/><target dev='tap7'/><model type='virtio'/></interface>"
			"<serial type='tcp'><source mode='bind' host='127.0.0.1' service='4555'/><target port='0'/></serial><console type='tcp'><source mode='bind' host='127.0.0.1' service='4555'/><target type='serial' port='0'/></console>"
			"<graphics type='vnc' port='5907' autoport='no' passwd='geheim12'/></devices></domain>";
		std::vector<std::string> w;
		const std::string t = hv::cloneXml(D, "neu", "u-2", { { "vda", "/k/neu.qcow2" } }, "/n/neu", w);
		auto has = [&](const char* s) { return t.find(s) != std::string::npos; };
		ok(has("<name>neu</name>") && has("<uuid>u-2</uuid>") && has("<entry name='uuid'>u-2</entry>") && has(">/n/neu</nvram>") && has("<genid/>") && !has("u-1") && !has("Alt") && !has(" id="), "Klon: eigene Kennung", t);
		ok(has("<source file='/k/neu.qcow2'/>") && has("type='qcow2'") && has("cache='none'") && !has("/dev/vg/a") && has("/gemeinsam") && has("/x.iso"), "Klon: Festplatten", t);
		ok(!has("52:54:00") && !has("tap7") && has("network='default'") && !has("4555") && !has("geheim12") && !has("5907") && has("s-1") && has("bleibt"), "Klon: Anschlüsse", t);
		ok(w.size() == 3, "Klon: Hinweise");
	}
	calls.clear();
	ok(p.power(v[1], hv::SAVE, err) && calls[0] == hv::Args({ "pvesh", "create", "/nodes/pve1/qemu/100/status/suspend", "--todisk", "1" }), "Proxmox: speichern");
	calls.clear();
	ok(p.removeSnapshot(v[1], s[0], true, err) && calls.size() == 4 && calls[2][2] == "/nodes/pve1/qemu/100/snapshot/nach" && calls[3][2] == "/nodes/pve1/qemu/100/snapshot/vor", "Proxmox: Unterstruktur");

	{	// Einstellungen von Proxmox
		hv::PveProp d("local:iso/a=b.iso,media=cdrom,size=4M");
		ok(d.get("") == "local:iso/a=b.iso" && d.get("media") == "cdrom", "Wert mit Gleichheitszeichen", d.get(""));
		d.set("size", ""); d.set("", "none");
		ok(d.str() == "none,media=cdrom", "Wert ändern", d.str());
		ok(hv::pveSize("32G") == 34359738368.0 && hv::pveSize("528K") == 540672 && hv::isDisk("scsi10") && !hv::isDisk("scsihw") && !hv::isDisk("efidisk0"), "Größen und Schlüssel");
		hv::PveConf c = { { "digest", "abc" }, { "name", "web" }, { "memory", "2048" }, { "net0", "virtio=AA,bridge=vmbr0" }, { "ide0", "none,media=cdrom" } }, w = c;
		w["memory"] = "4096"; w.erase("ide0"); w["scsi1"] = "lvm:32";
		std::vector<std::string> later;
		calls.clear();
		ok(p.apply(v[1], c, w, later, err) && calls[0] == hv::Args({ "pvesh", "create", "/nodes/pve1/qemu/100/config", "--memory", "4096", "--scsi1", "lvm:32", "--delete", "ide0", "--digest", "abc" }), "nur der Unterschied", err);
		calls.clear();
		ok(p.apply(v[1], c, c, later, err) && calls.empty(), "nichts geändert");
		ok(hv::freeKey(w, "ide") == "ide0" && hv::freeKey(w, "net") == "net1", "freier Platz");
		hv::Config k;
		k.name = "Mein Server ä"; k.generation = 2; k.memory = 512; k.dynamic = true; k.minMemory = 256; k.maxMemory = 1024; k.cpus = 3;
		hv::PveConf t = hv::toPve(k);
		ok(t["name"] == "Mein-Server" && t["bios"] == "ovmf" && t["memory"] == "1024" && t["balloon"] == "256" && t["description"].find("Mein Server ä") == 0, "nach Proxmox", t["name"]);
		t["efidisk0"] = "lvm:vm-1-disk-0,efitype=4m,pre-enrolled-keys=1"; t["sockets"] = "2"; t["boot"] = "order=net0;scsi0"; t["scsi0"] = "lvm:vm-1-disk-1";
		hv::fromPve(t, k);
		ok(k.generation == 2 && k.secureBoot && k.cpus == 6 && k.dynamic && k.minMemory == 256 && k.boot[0] == "network" && k.boot[1] == "hd", "von Proxmox");
	}
	if (argc > 1 && !strcmp(argv[1], "--libvirt")) live();
	printf("hvcore: %d Prüfungen, %d Fehler\n", n, bad);
	return bad != 0;
}
