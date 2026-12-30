# Failovercluster-Manager

Nachbau des Failovercluster-Managers aus Windows Server 2008 R2
(`CluAdmin.msc`) in C++/FOX. Symbole und Titel stammen aus der deutschen
`CluAdmin.msc`; die Texte der Seiten und Assistenten sind dem Original
nachempfunden, weil dessen .NET-Dateien nicht vorlagen. Den Cluster selbst
betreiben Pacemaker, Corosync und PCS, auch wenn das Fenster zu ist.

    make && sudo make install
    clustermgr
    clustermgr --computer=admin@srv2   # auf dem anderen Server muss das Paket installiert sein

| Zweig | Inhalt |
|---|---|
| Startseite | Konfiguration überprüfen, Cluster erstellen, diesen Server als Zeugen einrichten |
| Dienste und Anwendungen | Clusteradressen und Dienste (Apache, nginx, HAProxy, Caddy), online/offline, Abhängigkeiten |
| Knoten | Status, Anhalten und Fortsetzen (Pacemaker-Standby) |
| Quorum | Stimmen, Zeuge (QNetd, bei zwei Knoten nötig) |
| Fencing | IPMI-Kennwort, Geräte, Test mit echtem Neustart |
| Clusterfähiges Aktualisieren | ab `tools=srv12`: Knoten leeren, Updates, Neustart, wieder aufnehmen |
| Clusterereignisse | Warnungen und Fehler der letzten 24 Stunden aus dem Journal |
| Gemeinsame Adresse (Zusatz) | Keepalived für zwei unabhängige Server, ohne Cluster |

`clustermgr.cpp` ist die Oberfläche, `worker.py` nimmt Anfragen als JSON
entgegen und läuft als root, `core.py` prüft jede Änderung noch einmal selbst.
`make test` prüft den Kern. Die Oberfläche ist mit nachgebildetem
Clusterstatus durchgespielt; ein echter Mehrknoten-Test steht aus.
The user interface is German, like the other consoles.

## Setup / Einrichtung

1. On two to sixteen fresh, dedicated hosts install the console. Choose
   Cluster erstellen; it offers to install missing packages. APT installs only missing
   Pacemaker, Corosync, PCS, CLI and resource-agent packages after explicit
   approval. Packages may start services. The pilot refuses existing Corosync
   configuration or non-inactive cluster services, including a distro-created
   configuration; no automatic removal or overwrite.
2. Ensure unique DNS names, IPv4, time synchronization, isolated trusted
   cluster and administrator networks and firewall rules (including PCS on
   TCP 2224). On each node run Cluster erstellen > Diesen Knoten vorbereiten to set the same strong hacluster
   password and start/enable pcsd. Do not expose pcsd publicly. No password in
   command arguments or displayed output. PCS peer authentication uses its
   native mechanism; this is not independently verified node identity.
3. On one node run Cluster erstellen > Cluster aus vorbereiteten Knoten erstellen, enter name and all prepared node DNS
   names (including the local machine). Confirm and enter the shared
   hacluster password. PCS authenticates nodes, creates the cluster and
   starts/enables it. No --force, no resource creation or policy bypass.
   Errors require checking actual status before retrying.
4. Inspect the nodes, resources, quorum, STONITH and registered fence agents.
   Use Quorum and Fencing described below; real fencing tests are required.
   Standby/unstandby and creation of a **disabled** IPaddr2 IPv4 VIP require
   quorum, safe quorum policy, visible healthy active fence device and the
   operator explicitly confirming that actual fencing was tested. Verify
   the VIP is free on all nodes and in the network. The assistant manages only explicitly selected stateless resources; no shared storage changes. No automatic quorum or
   STONITH disabling, no forced node removal or cluster destruction.

Existing clusters can be inspected without initializing them. State is not
inferred from installed packages. CIB XML is parsed inside the privileged
worker; password-bearing configuration is not shown in the GUI.

## Service-specific HA / Dienstspezifische HA

