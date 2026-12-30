# Zielarchitektur für Hochverfügbarkeit (HA)

Planungsstand 29.12.2026; erster Pacemaker-Pilot in clustermgr implementiert. Gehört zu
[Roadmap 16, 17, 31, 32, 34, 38, 40, 41 und 57](roadmap.md).
Die bestehende Serververwaltung soll die vorhandenen Linux-Mechanismen
verwalten, nicht die Cluster-Entscheidung selbst neu implementieren.

## Grundprinzipien

- **Keepalived/VRRP** eignet sich für eine virtuelle IP (VIP); Healthchecks
  müssen den tatsächlichen Dienst prüfen. Eine VIP repliziert keine Daten,
  synchronisiert keine Sitzungen und garantiert kein Fencing. Vorhandene
  Konfiguration zuerst inventarisieren, nicht überschreiben.
- **HAProxy** für TCP-/HTTP-Lastverteilung, abhängig vom Protokoll und seinen
  Sitzungsanforderungen; bei Bedarf zwei Proxys mit VIP. Keine unüberlegte
  TLS-Terminierung bei Kerberos, SMB oder RDP.
- **Pacemaker/Corosync** für abhängige Ressourcen, Quorum, Platzierung,
  Überwachung, Reihenfolge und automatischen Failover mit Fencing (STONITH).
  Für 2 Datenknoten einen unabhängigen QDevice-/Quorum-Zeugen bzw. geeignete
  Quorum-Konfiguration und getestetes Fencing vorsehen. QDevice ersetzt
  kein Fencing. Kein automatischer Start schreibender Ressourcen bei
  unklarer Dateneigentümerschaft. Bei einer Netzpartition muss eine Seite
  zuverlässig Schreibzugriff verlieren.
- **Native Dienst-HA** bevorzugen, wenn Anwendung selbst Replikation,
  Konsens oder Sitzungsverwaltung bereitstellt. Keine konkurrierenden
  Orchestratoren für dieselbe Ressource (z. B. Proxmox-HA und Pacemaker
  gleichzeitig für eine VM, Keepalived und CTDB für dieselbe VIP).
- **Speicher** und **Dienst** separat planen. FC/iSCSI/NVMe-Multipath
  schützt gegen Pfadfehler, nicht gegen Verlust des Storage-Arrays.
  DRBD oder Backend-Replikation ist kein Backup. Nicht clusterfähige
  Dateisysteme nie auf mehreren Hosts gleichzeitig schreibend mounten.
- Für jede Ressource Ausfallmodell, RTO, RPO und Sitzungsfortbestand
  explizit dokumentieren. Eine Anwendung kann nach Neustart wieder
  erreichbar sein, ohne dass offene Transaktionen/Sitzungen erhalten sind.

## Dienstprofile und Abnahme

