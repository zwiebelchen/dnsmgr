# dhcpmgr -- DHCP-Manager für ice2k

Ein Nachbau des Windows-2000-DHCP-Manager-Snapins (MMC) für
[ice2k](https://github.com/comdlg32/ice2k), gebaut mit demselben
FOX-Toolkit-Muster wie `dnsmgr` in diesem Repo. Backend: **Kea DHCPv4**
(nicht das veraltete isc-dhcp-server), Konfiguration über **Boost.JSON**.

![Baumstruktur: DHCP -> Server -> Bereich -> Adresspool/Adressleases/Reservierungen/Bereichsoptionen](../docs/dhcpmgr/screenshots/screenshot-baumstruktur.png)

## Funktionsumfang
- Fenster/Menü/Toolbar im MMC-Look, mit denselben Original-Icons wie `dnsmgr`
- Baumansicht wie im Original: DHCP -> Hostname -> Bereich -> **Adresspool**
  / **Adressleases** / **Reservierungen** / **Bereichsoptionen**
- Root-Rechte beim Start über `i2ksudo` (identisches Muster wie `dnsmgr`)
- Legt beim Öffnen keinen Demo-Bereich mehr an. Fehlende, nicht lesbare oder
  nicht unterstützte Konfigurationen werden nicht automatisch überschrieben.
  Geschützte Konfigurationen werden nach Root-Freigabe gelesen; Verzeichnisrechte
  werden nicht gelockert.
- **Neuer Bereich...** (Assistent): Bereichsname, Beschreibung,
  Start-/End-IP-Adresse, Subnetzmaske -- Netz-CIDR wird automatisch
  berechnet. Validiert die Eingaben (keine 0.0.0.0-Adressen, Start ≤
  Ende), bevor etwas geschrieben wird.
- **Serveroptionen**: eigener Knoten gleichrangig neben den Bereichen
  (wie im Original) -- globale Router/DNS-Server/Domänenname/
  Verbindungsdauer auf Dhcp4-Ebene, unabhängig von einzelnen Bereichen.
- **Neue Reservierung...**: legt sofort an und bleibt für weitere
  offen ("Hinzufügen"/"Schließen"), wie im Original. Rechtsklick auf
  eine bestehende Reservierung -> **Eigenschaften** (IP/MAC/Name
  bearbeiten) / **Löschen**.
- **Neuer Ausschlussbereich...** (auch für einzelne Adressen, Start =
  Ende): berechnet die tatsächlich vergebbaren Pool-Blöcke automatisch
  neu, indem der Ausschluss aus dem Adresspool herausgeschnitten wird
  (Kea kennt das Konzept selbst nicht -- wird über mehrere Pools
  nachgebildet). Adresspool-Ansicht zeigt Pool-Blöcke und
  Ausschlussbereiche nebeneinander mit einer Beschreibung-Spalte
  ("Adressbereich für Verteilung"/"Adressbereich für Ausschluss"),
  exakt wie im Original.
  Rechtsklick auf einen Ausschlussbereich in der Liste -> **Löschen**
  fügt die Spanne wieder zusammenhängend in den Pool ein.
- **Bereichsoptionen konfigurieren...**: Router (003), DNS-Server (006),
  Domänenname (015), Verbindungsdauer (051)
- **Eigenschaften** je Bereich -- editierbar: Bereichsname, Beschreibung,
  Erste/Letzte IP-Adresse (Adressbereich direkt ändern), Gültigkeitsdauer
  der Lease (Begrenzt auf Tage/Stunden/Minuten oder Unbegrenzt), genau
  wie im Original. Subnetzmaske bleibt Anzeige-only. / **Löschen** je
  Bereich, **Aktualisieren** überall
- **Adressleases** aus `/var/lib/kea/kea-leases4.csv` (samt `.1`/`.2` der
  Bereinigung). Die Datei ist ein Protokoll; es gilt die letzte Zeile je
  Adresse. **Löschen**: Dienst anhalten, Zeile mit Dauer 0 anhängen, starten
- **Bereich aktivieren/deaktivieren**: Kea kennt das nicht. Ein deaktivierter
  Bereich verlangt die nie vergebene Clientklasse `ice2k-deaktiviert` und
  antwortet damit keinem Client; eine eigene Klasse am Bereich wird beim
  Aktivieren wiederhergestellt
- **Statistik** für Server und Bereich, **Reservierungsoptionen**, unter
  "Alle Tasks" Dienst **Starten/Beenden/Neu starten**
- Vor dem Speichern prüft `kea-dhcp4 -t` die neue Datei; lehnt Kea sie ab,
  bleibt die alte bestehen
- **Dienstprüfung beim Start** (und bei "Aktualisieren"): Ist Kea nicht
  installiert, fragt der DHCP-Manager, ob `kea-dhcp4-server` installiert
  werden soll (`apt-get`, nicht-interaktiv; eine schon vorhandene
  `kea-dhcp4.conf` bleibt dank `--force-confold` erhalten). Ist Kea
  installiert, aber gestoppt, fehlgeschlagen oder maskiert, fragt er, ob
  der Dienst gestartet werden soll (`systemctl enable --now`). Bricht Kea
  direkt wieder ab (z. B. Konfigurationsfehler), zeigt die Meldung die
  letzten Zeilen aus dem Journal. Ohne Root-Rechte steht in der Meldung
  der passende Befehl
- Nach jedem Speichern wird `systemctl restart kea-dhcp4-server`
  automatisch ausgeführt; schlägt der Neustart fehl, erscheint eine
  Warnung in der Statuszeile statt es stillschweigend zu verschlucken

Der Kern ohne Oberfläche (`dhcpcore.h`) hat eigene Tests: `make test`.

## Sichern und Wiederherstellen (ab Windows Server 2003)

`tools=srv03` in `/etc/ice2k/edition` ergänzt am Server "Sichern..." und
"Wiederherstellen...": Konfiguration und Leases in einem Ordner je Sicherung,
Vorgabe `/var/lib/ice2k/dhcp-sicherung`. Vor dem Zurückspielen prüft Kea die
gesicherte Konfiguration, und der jetzige Stand wird gesichert. Die stündliche
automatische Sicherung des Originals gibt es nicht.

## Bauen
```sh
cd dhcpmgr
make
./dhcpmgr
```
Voraussetzung: `kea-dhcp4-server` und `libboost-json-dev` (+ das
Boost-Header-Metapaket `libboost1.83-dev`) installiert.

## Bekannte Grenzen / mögliche nächste Schritte
- Bereichsoptionen sind auf Router/DNS-Server/Domänenname/
  Verbindungsdauer beschränkt (kein "Andere Optionen konfigurieren").
- Kein Steuerkanal/Control-Agent-Reload -- Änderungen wirken erst nach
  einem vollen `systemctl restart kea-dhcp4-server` (wird automatisch
  ausgeführt, siehe oben).
- Kein Server-Eigenschaften-Dialog (globale Optionen).


## Adresskonfliktprüfung (IPv4) / IPv4 conflict detection

**DE:** Rechtsklick auf den Server → **Konflikterkennung...**.
Der Assistent prüft die installierte Kea-Version und den Debian-Hook
`libdhcp_ping_check.so` aus `kea-common`. Ist Kea 3.x nicht verfügbar,
bietet er eine APT-Vorschau aus den bereits konfigurierten Trixie-Backports
an. Es werden keine Quellen hinzugefügt und keine Pakete entfernt.
Alle vorhandenen Kea-Komponenten werden im Plan berücksichtigt. Die
Installation erfolgt erst nach Bestätigung im Wartungsfenster; bei
bestehender HA-Konfiguration wird dieses Upgrade verweigert.

Ping-Check aktivieren, 1–5 Versuche und 50–2000 ms Wartezeit je Versuch
angeben. Kea prüft geeignete, nicht aktive und nicht reservierte IPv4-Adressen
vor einem Angebot. Bereichsüberschreibungen (`user-context.ping-check`)
werden nicht geändert; bei vorhandenen Überschreibungen wird die globale
Deaktivierung verweigert. Andere Hooks und Parameter bleiben erhalten.
Die intern verwendete Datei wird mit `kea-dhcp4 -T` geprüft. Der Worker
speichert die bisherige Datei geschützt unter
`/var/lib/ice2k/dhcp-config-backups/`, übernimmt atomar, startet nur einen
vorher aktiven Dienst neu und stellt bei Neustartfehler die alte Datei wieder her.
Kea-Konfigurationen mit Includes oder doppelten Schlüsseln werden abgelehnt.
Kein Ping ist kein Beweis für eine freie Adresse (ICMP-Filter, Routing,
ausgeschaltete Geräte); feste Adressen weiterhin ausschließen.
Der Hook ist IPv4-spezifisch; keine IPv6-Konfliktprüfung. Das Upgrade auf
3.x selbst wird nicht automatisch zurückgerollt. Realtests noch offen.

**EN:** Right-click the DHCP server → **Konflikterkennung...**
(IPv4 conflict detection). The assistant discovers the Kea version and
the Debian `kea-common` ping-check hook. When necessary it previews a Kea 3.x
upgrade from already configured Trixie backports; no sources are added, no
packages removed, existing Kea components are included and the APT plan
requires confirmation in a maintenance window. Upgrades of HA members
through this assistant are refused. Enable ping checking, choose 1–5 probes
and 50–2000 ms per probe. Kea checks eligible non-active, non-reserved IPv4
addresses before offering them. Other hooks and subnet overrides are preserved;
global disabling is refused when overrides exist. The worker validates with
`kea-dhcp4 -T`, saves the previous config in a private backup directory,
replaces it atomically, restarts only a previously running service and
restores the original on restart failure. Includes and duplicate keys are
not accepted. No reply is not proof of availability: use exclusions for
static addresses. IPv6 and automatic package downgrade are not implemented.
No live acceptance test yet.

References: [Kea 3.0.3 hooks](https://kea.readthedocs.io/en/kea-3.0.3/arm/hooks.html),
[Debian Trixie backports](https://packages.debian.org/trixie-backports/kea-common).

## DHCP-Failover (ab Server 2012) / DHCP failover (Server 2012+)

**DE:** Rechtsklick auf den Server → **Failover konfigurieren...**. Es handelt sich
um Keas eigenes DHCPv4-HA, nicht um eine Keepalived-VIP oder Pacemaker-
Ressource. DHCP-Relay/IP-Helper muss beide Knoten adressieren.
1. Zwei Kea-3.x-Hosts, jeweils mit lokaler persistenter Memfile-DB und
   übereinstimmenden Bereichen, Subnetz-IDs, Reservierungen und Optionen
   vorbereiten. Nur der primäre Knoten darf bereits produktive Leases
   haben; der neue Partner muss eine leere Lease-Datei haben. Es werden
   keine Leases gelöscht. Vorher sichern. Konfigurationen mit externen
   Datenbanken, Shared Networks, komplexer Klassifizierung oder fremden
   Hooks werden für die Einrichtung verweigert.
2. Dedizierte private HA-CA und je Host ein Zertifikat mit lokaler
   IP-SAN und Server-/Client-EKU, passenden Schlüssel und CA-Datei unter
   /etc/kea ablegen (root-geschützt, für Kea lesbar). Den HA-TCP-Port
   (Standard 8005) in der Firewall ausschließlich zwischen den beiden
   HA-Adressen erlauben. Keine unverschlüsselte HA-Verbindung.
3. Beide Dienste im Wartungsfenster bewusst anhalten; während der
   Einrichtung nicht rebooten oder durch externe Orchestrierung starten.
   Auf beiden Servern denselben Paar-Dialog ausfüllen (über vorhandene
   Verbindung mit anderem Computer), lokale Rolle und TLS-Dateien
   unterschiedlich. Hot-Standby lässt die Pools unverändert;
   Lastverteilung teilt jeden einfachen Pool in zwei Klassenhälften.
   Automatisches Failover nach Kea-Erkennung ist optional, standardmäßig
   nicht gesetzt. Kea prüft die lokale Konfiguration mit -T; der Dienst
   bleibt nach Vorbereitung aus. Keine automatische Fernaktivierung.
4. Beide Prüfsummen (Bereiche/IDs/Optionen, Paarparameter, Ping-Check)
   und die übrigen hostbezogenen Einstellungen, Versionen, Firewall,
   Relay und Lease-Daten prüfen. Erst dann über Alle Tasks den Dienst
   auf beiden Knoten kontrolliert starten. Warten, bis beide den normalen
   Hot-Standby-/Load-Balancing-Zustand melden; Testclient und Lease-
   Synchronisation prüfen. Der Fingerprint ist kein vollständiger
   Konfigurationsvergleich oder Nachweis der Replikation.
5. Partnerstatus erneut öffnen: tatsächlicher status-get über lokalen
   UNIX-Socket, lokaler Zustand und letzte vom Partner gemeldete
   Zustände/Kommunikation. Für Wartung auf dem verbleibenden Knoten
   Partnerwartung starten; erst nach bestätigtem partner-in-maintenance
   (lokal) und in-maintenance (Partner separat prüfen) den Partner
   anhalten. Nach Start warten, bis Synchronisation und Normalzustand
   erreicht sind. Wartung abbrechen nur bei erreichbarem Partner.
   Keine erzwungene partner-down-Umschaltung. Bei Netzpartition/doppelter
   Vergabe ist eine verlässliche externe Isolation und Prüfung nötig.

Einzelserver-Aktionen zur Änderung von Scopes, Leases oder Sicherung/
Wiederherstellung werden bei HA blockiert; bestehende HA-Beziehungen
werden nicht automatisch umgebaut. Ping-Check an HA-Knoten nur im
gestoppten Zustand nach Wartungsübergabe angleichen. Keine automatische
Zertifikatsbereitstellung, Firewall-/Relay-Konfiguration, gemeinsame
Scope-Änderung, clusterweite Paketaktualisierung oder automatische
Wiederherstellung; Mehrknoten-Live-Abnahme ausstehend.

**EN:** Right-click the DHCP server → **Failover konfigurieren...**. This uses
native Kea DHCPv4 HA, not a VIP or Pacemaker. Configure both relay
destinations. Prepare matching normal Kea 3.x scopes, reservations,
IDs and options using persistent local memfile databases. Only the
primary may have existing leases; the new partner must have empty
lease files. No data is deleted. Advanced classifications, DB backends,
shared networks and custom hooks are refused. Use a dedicated private
CA and distinct IP-SAN server/client certificates and keys under
/etc/kea (root-owned, readable by Kea); allow the dedicated HA TCP port
only between peers. Stop both services in the maintenance window
before staging; do not reboot or let external orchestration start
either during setup. Enter identical pair information separately on
each host, with its own local role and TLS files. Hot-standby keeps pools,
load-balancing splits each simple pool into two classified halves.
Native automatic failover is opt-in. The worker validates and backs up
config; no automatic start. Compare the scope/pair fingerprints,
other host settings and lease authority, then explicitly start both.
Check both live states, lease synchronization and test clients. The
fingerprint is not proof of full config equality or successful replication.
The status dialog uses the local UNIX control socket status-get; partner
data can be stale. Initiate partner maintenance on the remaining host,
verify both states before stopping the partner. Restart it and wait until
synchronized/normal before maintaining the other member. Cancel only
with a communicating partner; no forced partner-down. Network partitions
need operational isolation and validation. Legacy single-server writes,
lease deletion and backup/restore are blocked for HA; ping changes
require a stopped member. No automatic certificate provisioning, firewall
or relay configuration, synchronized scope edits or multi-node upgrades.
Live tests still required.

## DHCPv6 (ab Server 2008)

Eigener Zweig **IPv6** im Baum (`ipv6.h`), Aufbau und Texte nach
`dhcpsnap.dll` aus Server 2008 R2:

- je Bereich Adresspool (auch Präfixpool für Prefix Delegation),
  Adressleases, Reservierungen (DUID), Bereichsoptionen (DNS-Server,
  Domänensuchliste)
- Bereichserstellungs-Assistent, Eigenschaften (Allgemein, Lease,
  Optionen), Neue Reservierung, Bindungen, Dienst starten und beenden
- Installation von `kea-dhcp6-server` passend zum vorhandenen `kea-common`,
  ohne andere Pakete zu ändern

`keaops.py` liest und schreibt die Konfiguration, prüft sie mit
`kea-dhcp6 -T` und sichert die alte unter
`/var/lib/ice2k/dhcp-config-backups/`. Geschrieben wird nur bei beendetem
Dienst; läuft er, hält ihn die Oberfläche dafür kurz an.

"Adressleases" stammt aus der Memfile-Datei von Kea: je Adresse der letzte
Eintrag, höchstens aus den letzten 200 Zeilen. Löschen von Bereichen und
Reservierungen geht nur, wenn die Leasedatei leer ist. Konfigurationen mit
Shared Networks, Hooks, externer Datenbank oder Clientklassen werden nur
angezeigt. Bereichsname, Ausschlüsse, Serveroptionen für IPv6, IPv6-Failover
und DDNS fehlen.

Geprüft mit Kea 2.4.1 (Konfiguration, Anzeige), nicht mit echten Clients.

English: separate **IPv6** branch modelled on the Server 2008 R2 console:
scope wizard, pools and prefix pools, leases, DUID reservations, scope
options, bindings. Not yet tested with real clients.