See [DE](../docs/ha-plan-de.md) and [EN](../docs/ha-plan-en.md) for the full
architecture and acceptance criteria. Prefer Keepalived only for VIP-level
redundancy and native replication (AD, DNS, Kea, PostgreSQL, Keycloak).
Proxmox continues managing VM HA. SMB/CTDB/OCFS2 and DRBD are separate
roadmap items; no shared filesystem is initialized here.

## Erweiterung / Extension: Quorum, fencing, dependencies, VRRP

**DE:** Zwei Datenknoten sind mit unabhängigem QNetd-Zeugen vorgesehen.
Auf einem separaten, unkonfigurierten Host im Verwaltungsnetz QNetd-Pakete
installieren und den Zeugen einrichten (TCP 2224/5403, gleiche Zeitbasis).
Den neuen Zwei-Knoten-Cluster ohne Nutzressourcen erstellen. Über Quorum/Fencing
Zeugen verbinden (ffsplit, PCS-Authentifizierung). Erst bei drei erwarteten
Stimmen, QDevice-Flag, TLS-verbundenem Zeugen und ohne 2Node-Flag sind
Ressourcenaktionen erlaubt. Zeuge ersetzt kein Fencing.

Auf jedem Knoten IPMI-Agent installieren und für jedes BMC dasselbe
Kennwortskript (root-only, keine Überschreibung) unter
`/etc/ice2k/cluster-fence/<ressource>.sh` hinterlegen. IPMI LAN+ Cipher 17 und
korrekte physische BMC-Zuordnung vorher prüfen. Für jeden cluster host
Fence-Gerät hinzufügen. Das CIB enthält nur Skriptpfade, keine BMC-Kennwörter.
Test eines **anderen** Knotens erfordert den exakten Knotennamen, leeren Cluster,
Wartungsfenster; es ist ein echter Neustart. Alle Knoten real testen.
Ressourcen (IPaddr2, apache2/nginx/haproxy/caddy) zunächst deaktiviert anlegen,
vor Aktivierung den unabhängigen Dienststart deaktivieren, Reihenfolge und
zwingende gemeinsame Platzierung prüfen. Nur einfache Ressourcen werden
aktiviert/deaktiviert. Keine Änderung fremder Quorum- oder Fencing-Regeln.

Keepalived: optionales Paket, zwei unabhängige zustandslose Web-/Proxy-Hosts,
jeweils eigene Unicast-IP und Peer-IP im gleichen Subnetz, gemeinsame freie VIP,
gleiche eindeutige VRID und unterschiedliche Priorität. BACKUP/nopreempt,
Systemd-Dienstprüfung als Baseline, kein Ende-zu-Ende-Check. Konfiguration
wird validiert, nicht überschrieben und nicht automatisch gestartet; Start/
Stopp explizit. VRRP-Protokoll 112 beschränken, Netzpartition testen.
Keine gemeinsame Disk, keine CTDB-/Pacemaker-VIP. Keine Sitzungsreplikation.

**EN:** Two data nodes require an independent QNetd witness. On that separate
unconfigured management-network host install witness prerequisites, initialize
QNetd (TCP 2224/5403), create an empty two-node cluster and attach the witness
using ffsplit. Resource changes require three expected votes, QDevice flag,
TLS connected witness and no 2Node override. A witness is not fencing.
Install IPMI agent and stage the same protected password script for each BMC
on **every** node. Verify physical BMC mapping and LAN+ cipher 17 support.
Add one fence device per node; only script paths appear in the CIB. A fencing
test reboots a peer; type its name, stop all workloads and confirm maintenance.
Create VIP or supported stateless web/proxy resources disabled; disable
independent startup, configure mandatory ordering/colocation and explicitly
enable. Keepalived supports a new unicast VRRP pair of independent stateless
web/proxy hosts with matching VRID/VIP, different priority, mirrored source/peer,
BACKUP/nopreempt and systemd process health. Validate first, start/stop explicitly,
no overwrite. Restrict protocol 112, test partitions; no shared storage or
overlapping VIP ownership. A process check does not prove end-to-end availability.

## Status / Grenzen
Unit tests cover parsing, safety gates and commands. No live Pacemaker,
IPMI, QNetd or VRRP test has been performed here; not production-certified.
No automatic updates of existing configuration, no generic storage/VM resource
activation, no arbitrary fence agent or credential synchronization. Other
profiles and deeper events/storage/network diagnostics remain separate.