| Dienst/Verwaltung | Bevorzugte Architektur | Spezifische Voraussetzungen und Fehler-/Wiederanlauftest |
|---|---|---|
| AD/Kerberos, SYSVOL | Mehrere schreibbare Samba-DCs mit DRS; DNS-SRV, DC Locator; vorhandene SYSVOL-Lösung separat | Kein VIP für die DC-Identität, eigene Namen/IPs und Zeitdienst; SYSVOL-Quelle (PDC), ACLs, GPO, FSMO-Transfer; Ausfall eines DCs, Client-Login, DNS und Replikation nach Rückkehr. Keine automatische FSMO-Seizure oder Kopie der laufenden AD-DB. |
| DNS | AD-integriert: mehrere DCs; BIND-Dateizonen: Primary/Secondary per NOTIFY und IXFR/AXFR mit TSIG, bei Bedarf redundanter Resolver | Clients mit mehreren DNS-Servern, getrennte authoritative/cache Rollen; SOA-Serial, DNSSEC/Schlüssel, Split-DNS; Zone ändern und replizieren, Primary-Ausfall und Auflösung prüfen. Kein Datei-rsync auf laufender AD-Zone. |
| DHCP (Kea) | Native Kea-HA (Hot-Standby oder Load-Balancing) | Leases, Konfiguration, Reservierungen, Relay-Ziele, DDNS und Secrets; DHCPv4/v6 getrennt nach installierter Version prüfen. Peer-Ausfall, Renew/Rebind, Netzpartition, Resync; keine doppelten Zuweisungen. VIP allein reicht nicht. |
| Samba-Dateiserver | CTDB Active/Active mit OCFS2/O2CB auf geeignetem Shared Storage; alternativ Pacemaker Active/Passive mit gefencetem Storage | Einheitliche AD-Mitgliedschaft/Identität, SID/idmap, ACL/xattr, Locks, Freigaben, SPN, DNS und CTDB-Cluster-Lock. Test: offene Dateien, konkurrierende Locks, Client-Reconnect/SMB3, Netzpartition. CTDB repliziert nicht die Dateiinhalte. |
| SMB3 Continuous Availability | Versionsprüfung, isolierte SMB-only-Testfreigabe | Samba 4.25 hat experimentelle Persistent Handles; nicht als Produktionsparität versprechen. Separate Optionen für encryption, multichannel und CA. Keine lokalen/POSIX-/NFS-Schreiber auf einer CA-Freigabe; offene Datei/Fsync beim Knoten- und Pfadausfall testen. |
| NFS | Pacemaker Active/Passive: Storage, mount, NFS, Export, VIP in geregelter Abhängigkeit | Stabile fsid, NFSv4-Serveridentität und Recovery-State, Locks/Grace, idmap/Kerberos; Hard-mount Clients, Failover und Lock-Reclaim testen. CTDB-/Ganesha-Alternative nur nach Backendprüfung. |
| iSCSI-Target / NVMe-oF | Backend-native Controller-HA oder koordinierter Active/Passive-Target-Dienst; Initiator-Multipath | Stabile LUN-WWID bzw. Namespace-Identität/NQN, ACL/Auth, SCSI-PR/ANA soweit unterstützt, keine doppelten unabhängigen Writer. Pfadausfall, Controllerverlust, Reconnect, Reservierungen und Datenintegrität testen. Kein automatisches Formatieren. |
| DRBD / LVM / Dateisysteme | DRBD Single-Primary mit Pacemaker und Quorum/Fencing; unabhängiger Zeuge bei Bedarf | Rollen/UpToDate, Resync, Ressourcen-Ownership und Mount-Abhängigkeit, sichere Promotion; Netzpartition, Diskless, Verlust des Primärhosts und Wiederherstellung testen. Dual-Primary nur mit explizit unterstützt gemeinsamem Dateisystem und getesteter Sperrkoordination. |
| RemoteApp / RDP | Gateway-Farm hinter redundanter TLS-Eingangsschicht; Sitzungsverzeichnis/Broker, Host-Farm | TLS-Zertifikate, Ziel-/Benutzer-ACL, AD/NSS, gemeinsames Profil-/App-Konzept, konsistentes Sitzungsrouting. Reconnect muss zum ursprünglichen lebenden Sitzungshost führen; Hostabsturz verliert dessen Prozesszustand ohne separate Migration. Gateway-Ausfall und Hostausfall getrennt prüfen. |
| Apache / Web Access / Webdienste | Mehrere Backends hinter HAProxy und optional Keepalived | Anwendungsspezifische Session-/DB-/Datei-HA, TLS, Hostnamen, WebSocket, Healthcheck; laufenden Upload/WebSocket und Backendausfall testen. |
| Keycloak / ADFS-Alternative | Keycloak-native Cluster, redundanter Datenbankdienst, Load Balancer | Persistente Daten, Cache/Sessions, gemeinsame Hostname/Issuer-/Signing-Key-Konfiguration, TLS und DB-Failover prüfen. Kein blindes Kopieren von DB-Verzeichnissen. |
| RRAS / NAT / VPN | Firewall-/Routing-HA, Keepalived oder native entsprechende Mechanik (z. B. Bergfried/OPNsense); conntrack bzw. VPN-State separat | Routen, ARP/NDP, NAT-Tabellen, Firewallregeln, ggf. conntrackd, Schlüssel und IPsec-/OpenVPN-Identität; keine Annahme dass VPN/TCP-Sitzungen erhalten bleiben. LAN-/WAN- und Peer-Ausfall testen. |
| RADIUS | Mehrere FreeRADIUS-Server in NAS/Clients konfigurieren | Identische Policies/Secrets, SQL/LDAP/AD-Verfügbarkeit, EAP-TLS-Schlüssel; Auth/Accounting und Duplicate-/Retry-Verhalten prüfen. |
| Druckserver | Active/Passive mit CUPS und VIP, sofern Queue-State konsistent verwaltet | Printer-/Treiberkonfiguration, Spool, Jobstatus; laufende/abgebrochene Jobs nicht automatisch doppelt drucken. |
| FTP | Active/Passive oder getrennte Backends mit konsistentem Speicher/Identität | Passive Portbereiche, TLS, ACL, Upload-Tempdateien und Resume; offene Datenverbindungen und Teiluploads prüfen. |
| Mail/Exchange-Ersatz | Postfix mehrere MX/Relays; Dovecot/SOGo und Datenbank nach unterstützter eigener HA-Architektur | Mailqueue je Knoten, Mailbox-Storage/Locking, Benutzer-IDs, AD, TLS, DKIM und SOGo-Sessions; kein paralleles Schreiben inkonsistenter Mailboxen, Zustellwiederholungen/IMAP-Reconnect testen. |
| DFS/FSRM/Schattenkopien | Native DFS-Namespace-/Referral-Redundanz bzw. Backend-HA; FSRM/Quotas und Snapshot-Zeitpläne pro Owning-Node | DFS-Verweise nicht mit Dateireplikation gleichsetzen; gleiche ACL/Quota-Regeln auf allen Nodes, nur definierter Scheduler; Datenkonsistenz, Freigabe und Wiederherstellung testen. |
| Zertifizierungsstelle | Bewusst kontrollierte Active/Passive-Wiederherstellung oder geeignete PKI, keine einfachen zwei aktiven OpenSSL-CAs | Schutz des CA-Schlüssels, Serial/Index/CRL und Backup konsistent; CRL/AIA redundant veröffentlichen; keine parallele Ausstellung gegen dieselbe unkoordinierte DB, Sperrung/Recovery prüfen. |
| Sicherung | Unabhängige Backupziele, getrennte Fehlerdomäne und definierte Wiederherstellung | Snapshot-Anwendungskonsistenz, RPO, Schlüssel, Retention und Restore-Test. Backupjobs bei HA nur einmal ausführen. |
| VM / Container | Vorhandene Proxmox-HA für VMs/LXC; vorhandenes Orchestrator-Backend für verteilte Container; libvirt ggf. Pacemaker | Quorum, Fencing, Storage, VLAN, Placement, Volumes, Secrets, Healthchecks und Drain; Neustart/Reschedule nicht gleich Live-Migration. Lokales Compose allein ist kein Cluster. |
| Monitoring, Ereignisse, WAC/Servermanager | Mehrere unabhängige Zielverbindungen; redundanter Collector/Proxy nach Bedarf | Historie zentral mit Retention, Alert-Deduplizierung, keine konkurrierenden Mutationen. Bei Ausfall der GUI muss der Cluster weiter autonom arbeiten. |

