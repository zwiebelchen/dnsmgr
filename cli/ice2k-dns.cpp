// ice2k-dns -- DNS-Verwaltung auf der Kommandozeile, Ausgabe als JSON.
// Zonen in BIND-Dateien und AD-integrierte Zonen (Kern: ../dnsmgr/dnscore).
#include "run.h"
#include "../dnsmgr/dnscore.h"

static const char* const USAGE =
	"Aufruf (als root):\n"
	"  ice2k-dns zones\n"
	"  ice2k-dns records ZONE [PFAD]\n"
	"  ice2k-dns add ZONE PFAD \"NAME IN TYP DATEN\"\n"
	"  ice2k-dns modify ZONE NAME TYP DATEN \"NAME IN TYP DATEN\"\n"
	"  ice2k-dns delete ZONE NAME TYP DATEN\n"
	"  ice2k-dns create-zone NAME ad|file [SERVER]\n"
	"  ice2k-dns delete-zone NAME\n"
	"  ice2k-dns flush\n";

static const char* typeText(const dns::Zone& z) {
	switch (z.type) {
	case dns::ZoneType::Primary: return z.adIntegrated ? "Active Directory-integriert" : "Primär";
	case dns::ZoneType::Secondary: return "Sekundär";
	case dns::ZoneType::Stub: return "Stub";
	case dns::ZoneType::Forward: return "Weiterleitung";
	default: return "Andere";
	}
}

int main(int argc, char** argv) {
	std::vector<std::string> a(argv + 1, argv + argc);
	dns::Server srv(runCommand);
	std::string err;
	const std::string cmd = a.empty() ? "" : a[0];
	auto all = [&] {
		std::vector<dns::Zone> v = srv.fileZones();
		if (srv.isDc()) { std::string e; for (auto& z : srv.adZones(e)) v.push_back(z); if (!e.empty()) err = e; }
		return v;
	};
	if (cmd == "zones" && a.size() == 1) {
		json::array o;
		for (auto& z : all()) {
			json::array m;
			for (auto& s : z.masters) m.push_back(json::value(s));
			o.push_back(json::object{ { "name", z.name }, { "type", typeText(z) }, { "ad", z.adIntegrated }, { "reverse", z.isReverse }, { "editable", z.editable() }, { "masters", m } });
		}
		if (o.empty() && !err.empty()) return fail(err);
		return print(json::object{ { "dc", srv.isDc() }, { "zones", o }, { "warning", err } });
	}
	if (cmd == "flush" && a.size() == 1) return srv.flushCache(err) ? 0 : fail(err);
	if (cmd == "create-zone" && (a.size() == 3 || a.size() == 4)) {
		if (!dns::validZoneName(a[1])) return fail("Der Zonenname ist ungültig.");
		if (a[2] == "ad") return srv.isDc() ? (srv.createAd(a[1], dns::Scope::Domain, err) ? 0 : fail(err)) : fail("Dieser Server ist kein Domänencontroller.");
		std::string host = a.size() == 4 ? a[3] : "";
		if (host.empty()) { runCommand({ "hostname", "-f" }, host); while (!host.empty() && isspace((unsigned char)host.back())) host.pop_back(); }
		return a[2] == "file" ? (srv.createPrimary(a[1], host, err) ? 0 : fail(err)) : fail(USAGE);
	}
	if (a.size() < 2) { fputs(USAGE, stderr); return 2; }
	dns::Zone zone;
	bool found = false;
	for (auto& z : all()) if (z.name == a[1]) { zone = z; found = true; break; }
	if (!found) return fail("Die Zone \"" + a[1] + "\" gibt es nicht." + (err.empty() ? "" : "\n" + err));
	if (cmd == "records" && a.size() <= 3) {
		json::array o;
		for (auto& r : srv.records(zone, a.size() == 3 ? a[2] : ""))
			o.push_back(json::object{ { "name", r.name }, { "rawName", r.rawName }, { "type", r.type }, { "rawType", r.rawType }, { "data", r.data }, { "rawData", r.rawData }, { "folder", r.isFolder } });
		return print(o);
	}
	if (cmd == "delete-zone" && a.size() == 2) return srv.deleteZone(zone, err) ? 0 : fail(err);
	if (!zone.editable()) return fail("Diese Zone lässt sich hier nicht bearbeiten. Ändern Sie sie auf ihrem Masterserver.");
	if (cmd == "add" && a.size() == 4) return srv.addRecord(zone, a[2], a[3], err) ? 0 : fail(err);
	if ((cmd == "delete" && a.size() == 5) || (cmd == "modify" && a.size() == 6)) {
		dns::Record r;
		r.rawName = a[2]; r.rawType = a[3]; r.rawData = a[4];
		return (cmd == "delete" ? srv.deleteRecord(zone, r, err) : srv.modifyRecord(zone, r, a[5], err)) ? 0 : fail(err);
	}
	fputs(USAGE, stderr);
	return 2;
}