## Rollierende Knotenwartung (DE)

Im vorhandenen Failover-Clustermanager ab Server-Manager-Profil 2012 unter
**Clusterfähiges Aktualisieren**: jeweils lokal auf genau einem Knoten arbeiten.
Vorher getestetes Fencing, unabhängigen Zeugen bei zwei Datenknoten, Sicherung,
Kapazität, Replikation und separate HA-Dienste (CTDB/OCFS2, DRBD, Keepalived,
Kea, AD etc.) überprüfen; diese werden nicht automatisch drainiert. In einem
separaten Testcluster Paket- und Mischversionskompatibilität überprüfen.
1. Lokalen Knoten prüfen; alle Mitglieder müssen online/sauber sein.
2. Drain: dauerhaften Pacemaker-Standby setzen. Auf vollständige Verschiebung
   aller Ressourcen und aktive Fence-Ressource auf einem Peer warten.
3. Paketlisten aktualisieren; APT-Vorschau prüfen. Kein Paketentfernen, keine
   neuen Pakete, keine Cluster-Stack-Major-Wechsel, kein Distributionsupgrade.
   Exakten Knotennamen und Mischbetrieb bestätigen. Vor Ausführung prüft der
   Worker Plan-Hash, Quorum und Ressourcen erneut. Konfigurationsdateien werden
   bei Konflikt beibehalten; Paket-Skripte können Dienste neu starten.
4. Bei Bedarf ausdrücklich lokalen Knoten neu starten. Standby bleibt
   über Neustart erhalten. Neu anmelden und Status prüfen.
5. Rejoin erst bei sauberem Cluster, ohne offene dpkg-Transaktion oder
   Neustartmarkierung und nach bestätigtem Dienst-/Storage-/Replikationstest.
   Erst nach erfolgreichem Rejoin den nächsten Knoten bearbeiten.

Standardquorum mit einer Stimme pro Datenknoten wird zusätzlich anhand der
Corosync-Mitgliederliste überprüft. Keine parallele lokale Wartungsaktion
(im Worker gesperrt), keine automatische Fortsetzung, keine automatische
Recovery/rollback. Verliert der Cluster eine weitere Stimme oder wird eine
Ressource fehlerhaft, blockiert der nächste Schritt. Manuelle Schritte
außerhalb des Assistenten können die Schutzvorkehrungen umgehen.
Nicht garantiert unterbrechungsfrei; bei Fehlern Standby belassen und Ursache
untersuchen. Live-Tests von APT, Reboot, Fencing und Anwendungsfailover offen.

## Rolling node maintenance (EN)

In the existing Failover Cluster Manager from Server Manager profile 2012,
select **Clusterfähiges Aktualisieren**. Work locally on exactly one node at a time.
Verify tested fencing, independent witness for two-node clusters, backups,
capacity, replication and separate HA services (CTDB/OCFS2, DRBD, Keepalived,
Kea, AD etc.); they are not automatically drained. Test package and mixed
version compatibility on a staging cluster.
1. Check local node; all members must be online and clean.
2. Drain into persistent Pacemaker standby. Wait for all resources to leave
   the node and an active fencing resource on a peer.
3. Refresh package lists and review APT simulation. No removals, new packages,
   cluster-stack major version changes or distribution upgrades. Type node
   name and attest mixed-version compatibility. Worker rechecks plan hash,
   quorum and resource placement. Existing configuration is retained on
   conflicts; package scripts may restart services.
4. Explicitly reboot local node if required. Standby persists across reboot.
   Log in again and check status.
5. Rejoin only with clean cluster, no incomplete dpkg transaction or reboot
   marker, and confirmed service/storage/replication tests. Proceed to the next
   node only after successful rejoin.

Standard one-vote membership and projected quorum verified from Corosync.
Concurrent local maintenance operations are locked; no automatic continuation,
recovery or rollback. The next step blocks on a failed resource or unsafe
quorum. Actions outside the wizard can bypass its checks.
No zero-downtime guarantee; leave a failed node in standby and investigate.
Live APT, reboot, fencing and application failover tests outstanding.
