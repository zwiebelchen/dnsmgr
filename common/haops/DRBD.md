# DRBD-Speicherreplikation / DRBD storage replication

## Deutsch

Die Datenträgerverwaltung (Computerverwaltung > Datenspeicher > Datenträgerverwaltung > Speicherreplikat; Server-Manager ab 2016) mit gemeinsamem Worker im Paket `ice2k-cli` verwaltet **Single-Primary**
DRBD 9 – kein Microsoft Storage Replica-Protokoll. Kein GFS2, keine
Dual-Primary-Automatik. Status zeigt Kernelmodul- und Utilities-Version getrennt,
Rolle, Disk-State, Quorum, Verbindungs-/Replikationsstatus und Out-of-sync-Werte;
unbekannter Zustand ist nicht gesund. Älteres Modul: nur Inventar.

1. Debian-13-Pakete drbd-utils und lvm2 nach APT-Vorschau installieren.
   Voraussetzung DRBD-Kernelmodul >= 9.0.18 (nicht nur Utilities);
   ggf. separat freigegebenes, passendes Kernelmodul installieren.
   Assistent lädt nur vorhandenes kompatibles Modul, keine neuen APT-Quellen,
   kein automatischer DKMS/Kernel-Wechsel.
2. Drei unabhängige Knoten: zwei identische **lokale** neue LVs und ein
   diskless Tie-Breaker (alternativ drei lokale LVs). Kein gemeinsames
   SAN-LUN, kein vorhandenes Dateisystem, kein Root-/Swap-LV. Jeweils dieselbe
   Knotenliste, Gerätenummer und Byte-Größe; privates Replikationsnetz,
   DRBD-Port nur zwischen Teilnehmern freigeben. Korrekten exakten Hostnamen
   verwenden. Den unabhängigen drbd.service deaktivieren und stoppen.
3. Konfiguration prüfen und auf jedem Knoten identisch schreiben. Der
   Assistent validiert per drbdadm, prüft das lokale LV auf Größe, Signaturen,
   Mounts, Holder und Swap; kein Formatieren/Überschreiben vorhandener
   Ressourcen. Protokoll C, kein Auto-Promote, maximal ein Primary,
   Mehrheitsquorum, I/O-Fehler bei Quorum-/Datenverlust (Anwendung muss das
   beherrschen). Metadaten auf den beiden/drei **nachweislich leeren** LVs
   erst nach extra Eingabe des Ressourcennamens anlegen; diskless auslassen.
4. Vorbereiteten Secondary auf allen drei Teilnehmern starten. Keine
   erzwungene Promotion/Initial-Synchronisation, keine Auswahl einer
   autoritativen Datenkopie, kein Split-Brain-Reset. Die einmalige Initial-
   Synchronisation muss ein Administrator entsprechend der LINBIT-Doku
   bewusst planen und durchführen; die Oberfläche entscheidet nicht über
   Datenverlust. Nach erfolgreicher Synchronisierung und ohne Workloads
   alle Knoten sauber herunterfahren (Secondary-Stopp nur ohne sichtbaren Primary und mit bekannten
   Rollen verbundener Peers).
5. In clustermgr drei identische online Knoten, Quorum, sichere Policies,
   aktives STONITH und echte Fencing-Tests vorbereiten. Im Speicherreplikat-Dialog kann ein
   deaktivierter promotable Clone (`ocf:linbit:drbd`, maximal ein Primary)
   angelegt werden; DRBD- und Corosync-Quorum sind unabhängig. Dateisystem,
   Promotion, Mount, Aktivierung und Reihenfolge/Kolokation von
   Dateisystem, Dienst und VIP sind noch nicht automatisiert. Keine direkte
   Promotion oder Umgehung von Quorum/Fencing.

Unit-Tests prüfen die Konfiguration, Input, Versionsgrenze, Status und
deaktivierte PCS-Argumente. Abnahme: drei VMs mit getrennten lokalen LVs,
initiale Synchronisation kontrollieren, Replikationsnetz unterbrechen,
Knotenausfall und Fencing testen, keine Doppel-Promotion, Datenintegrität
prüfen. Keine Freigabe auf produktiven LVs ohne diese Abnahme.

## English

Disk Management (Computer Management > Storage > Disk Management > Storage Replica; Server Manager from 2016) with the shared worker in `ice2k-cli` manages **single-primary**
DRBD 9, not the Microsoft Storage Replica wire protocol. No GFS2 or automatic
dual-primary. Status separately reports kernel and utilities versions, role,
disk, quorum, connection/replication and out-of-sync state; unknown is not
healthy. Older modules remain inventory-only.

1. Review APT plan for Debian drbd-utils and lvm2. Require DRBD kernel
   >= 9.0.18, not merely utilities. Supply compatible kernel module separately;
   load existing compatible module only, no automatic DKMS/source changes.
2. Three independent nodes: two equal-size fresh local LVs with a diskless
   tiebreaker, or three local LVs. No shared SAN LUN, existing filesystem,
   root or swap LV. Same node list, minor and exact byte size on all nodes.
   Dedicated replication network, restrict TCP port to peers. Use exact
   hostnames. Stop and disable independent drbd.service.
3. Preview and write identical new configuration on each node. Validate with
   drbdadm and check local LV size, signatures, mounts, holders and swaps;
   never format/overwrite existing resources. Protocol C, no auto-promotion,
   one primary, majority quorum and I/O errors on quorum/data loss
   (applications must tolerate this). Create metadata only on verified fresh
   empty data LVs after typing resource name; omit on diskless witness.
4. Start prepared Secondary on all three peers. No forced promotion or
   initial synchronization, authoritative-copy selection or split-brain reset.
   Administrator must explicitly plan initial synchronization according to
   the LINBIT guide. After verified sync and no workload, bring down all
   peers cleanly (Secondary stop only if no visible Primary and connected peer roles are known Secondary).
5. Prepare three matching online cluster members, quorum, safe policy,
   active STONITH and actual fence tests in clustermgr. the Storage Replica dialog creates a
   disabled promotable `ocf:linbit:drbd` clone (one primary maximum).
   DRBD and Corosync quorums are distinct. Filesystem provisioning,
   promotion/mount/activation and ordering/colocation of filesystem, service
   and VIP are not automated. No direct promotion or quorum/fencing overrides.

Unit tests exercise configuration, input, version, status and disabled PCS
arguments. Live acceptance required: three VMs with separate local LVs,
initial sync, replication network partition, node loss/fencing, no double
promotion, data integrity. Do not deploy on production LVs before acceptance.

References: [LINBIT DRBD 9 guide](https://linbit.com/drbd-user-guide/drbd-guide-9_0-en/),
[Debian drbd-utils](https://packages.debian.org/trixie/drbd-utils).