## Samba: konkrete Storage- und HA-Profile (Punkt 31)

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

CTDB + OCFS2 (mit DLM-Stack statt O2CB) ist ein bevorzugtes Active/Active-Profil bei bereits
redundantem, gemeinsamem SAN-Speicher; der Projektinhaber hat diese
Kombination bereits eingesetzt. Die Profile sind Alternativen, keine
gleichzeitig auf dieselbe Ressource anzuwendenden Mechanismen.

### Samba-Version und Paketbasis

Samba 4.25 ist eine stabile Release-Reihe, seit 4.25.0 vom 24.09.2026.
Debian 13 bietet über `trixie-backports` bereits Samba 4.25.4
(Stand 29.12.2026; Paketversion und Architektur vor der Installation prüfen).
Die bevorzugte Ziel- und Testbasis für Punkt 31 ist daher die aktuelle
gepatchte Samba-4.25-Reihe oder eine später validierte stabile Version aus
den offiziellen Distributionspaketen, einschließlich passender CTDB-,
Winbind- und VFS-Pakete. Kein eigener Samba-Build erforderlich. Die
Installation aus Backports ist eine ausdrückliche Administratorentscheidung
mit Paket-/Update-Vorschau; keine stillen Upgrades vorhandener DCs oder
Dateiserver. Alle Clusterknoten sollen eine kompatible, konsistente
Paketversion verwenden. Ältere unterstützte Installationen bei Inventarisierung
und normalen Funktionen weiter verwalten; fehlende Features deaktivieren.

Die stabile Release-Reihe darf nicht mit der Reife jeder neuen Funktion
gleichgesetzt werden: Persistent Handles/Continuous Availability sind in
4.25 weiterhin als experimentell dokumentiert. Wir integrieren sie als
explizit aktivierbare und getestete Option für dedizierte SMB-only-Freigaben,
mit tatsächlicher `testparm`-/Versionsprüfung (nicht nur anhand der
Versionsnummer). Standard-Freigaben behalten die bisherigen Locking-
und Interoperabilitätseinstellungen. Keine automatische CA-Aktivierung.

