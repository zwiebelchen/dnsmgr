// backup.h -- "Sichern..." und "Wiederherstellen..." (ab Windows Server 2003)
// Ein Unterordner je Sicherung: Konfiguration und Leases. Die Skripte laufen
// als root auf dem verwalteten Server, auch wenn er nicht der eigene ist.
#pragma once
#include "../common/edition/edition.h"
#include "../common/ui/dlg.h"

namespace dhcpbackup {

static const char* const DEFAULT_DIR = "/var/lib/ice2k/dhcp-sicherung";

// $1 Ordner, $2 Konfiguration, $3 Leases, $4 Namenszusatz; gibt den neuen Ordner aus
static const char* const BACKUP = R"SH(
set -e
umask 077
[ -f "$2" ] || { echo "Die Konfiguration $2 fehlt."; exit 1; }
mkdir -p "$1"
ziel="$1/$(date +%Y-%m-%d_%H-%M-%S)$4"
mkdir "$ziel"
cp "$2" "$ziel/kea-dhcp4.conf"
for f in "$3" "$3".1 "$3".2; do [ -f "$f" ] && cp "$f" "$ziel/$(basename "$f")"; done
sync "$ziel" 2>/dev/null || true
echo "$ziel"
)SH";

// $1 Ordner; eine Zeile je Sicherung: Pfad<TAB>Leases
static const char* const LISTING = R"SH(
for d in "$1" "$1"/*/; do d="${d%/}"; [ -f "$d/kea-dhcp4.conf" ] && printf '%s\t%s\n' "$d" "$(cat "$d"/kea-leases4.csv* 2>/dev/null | grep -c '^[0-9]')"; done; true
)SH";

// $1 Sicherung, $2 Konfiguration, $3 Leases. "cat >" statt cp: Eigentümer und
// Rechte der vorhandenen Dateien bleiben, Kea läuft nicht als root.
static const char* const RESTORE = R"SH(
set -e
[ -f "$1/kea-dhcp4.conf" ] || { echo "In $1 liegt keine DHCP-Sicherung."; exit 1; }
if [ -x /usr/sbin/kea-dhcp4 ]; then
  probe="$2.ice2k-pruefung"; cat "$1/kea-dhcp4.conf" > "$probe"
  als=; ! chown _kea "$probe" 2>/dev/null || als="setpriv --reuid=_kea --regid=_kea --init-groups"   # wie der Dienst
  if ! out=$($als /usr/sbin/kea-dhcp4 -t "$probe" 2>&1); then rm -f "$probe"; echo "Kea lehnt die gesicherte Konfiguration ab:"; echo "$out" | grep -i error | tail -3; exit 1; fi
  rm -f "$probe"
fi
systemctl stop kea-dhcp4-server >/dev/null 2>&1 || true
neu=; [ -f "$2" ] || neu=1
cat "$1/kea-dhcp4.conf" > "$2"
[ -z "$neu" ] || chmod 640 "$2"
[ -z "$neu" ] || chown root:_kea "$2" 2>/dev/null || true
rm -f "$3".1 "$3".2 "$3".completed "$3".output "$3".pid
for f in "$1"/kea-leases4.csv*; do
  [ -f "$f" ] || continue
  z="$(dirname "$3")/$(basename "$f")"; cat "$f" > "$z"; chown --reference="$(dirname "$3")" "$z"
done
[ -f "$1/kea-leases4.csv" ] || rm -f "$3"
)SH";

static bool run(const char* script, std::vector<std::string> args, std::string& out) {
	std::vector<FXString> a = { "sh", "-c", script, "sh" };
	for (auto& x : args) a.push_back(x.c_str());
	out.clear();
	const int rc = runAsRootCaptured(a, out);
	while (!out.empty() && (out.back() == '\n' || out.back() == '\r')) out.pop_back();
	return rc == 0;
}

static bool okDir(ice2kui::Dlg& d, const std::string& p) {
	return p.size() > 1 && p[0] == '/' ? true : d.fail("Geben Sie einen vollständigen Pfad auf dem Server an, z.B. " + std::string(DEFAULT_DIR) + ".");
}

static void backup(FXWindow* owner) {
	ice2kui::Dlg d(owner, "DHCP-Datenbank sichern");
	FXTextField* f = nullptr;
	std::string made;
	d.okCancel([&] {
		const std::string p = ice2kui::trimmed(f->getText());
		if (!okDir(d, p)) return false;
		return run(BACKUP, { p, KEA_CONF, LEASE_FILE, "" }, made) ? true : d.fail("Die Datenbanksicherung ist fehlgeschlagen:\n\n" + made);
	});
	ice2kui::text(&d, "Bereiche, Optionen, Reservierungen und Leases werden in einem neuen\nUnterordner gesichert. Der DHCP-Dienst läuft dabei weiter.");
	ice2kui::text(&d, "&Ordner auf dem Server:");
	f = ice2kui::field(&d, DEFAULT_DIR, 52);
	d.focus(f);
	if (d.execute(PLACEMENT_OWNER)) ice2kui::information(owner, MBOX_OK, "DHCP", "Die Datenbank wurde gesichert:\n%s\n\nKopieren Sie den Ordner auch auf ein anderes Gerät.", made.c_str());
}

// true: Anzeige neu laden
static bool restore(FXWindow* owner) {
	ice2kui::Dlg d(owner, "DHCP-Datenbank wiederherstellen");
	FXTextField* f = nullptr;
	mmc::List* list = nullptr;
	std::vector<std::string> paths;
	std::string chosen;
	d.okCancel([&] {
		const int r = list->currentRow();
		if (r < 0) return d.fail("Wählen Sie eine Sicherung aus.");
		chosen = paths[r];
		return true;
	});
	new FXFrame(&d, LAYOUT_FIX_WIDTH | LAYOUT_FIX_HEIGHT, 0,0,430,1);   // Mindestbreite
	ice2kui::text(&d, "&Ordner auf dem Server:");
	FXHorizontalFrame* row = ice2kui::row(&d);
	f = ice2kui::field(row, DEFAULT_DIR);
	auto fill = [&] {
		const std::string p = ice2kui::trimmed(f->getText());
		if (!okDir(d, p)) return;
		std::string out;
		run(LISTING, { p }, out);
		list->clearItems(); paths.clear();
		std::istringstream in(out);
		std::vector<std::string> lines;
		for (std::string l; std::getline(in, l); ) if (l.find('\t') != std::string::npos) lines.push_back(l);
		std::sort(lines.rbegin(), lines.rend());      // neueste zuerst
		for (auto& l : lines) {
			const size_t t = l.find('\t');
			paths.push_back(l.substr(0, t));
			list->appendItem((l.substr(l.rfind('/', t) + 1, t - l.rfind('/', t) - 1) + "\t" + l.substr(t + 1)).c_str());
		}
	};
	d.button(row, "&Anzeigen", fill);
	list = ice2kui::listBox(&d, 170, { { "Sicherung", 290 }, { "Leases (Einträge)", 120 } });
	fill();
	if (!d.execute(PLACEMENT_OWNER)) return false;
	if (ice2kui::question(owner, MBOX_YES_NO, "DHCP",
	        "Die Sicherung ersetzt alle Bereiche, Optionen, Reservierungen und Leases auf diesem Server.\n"
	        "Der DHCP-Dienst wird dazu beendet und neu gestartet. Der jetzige Stand wird vorher gesichert.\n\n"
	        "Möchten Sie den Vorgang fortsetzen?") != MBOX_CLICKED_YES) return false;
	std::string out, before;
	const bool have = remote::access(KEA_CONF, F_OK) == 0;
	if (have && !run(BACKUP, { DEFAULT_DIR, KEA_CONF, LEASE_FILE, "_vor-Wiederherstellung" }, before)) {
		ice2kui::error(owner, MBOX_OK, "DHCP", "Der jetzige Stand konnte nicht gesichert werden. Es wurde nichts geändert.\n\n%s", before.c_str());
		return false;
	}
	if (!run(RESTORE, { chosen, KEA_CONF, LEASE_FILE }, out)) {
		ice2kui::error(owner, MBOX_OK, "DHCP", "Die Datenbank wurde nicht ordnungsgemäß wiederhergestellt:\n\n%s", out.c_str());
		return true;
	}
	const bool up = restartKeaService();
	const std::string note = before.empty() ? "" : "\n\nDer vorherige Stand liegt in\n" + before;
	if (up) ice2kui::information(owner, MBOX_OK, "DHCP", "Die Datenbank wurde ordnungsgemäß wiederhergestellt.%s", note.c_str());
	else ice2kui::warning(owner, MBOX_OK, "DHCP", "Die Datenbank wurde wiederhergestellt, aber der Dienst kea-dhcp4-server\nkonnte nicht gestartet werden.%s", note.c_str());
	return true;
}

} // namespace dhcpbackup
