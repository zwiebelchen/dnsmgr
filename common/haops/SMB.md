# SMB3 and file server HA / SMB3 und Dateiserver-HA

The SMB3 settings dialog lives in Computer Management (Shared Folders / Shares) from Server 2012, and is also opened from the corresponding Server Manager role service. It keeps existing share creation in compmgmt; the shared backend is installed by ice2k-cli. No separate program. It does not configure Samba AD domain controllers.

## Deutsch

> **CTDB auf OCFS2/O2CB ist gesperrt.** CTDB hält seinen Cluster-Lock mit
> POSIX-Sperren (`fcntl`). OCFS2 gibt sie mit dem Stack O2CB nur auf dem
> eigenen Knoten weiter; clusterweit sind dort allein `flock`-Sperren. Zwei
> getrennte Knoten könnten den Lock also gleichzeitig halten (Split-Brain).
> Assistent, Worker und Admin Center richten deshalb weder O2CB noch CTDB
> noch die davon abhängige Continuous Availability ein und starten CTDB
> nicht. Status, Vorschau und Beenden gehen weiter. Frei wird die Sperre nur
> mit dem Cluster-Stack `pcmk` (Pacemaker/DLM) in
> `/sys/fs/ocfs2/cluster_stack`; den richtet ice2k noch nicht ein. Belege:
> [ocfs2-users 2011](https://oss.oracle.com/pipermail/ocfs2-users/2011-January/004911.html),
> [ocfs2-devel 2013](https://oss.oracle.com/pipermail/ocfs2-devel/2013-August/009270.html).

Computerverwaltung > System > Freigegebene Ordner bzw. Freigaben > SMB3- und Dateiserver-HA-Einstellungen. Je Freigabe über Kontextmenü; Server-Manager öffnet denselben Dialog. Die gemeinsamen Worker liegen im vorhandenen Paket ice2k-cli. Im Admin Center: Dateien und Dateifreigabe > SMB3 / Datei-HA. Der native Dialog ist nur lokal verfügbar.

1. Status zeigt effektive Samba-Version/Serverrolle, SMB3-Multichannel,
   Mindestprotokoll, Verschlüsselung, CA, Freigaben, Pakete, CTDB-Status,
   Public-IP-Zuordnung und OCFS2-Mounts. Unbekannt bedeutet nicht gesund.
2. Samba 4.25 aus den **bereits konfigurierten** Debian-13-Backports
   installieren/aktualisieren: APT-Simulation mit allen passenden Samba-,
   Winbind-, CTDB- und VFS-Paketen, Versionsgleichheit, exakte Vorschau,
   Wartungsfenster bestätigen. Kein stilles Repository/AD-DC-Upgrade.
   Paketinstallation kann Dienste starten. Inventar auch älterer Versionen.
3. Globale Multichannel-Option, optional SMB3-Mindestprotokoll und SMB-
   Verschlüsselung global/je einfacher Freigabe. Ohne explizite Auswahl
   bleibt die bisherige Mindestversion erhalten. Konfiguration nur bei
   gestopptem Samba/CTDB: testparm prüft vorgeschlagene Datei und effektive
   Parameter; Original bleibt als root-geschützte Sicherung, atomarer
   Austausch. Komplexe Includes/Registry/Vererbung bleiben unberührt.
4. **Experimentelle CA:** nur Samba 4.25+ mit echtem Parameter
   `persistent handles` und `continuous availability`, dedizierter
   Unterordner einer tatsächlich gemounteten OCFS2-FS-UUID, kein lokaler
   POSIX-/NFS-Schreiber. Setzt kernel oplocks/kernel share modes/posix locking
   auf no, durable handles=yes. Keine künstliche Capability-Ankündigung.
   Mehr Latenz, alle Knoten gleich konfigurieren, echtes Handle-/Locking-/
   Failover-Verhalten prüfen. CA deaktivierbar, Locking nicht blind
   zurückgesetzt (Original-Sicherung prüfen). Kein Produktionsversprechen.
5. O2CB-Tools anbieten, neue Mitgliedschaft als Vorschau aus Knotenname/
   Private-IP erzeugen, optional neue cluster.conf schreiben und bei
   vorbereitetem Kernel/ConfigFS registrieren. Bestehende Konfiguration
   nicht überschrieben; keine LUN formatieren, partitionieren, mounten oder
   automatische Heartbeat-/Self-Fencing-Konfiguration. O2CB-Cluster/OCFS2
   vorher bereitstellen; echte lokale/globale Heartbeat- und
   Lock-Kohärenz-Tests (ping_pong) erforderlich.
6. CTDB aus denselben Knoten und öffentlichen IPv4-Adressen im getrennten
   Netz vorbereiten; identische Freigaben/AD-Member-SID/idmap auf allen
   Hosts, keine AD-DCs. Gemeinsame OCFS2-FS-UUID und exakter Mountpoint
   geprüft, cluster lock auf dedizierter Datei auf Shared Storage. Nur neue
   oder unveränderte Paket-Konfigurationen (dpkg-Prüfsumme) übernehmen.
   Keine weitere VIP-Verwaltung. Mount-Guard für CTDB und smbd verifiziert
   OCFS2/UUID beim Start und Bindung an Mount-Unit; kein lokaler Fallback.
   Automatischen Dienststart deaktivieren, bewusst CTDB starten, alle
   Knoten/IPs prüfen und dann Samba-Event (50.samba) über CTDB aktivieren.
   Keine automatische Synchronisation von Änderungen zwischen Hosts.
   Bei Teilfehlern Status/Sicherungen prüfen; Dienste können deaktiviert
   bleiben, nicht blind erneut ausführen.

## English

> **CTDB on OCFS2/O2CB is blocked.** CTDB holds its cluster lock with POSIX
> locks (`fcntl`). With the O2CB stack, OCFS2 honours them on the local node
> only; just `flock` is cluster-wide. Two partitioned nodes could hold the
> lock at once (split brain). Wizard, worker and Admin Center therefore do not
> configure O2CB, CTDB or dependent continuous availability and do not start
> CTDB. Status, preview and stop still work. Only the `pcmk` stack
> (Pacemaker/DLM) in `/sys/fs/ocfs2/cluster_stack` lifts the block; ice2k does
> not set it up yet. Sources:
> [ocfs2-users 2011](https://oss.oracle.com/pipermail/ocfs2-users/2011-January/004911.html),
> [ocfs2-devel 2013](https://oss.oracle.com/pipermail/ocfs2-devel/2013-August/009270.html).

Inventory effective SMB policy, server role, installed versions, CTDB state,
public IPs and OCFS2 mounts. Install Samba 4.25 with matching Winbind/CTDB/VFS
packages from configured trixie-backports only after reviewing the exact APT
simulation and maintenance confirmation; no DC upgrades or repository edits.
Package installation can start services. Configure multichannel, optional
SMB3 minimum, and global/per-share encryption on stopped file services;
validate actual parameters with testparm and atomically replace a simple
smb.conf with a protected backup. Includes, registry and inheritance are
not edited. CA is experimental: supported persistent handles and continuous
availability, SMB-exclusive dedicated OCFS2 subdirectory, kernel oplocks/
kernel share modes/posix locking disabled, durable handles enabled, no local
or NFS writers. Turning CA off does not silently revert locking settings.

Preview and optionally write/register new O2CB membership. An existing
properly prepared OCFS2 filesystem, verified identity/UUID, real self-fencing
and cross-node lock tests are prerequisites; no format, partition, mount or
automatic heartbeat configuration. Configure CTDB with identical private node
list, public addresses on separate network and shared lock. Require matching
AD identity/SID/idmap, no AD DCs, no competing VIP ownership. Only pristine
vendor conffiles or absent files can be installed; save backups. CTDB/smbd
mount dependencies and startup guards ensure exact OCFS2/UUID, never a
local fallback directory. Disable independent autostart, explicitly start
CTDB, verify all nodes and enable native 50.samba event. No distributed
configuration sync. Partial setup requires inspection before retrying.

Real Samba 4.25, SAN/OCFS2, O2CB/CTDB, Windows multichannel, encryption and
persistent handle failover tests remain outstanding. Unit tests check config
preservation, capability guards, CA parameters, mount identity and network
plan. See docs/ha-plan-de.md and docs/ha-plan-en.md for acceptance criteria.