| Profil | Einsatz und Grenzen |
|---|---|
| CTDB + OCFS2/O2CB | Zwei oder mehr Samba-Dateiserver auf derselben dedizierten SAN-LUN. OCFS2 koordiniert Dateizugriffe über O2CB; CTDB koordiniert SMB-Zustand und Public IPs. Keine eigene Datenreplikation/Array-HA. Debian 13 bietet ocfs2-tools; Kernelmodul, Tools, Version und Support auf jeder Zielplattform prüfen. |
| Pacemaker + DRBD Single-Primary | Bevorzugte erste Lösung für zwei VMs mit jeweils eigener Disk ohne Shared SAN. Synchroner DRBD-Spiegel, exklusiv aktivierter Storage/Mount, Samba und VIP in definierter Reihenfolge. Quorum mit unabhängigem Zeugen und getestetes Fencing. Kein Active/Active-Samba, keine Garantie für Erhalt offener SMB-Handles. |
| CTDB + DRBD Dual-Primary + Cluster-FS | Fortgeschrittenes, gesondert zu validierendes Active/Active-Profil. Nur nach Hersteller-/Versionsprüfung, getestetem Fencing, Quorum und Locking; kein Standard für zwei VMs. ext4/XFS/Btrfs nicht gleichzeitig auf beiden Primaries beschreibbar mounten. |
| CephFS + Ceph SMB/CTDB | Spätere Option für bereits vorhandenen, redundant betriebenen Ceph-Cluster; vorhandenen Ceph-SMB-Manager nutzen. Nicht zusätzlich als Voraussetzung für eine einfache Zwei-Server-Lösung erzwingen. |

### Active/Active mit gemeinsamem SAN

- Unterschiedliche Cluster- und Client-Netze, redundante SAN-Pfade, stabile
  WWID/UUID und nachweislich dasselbe dedizierte Blockgerät auf allen Hosts.
  Bei virtuellen Hosts Shared-Disk-/Cache-Semantik des Hypervisors prüfen.
  Keine in Benutzung befindliche Proxmox-VM-LUN umformatieren oder als
  Dateisystem mounten. Shared-LVM nur mit dafür geeignetem Locking.
- O2CB-Mitgliedschaft, konsistente `cluster.conf`, Heartbeat (lokal/global
  nach Storage-Topologie), DLM und tatsächlicher Self-Fencing-Test; keine Heartbeat-Timeouts
  willkürlich ändern. Ein unabhängiger Zeuge bei Pacemaker ersetzt keine
  OCFS2-Heartbeat-/Fencing-Regel.
- CTDB-Cluster-Mutex auf lock-kohärentem Shared Storage, mit festem
  Mountpoint und eigener Lock-Datei. CTDB und smbd erst bei belegbar
  vorhandenem gemeinsamem Dateisystem starten; niemals auf darunter
  liegenden lokalen Verzeichnissen weiterarbeiten. Lock-/I/O-Kohärenz
  mit `ping_pong` auf einer isolierten Testdatei von beiden Hosts prüfen.
- CTDB verwaltet die öffentlichen IPs selbst; keine zweite Verwaltung
  derselben IPs durch Keepalived. Clustername/DNS, AD-Mitgliedschaft,
  SPNs, idmap, SID, ACL/xattr und Freigabe-Konfiguration über das
  unterstützte Cluster-Modell konsistent halten; keine beliebige Kopie
  laufender Samba-TDBs. Nur Mitglieds-/Dateiserver, keine CTDB-AD-DCs.
- Erst vorhandene Installationen inventarisieren: `ctdb status`,
  Knoten, Public IPs, Mutex-Konfiguration, Datenträger, Mounts,
  O2CB- oder DLM-Status, Versionen und Dienstzustände. Dann Assistenten
  für validierte neue Installationen und kontrollierte Änderungen.
  Bestehende Cluster nicht unaufgefordert migrieren oder modifizieren.

### Abnahme für jedes Profil

In einer isolierten Testumgebung: konkurrierende Datei-/Byte-Range-Locks,
ACL/xattr und AD-Identitätskonsistenz, Datenintegrität nach hartem Node-Ausfall,
Client-Reconnect, Ausfall von Clientnetz/Heartbeat/Storage-Pfad, vollständige
Netzpartition (einschließlich weiter sichtbarer Storage-Pfade), Rückkehr eines
alten Knotens und geplanter Neustart. Ausfallzeiten und RPO messen. VIP-Wechsel
allein ist kein Nachweis für transparentes SMB-Failover; zusätzlich einen
laufenden Schreib-/Lesevorgang mit offenem Handle prüfen. Bei Samba 4.25 ist
Persistent Handles/Continuous Availability experimentell und nur für
SMB-exklusive Freigaben geeignet; ältere Versionen nicht einfach durch ein
gesetztes Capability-Bit als CA melden. Separate Tests für SMB3 encryption,
Multichannel, normales CTDB-Failover und CA. Kein produktiver CA-Standard.

