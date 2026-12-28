// apply.cpp -- siehe apply.h
#include "apply.h"
#include "../common/remote/remote.h"

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <unistd.h>

namespace sysrun {

static std::string q(const std::string& s) { return quote(s); }

static const char* const SCRIPT = R"(
T=$1; E=/etc/apache2
S=$(mktemp -d /run/ice2k-inetmgr.XXXXXX) && cp -a "$E" "$S/alt" || exit 3
undo() { for p in sites-available sites-enabled mods-enabled ports.conf; do rm -rf "$E/$p"; cp -a "$S/alt/$p" "$E/$p"; done; }
end() { rm -rf "$S"; exit "$1"; }
if ! bash -e "$T/steps" >"$S/out" 2>&1; then cat "$S/out"; undo; end 2; fi
if ! apache2ctl configtest >"$S/out" 2>&1; then grep -v AH00558 "$S/out"; undo; end 1; fi
if systemctl is-active -q apache2; then
	if ! systemctl reload apache2 >"$S/out" 2>&1; then
		cat "$S/out"; undo; systemctl restart apache2 >/dev/null 2>&1; end 4
	fi
fi
end 0
)";

bool apply(const Change& c, std::string& error) {
	char dir[] = "/tmp/ice2k-inetmgr.XXXXXX";     // nur für diesen Benutzer lesbar
	if (!mkdtemp(dir)) { error = "Es konnte kein temporärer Ordner angelegt werden."; return false; }
	const std::string t = dir;
	std::ostringstream steps;
	int n = 0;
	for (auto& d : c.dirs) steps << "install -d -m 755 " << q(d) << "\n";
	for (auto& f : c.files) {
		const std::string name = t + "/" + std::to_string(n++);
		std::ofstream(name, std::ios::binary) << f.second;
		// Rechte einer vorhandenen Datei bleiben, neue sind lesbar für alle.
		steps << "[ -e " << q(f.first) << " ] || install -m 644 /dev/null " << q(f.first) << "\ncat " << q(name) << " > " << q(f.first) << "\n";
	}
	for (auto& m : c.modules) steps << "a2enmod -q " << q(m) << "\n";
	for (auto& s : c.disable) steps << "a2dissite -q " << q(s) << "\n";
	for (auto& r : c.remove) steps << "rm -f " << q(r) << "\n";
	for (auto& s : c.enable) steps << "a2ensite -q " << q(s) << "\n";
	std::ofstream(t + "/steps") << steps.str();
	std::string out;
	const int rc = remote::push(t, out) ? run({ "bash", "-c", SCRIPT, "bash", t }, out, true) : 3;
	remote::drop(t);
	while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
	if (rc == 0) return true;
	error = rc == 1 ? "Apache lehnt die Konfiguration ab:\n\n" : rc == 4 ? "Apache konnte die Konfiguration nicht laden:\n\n" : "Die Änderung ist fehlgeschlagen:\n\n";
	error += (out.empty() ? "Keine Root-Rechte oder kein Zugriff auf /etc/apache2." : out) + "\n\nDer vorherige Stand wurde wiederhergestellt.";
	return false;
}

} // namespace sysrun
