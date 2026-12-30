// test_transfer.cpp -- Verschieben und Replikate von der Befehlszeile
//
//   test_transfer list SEITE
//   test_transfer move SEITE VM SEITE ORT [Name=Wert ...]
//   test_transfer clone SEITE VM NAME ORDNER [stopat=Prozent]
//   test_transfer info|replica|now|failover|disable SEITE VM ...
// SEITE: "local" oder benutzer@rechner[:anschluss] (Schlüssel muss stimmen)
#include "transfer.h"
#include "../common/remote/remote.h"
#include <cstdio>
#include <cstring>
#include <map>

struct End { remote::State st; std::unique_ptr<hv::Backend> b; hv::Side s; };
static std::unique_ptr<End> open(const std::string& t) {
	std::unique_ptr<End> e(new End);
	if (t != "local") {
		remote::Target x; std::string err, o;
		if (!remote::parse(t, x, err)) { puts(err.c_str()); exit(2); }
		remote::Args a = remote::sshArgs(x);
		a.insert(a.end(), { "-o", "BatchMode=yes", "-o", "ControlMaster=auto", "-o", "ControlPersist=60", x.host, "true" });
		if (remote::run(a, o, &err, true) != 0) { printf("keine Verbindung: %s\n", err.c_str()); exit(2); }
		e->st.target = t; e->st.host = x.host; e->st.root = x.user == "root" || x.user.empty() ? remote::IS_ROOT : remote::SUDO;
	}
	End* p = e.get();
	hv::Runner r = [p](const hv::Args& a, std::string& o, std::string& err, const std::string* in) {
		remote::State old = remote::state();
		remote::state() = p->st;
		hv::Args x = a;
		x.insert(x.begin(), "i2ksudo");
		const int rc = remote::run(x, o, &err, false, in);
		remote::state() = old;
		return rc;
	};
	const hv::Found f = hv::probe(r);
	if (f == hv::PROXMOX) e->b.reset(new hv::Proxmox(r)); else if (f == hv::LIBVIRT) e->b.reset(new hv::Libvirt(r)); else { printf("%s: keine Virtualisierung (%d)\n", t.c_str(), f); exit(2); }
	e->s.backend = e->b.get(); e->s.ssh = t == "local" ? "" : t; e->s.name = t;
	return e;
}
static hv::Vm find(End& e, const std::string& n) {
	std::vector<hv::Vm> all; std::string err;
	if (!e.b->list(all, err)) { puts(err.c_str()); exit(1); }
	for (auto& v : all) if (v.name == n || v.id == n) return v;
	printf("%s gibt es nicht\n", n.c_str()); exit(1);
}
int main(int argc, char** argv) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc < 3) return 2;
	const std::string c = argv[1];
	auto a = open(argv[2]);
	std::string e;
	if (c == "list") { std::vector<hv::Vm> all; a->b->list(all, e); for (auto& v : all) printf("%s %s %s\n", v.id.c_str(), hv::phaseText(v.phase).c_str(), v.name.c_str()); puts(e.c_str()); return 0; }
	if (argc < 4) return 2;
	const hv::Vm vm = find(*a, argv[3]);
	if (c == "info") {
		hv::Config k; std::vector<hv::SourceDisk> d; std::vector<std::string> w;
		if (!hv::readMachine(a->s, vm, k, d, w, e)) { puts(e.c_str()); return 1; }
		for (auto& x : d) printf("%s %s %.0f\n", x.path.c_str(), x.format.c_str(), x.size);
		for (auto& x : w) printf("! %s\n", x.c_str());
		return 0;
	}
	if (c == "clone" && argc > 5) {
		const int at = argc > 6 && !strncmp(argv[6], "stopat=", 7) ? atoi(argv[6] + 7) : 101;
		hv::Progress p;
		std::string last, id;
		p.show = [&](const std::string& l, int n) { const std::string s = l + " " + std::to_string(n); if (s != last) printf("  %s\n", s.c_str()); last = s; if (n >= at) p.stop = true; };
		std::vector<std::string> w;
		const bool ok = hv::clone(a->s, vm, argv[4], argv[5], p, id, w, e);
		for (auto& x : w) printf("! %s\n", x.c_str());
		printf(ok ? "OK %s\n" : "FEHLER %s\n", ok ? id.c_str() : e.c_str());
		return !ok;
	}
	hv::ReplicaState r;
	if (c == "move" || c == "replica") {
		auto b = open(argv[4]);
		std::map<std::string, std::string> o;
		for (int i = 6; i < argc; i++) { const std::string s = argv[i]; const size_t p = s.find('='); o[s.substr(0, p)] = p == std::string::npos ? "1" : s.substr(p + 1); }
		if (c == "replica") { hv::Replica q; q.target = o["addr"]; q.dir = argv[5]; q.minutes = 60; if (!hv::replicaEnable(a->s, b->s, vm, q, e)) { printf("FEHLER %s\n", e.c_str()); return 1; } puts("eingerichtet"); return 0; }
		hv::Transfer t;
		t.vm = vm; t.place = argv[5]; t.name = o.count("name") ? o["name"] : vm.name;
		t.storageType = o["type"]; t.node = o["node"]; t.network = o["net"]; t.bridge = o["bridge"];
		t.keepNetwork = o.count("keep"); t.live = o.count("live"); t.shared = o.count("shared"); t.address = o["addr"]; t.removeSource = o.count("remove");
		hv::Progress p;
		std::string last;
		const time_t t0 = time(NULL);
		p.show = [&](const std::string& l, int n) { const std::string s = l + " " + std::to_string(n); if (s != last) printf("  %lds %s\n", (long)(time(NULL) - t0), s.c_str()); last = s; if (o.count("stopat") && n >= atoi(o["stopat"].c_str())) p.stop = true; };
		std::vector<std::string> w; std::string id;
		const bool ok = hv::transfer(a->s, b->s, t, p, id, w, e);
		for (auto& x : w) printf("! %s\n", x.c_str());
		printf(ok ? "OK %s\n" : "FEHLER %s\n", ok ? id.c_str() : e.c_str());
		return !ok;
	}
	if (!hv::replicaRead(a->s, vm, r, e)) { puts(e.c_str()); return 1; }
	bool ok = true;
	if (c == "now") ok = hv::replicaNow(a->s, vm, r, e);
	if (c == "failover") ok = hv::replicaFailover(a->s, vm, e);
	if (c == "disable") ok = hv::replicaDisable(a->s, vm, r, e);
	printf("%s on=%d ok=%d laeuft=%d ziel=%s last=%ld dauer=%ld fehler=%s\n", ok ? "OK" : e.c_str(), r.on, r.ok, r.running, r.r.target.c_str(), (long)r.last, r.seconds, r.error.c_str());
	return !ok;
}
