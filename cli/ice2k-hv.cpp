// ice2k-hv -- virtuelle Computer auf der Kommandozeile, Ausgabe als JSON
// (Kern: ../hvmgr/hvcore, QEMU/KVM über libvirt oder Proxmox).
#include "run.h"
#include "../hvmgr/hvcore.h"
#include <map>

static const char* const USAGE =
	"Aufruf (als root):\n"
	"  ice2k-hv list\n"
	"  ice2k-hv start|shutdown|reboot|off|save|pause|resume|reset|discard ID\n"
	"  ice2k-hv snapshots ID\n"
	"  ice2k-hv snapshot ID NAME\n"
	"  ice2k-hv apply|delete-snapshot ID SCHLÜSSEL\n";

static int runner(const hv::Args& a, std::string& out, std::string& err, const std::string*) {
	const int rc = runCommand(a, out);
	if (rc) err = out;
	return rc;
}

int main(int argc, char** argv) {
	std::vector<std::string> a(argv + 1, argv + argc);
	const std::string cmd = a.empty() ? "" : a[0];
	const std::map<std::string, hv::Action> acts = { { "start", hv::START }, { "shutdown", hv::SHUTDOWN }, { "off", hv::TURN_OFF }, { "save", hv::SAVE }, { "pause", hv::PAUSE }, { "resume", hv::RESUME }, { "reset", hv::RESET }, { "reboot", hv::REBOOT }, { "discard", hv::DISCARD_SAVED } };
	const bool two = cmd == "snapshots" || acts.count(cmd), three = cmd == "snapshot" || cmd == "apply" || cmd == "delete-snapshot";
	if (!(cmd == "list" && a.size() == 1) && !(two && a.size() == 2) && !(three && a.size() == 3)) { fputs(USAGE, stderr); return 2; }
	std::unique_ptr<hv::Backend> b;
	switch (hv::probe(runner)) {
	case hv::LIBVIRT: b.reset(new hv::Libvirt(runner)); break;
	case hv::PROXMOX: b.reset(new hv::Proxmox(runner)); break;
	case hv::LIBVIRT_STOPPED: return fail("Der Dienst libvirtd läuft nicht.");
	default: return fail("Auf diesem Server ist weder libvirt mit QEMU noch Proxmox installiert.");
	}
	std::string err;
	std::vector<hv::Vm> v;
	if (!b->list(v, err)) return fail(err);
	if (cmd == "list") {
		// Die CPU-Auslastung ergibt sich erst aus zwei Messungen
		usleep(700000);
		if (!b->list(v, err)) return fail(err);
		json::array o;
		for (auto& m : v) o.push_back(json::object{ { "id", m.id }, { "name", m.name }, { "phase", (int)m.phase }, { "state", hv::phaseText(m.phase) }, { "cpu", m.cpu }, { "memory", m.memory }, { "uptime", m.uptime }, { "node", m.node } });
		return print(json::object{ { "product", b->product() }, { "vms", o } });
	}
	const hv::Vm* vm = NULL;
	for (auto& m : v) if (m.id == a[1]) vm = &m;
	if (!vm) return fail("Diesen virtuellen Computer gibt es nicht.");
	if (acts.count(cmd)) return b->power(*vm, acts.at(cmd), err) ? 0 : fail(err);
	if (cmd == "snapshot") return b->takeSnapshot(*vm, a[2], err) ? 0 : fail(err);
	std::vector<hv::Snapshot> s;
	if (!b->snapshots(*vm, s, err)) return fail(err);
	if (cmd == "snapshots") {
		json::array o;
		for (auto& x : s) o.push_back(json::object{ { "key", x.key }, { "parent", x.parent }, { "name", x.name }, { "time", x.time }, { "current", x.current } });
		return print(o);
	}
	for (auto& x : s) if (x.key == a[2]) return (cmd == "apply" ? b->applySnapshot(*vm, x, err) : b->removeSnapshot(*vm, x, false, err)) ? 0 : fail(err);
	return fail("Diesen Snapshot gibt es nicht.");
}