## Eigene Cluster-Verwaltung (Punkt 17)

Der erweiterte Stand enthält Zwei-Knoten-Quorum mit QNetd/ffsplit, IPMI-Fencing, kontrollierte Tests, einfache VIP-/Web-Ressourcen, Constraints und einen separaten Keepalived-Unicast-Assistenten. Live-Abnahme weiterhin offen; siehe [clustermgr](../clustermgr/README.md).

Das neue Unterprojekt `clustermgr` enthält den ersten Pacemaker-Pilot (siehe [README](../clustermgr/README.md)). Im weiteren Ausbau soll es vorhandene Hosts
inventarisieren und den Besitzer jeder HA-Ressource eindeutig anzeigen:
Knoten, Quorum/Zeuge, Fencing, Ressourcen/Ressourcengruppen, Netze, VIPs,
Storage, Ereignisse und tatsächliche Healthchecks. Zuerst lesende Diagnose
für bestehende Keepalived- und Pacemaker/Corosync-Installationen sowie
Proxmox-/native Dienst-HA. Schreibende Assistenten erst pro validiertem
Profil; bestehende Installation nicht automatisch übernehmen.

Konfigurationsvorschau, gegenseitige Host-Identitätsprüfung, SSH-Hostkeys,
Rechte, Konfigurationsversionen, Wiederanlauf-/Rollback-Plan und
bestätigte Änderung sind Pflicht. Kein Fencing eines Hosts ohne
eindeutige Zuordnung. Kein automatisches Deaktivieren von Quorum oder
STONITH, keine automatische Übernahme einer möglicherweise aktiven
Disk. Rolling Upgrades (38) erst nach validierter HA-Grundlage:
Kompatibilitätsprüfung, Drain, Wartung eines Knotens, Rejoin/Resync,
Quorum-/Dienst-/Datenintegritätsprüfung, dann nächster Knoten.

## Quellen für die technische Prüfung

- [Keepalived: VRRP/Healthchecks](https://keepalived.org/documentation/user-guide/configuration-synopsis/)
- [ClusterLabs: Pacemaker Explained](https://clusterlabs.org/projects/pacemaker/doc/3.0/Pacemaker_Explained/html/)
- [Kea: HA hook](https://kea.readthedocs.io/en/stable/arm/hooks.html)
- [CTDB](https://ctdb.samba.org/), [Samba 4.25 Release](https://www.samba.org/samba/history/samba-4.25.0.html), [Samba in trixie-backports](https://packages.debian.org/trixie-backports/samba), [CTDB in trixie-backports](https://packages.debian.org/trixie-backports/ctdb), [smb.conf](https://www.samba.org/samba/docs/current/man-html/smb.conf.5.html), [Debian Backports](https://backports.debian.org/Instructions/)
- [OCFS2-Planung](https://docs.oracle.com/en/operating-systems/oracle-linux/8/ocfs2/planning-ocfs2-cluster_concept.html), [O2CB Self-Fencing](https://docs.oracle.com/en/operating-systems/oracle-linux/8/ocfs2/configure-fenced-node-behavior_task.html), [Debian ocfs2-tools](https://packages.debian.org/trixie/admin/ocfs2-tools)
- [CTDB Lock-Kohärenz-Test](https://ctdb.samba.org/manpages/ping_pong.1.html), [CTDB-Cluster-Mutex](https://ctdb.samba.org/manpages/ctdb.7.html)
- [Ceph SMB](https://docs.ceph.com/en/tentacle/mgr/smb/)
- [DRBD 9](https://linbit.com/drbd-user-guide/drbd-guide-9_0-en/)
- [NFS Active/Passive](https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/8/html/system_design_guide/assembly_configuring-active-passive-nfs-server-in-a-cluster-system-design-guide)
- [Linux NVMe Multipath](https://docs.kernel.org/admin-guide/nvme-multipath.html)
- [RDS roles](https://learn.microsoft.com/en-us/windows-server/remote/remote-desktop-services/rds-roles), [rdpgw candidate](https://github.com/bolkedebruin/rdpgw)
- [Keycloak HA](https://www.keycloak.org/high-availability/)
