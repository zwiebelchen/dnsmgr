# Server-Manager – Rollen und Features

Eigenständiges lokales Verwaltungsprogramm für Debian/ice2k. Es ergänzt die
Serverkonfiguration (`srvcfg`) um einen gemeinsamen Rollen-, Rollendienste-
und Featurekatalog sowie geprüfte Paketpläne. Keine Microsoft-Grafiken oder
pixelgleichen Dialoge; eigenständige kompakte Tk-Oberfläche, DE und EN.

## Start

    make
    python3 servermgr.py
    python3 servermgr.py --edition srv08r2 --roles --wizard
    python3 servermgr.py --edition srv12r2 --all --wizard
    python3 servermgr.py --initial
    python3 servermgr.py --lang en

Installation: `sudo make install` und `sudo make -C ../menu install ONLY=servermgr`
oder `packaging/build-debs.sh servermgr` vom Repo-Stamm. Paket:
`ice2k-servermgr` (Python 3, Tk, APT, dpkg, bind9-dnsutils, openssh-client). Die Oberfläche läuft als normaler
Benutzer. Für Änderungen benötigt sie das vorhandene `i2ksudo`.

Für die frühere Serverkonfiguration bleiben Windows 2000 und 2003 in
`srvcfg` unverändert; ab `tools=srv08` startet `srvcfg` den neuen Manager,
wenn installiert. Auch der alte Manager bietet unter Informationen zu
Serverfunktionen den neuen Rollenkatalog an. Ohne das Paket bleibt die
bisherige Serververwaltung erreichbar.

## Profile

Dieselben Schlüssel wie in `common/edition/edition.h` (einschließlich
`srv25`); `ICE2K_TOOLS` hat Vorrang, dann `tools=`, dann Windows-Profil.
Der Profilwechsel im Fenster betrifft nur diese Sitzung, nicht die
Systemkonfiguration oder installierte Software.

| Profil | Oberfläche / Auswahl |
| --- | --- |
| 2k, srv03, srv03r2 | Serverfunktionen und ergänzende Komponenten |
| srv08, srv08r2 | getrennte Assistenten für Rollen / Features, Rollendienste |
| srv12, srv12r2 | gemeinsame Rollen- und Featureauswahl, ein lokaler Zielserver |
| srv16, srv19, srv22, srv25 | derselbe Assistent mit generationsabhängigem Angebot |

76 Einträge insgesamt, darunter Aufnahme neu hinzugekommener und
Ausblenden ausgewählter überholter Komponenten. Es ist ein Linux-Katalog,
keine vollständige Liste originaler Windows-Komponenten oder deren
Betriebssystem-/Editionsbeschränkungen. Externe, geplante und bewusst nicht
implementierte Funktionen sind sichtbar, aber nicht auswählbar. Kein
2028-Profil ohne veröffentlichte Spezifikation.

Konzept der Rollendienste und gemeinsame Auswahl ab 2012:
[Microsoft Learn (2012/R2)](https://learn.microsoft.com/en-us/previous-versions/windows/it-pro/windows-server-2012-r2-and-2012/hh831809(v=ws.11)).
[Neuere Generationen](https://learn.microsoft.com/en-us/windows-server/administration/server-manager/add-remove-roles-features).

## Bedienung / Sicherheit

- Übersicht, Paketbestand und tatsächlicher systemd-Dienststatus getrennt.
  Pakete oder laufender Dienst beweisen keine vollständig konfigurierte
  Rolle. Die Erstkonfiguration zeigt Rechnername, Zeitzone, Adressen und
  AD-Serverrolle und öffnet vorhandene Werkzeuge.
- Im Katalog auf Auswahlspalte klicken oder Leertaste drücken. Rollendienste
  beziehen über den Paketplan ihre übergeordnete Rolle ein. Mehrere
  Komponenten lassen sich zusammen wählen.
- Vor der Übernahme: vollständiger APT-Simulationsbericht, Paketbefehl,
  notwendige Fachprogramme und ausdrückliche Bestätigung. Zustand und
  Simulationsplan werden unmittelbar vor dem Paketbefehl erneut geprüft.
- Für normale Paketrollen (z.B. Apache, CUPS, xrdp) werden fehlende
  Backend- und Verwaltungspakete installiert. Paket-Maintainerskripte
  können Dienste starten oder neu starten. Die vorhandenen Fachprogramme
  bleiben für die Einrichtung zuständig.
- AD, DNS, DHCP, Samba-Dateiserver, RRAS, PKI, Multipath, iSCSI-Initiator,
  Keycloak u.a. werden nur vorbereitet (Verwaltungspaket ohne Recommends),
  dann über ihre eigenen Werkzeuge eingerichtet. Kein automatischer
  Domänenbeitritt, kein automatisch gestarteter DHCP-Server durch diesen
  Manager, keine LUN-Erstellung. Keycloak bleibt separat. Die bestehende
  ice2k-APT-Paketquelle muss eingerichtet sein.
- Installation mit `--no-install-recommends --no-remove`; ein Plan mit
  Paketentfernungen wird abgelehnt. Keine freien Shell-Befehle, keine
  fremden Paketquellen, kein automatisches apt update.
- Entfernen: direkt nur isolierte Verwaltungspakete (gpmc/perfmon),
  sofern die APT-Simulation keine weiteren Pakete betrifft (z.B. darf
  das Metapaket nicht entfernt werden). `dpkg --remove` ohne Purge,
  force oder autoremove schützt Abhängigkeiten auch bei Änderungen
  nach der Simulation. AD und RRAS werden im Fachprogramm zurückgebaut;
  andere produktive Dienste müssen separat außer Betrieb genommen
  werden. Der Manager löscht keine Nutzdaten und keine Freigaben.
- Ergebnis ist ein Paketbericht, nicht der Nachweis einer erfolgreich
  eingerichteten Rolle. Dienststatus neu lesen und Fachprogramm öffnen.

## English summary

The new local role/feature manager supports profiles 2000 through 2025,
with separate selections in 2008/R2 and a combined selection from 2012.
It lists real Debian packages and systemd service state, marks externally
managed or missing functionality, and offers a multi-selection wizard with
dependency resolution, APT dry-run, confirmation and result report.
Role-specific setup remains in the existing tools, especially DC promotion,
DHCP, DNS, file sharing, routing, PKI and SAN. Package scripts may start
services; no automatic role provisioning or storage changes occur here.
Only isolated administration packages may be removed directly; no purge,
autoremove or dependent removals. AD and routing decommission through
their tools. No remote installation, offline images, arbitrary packages,
or changes to the system profile yet.

## Tests

    make test
    make
    python3 servermgr.py --help

The GUI-independent tests cover the version and parent-role catalogue, the
edition precedence, dpkg/systemd parsing, configuration vs. package state,
sensitive role delegation, dependency/removal checks, APT simulation and
privilege handling. Run the GUI and actual package installation on a normal
Debian 13/ice2k test machine with a configured repository and i2ksudo.

**Container / Admin Center (DE/EN):** Container ab Profil 2016, Admin Center ab 2019. Der Rollen-/Feature-Assistent installiert die Verwaltungsprogramme und fragt nach Cockpit-Aktivierung; Engine-Pakete und Docker-Dienststart werden separat im vorhandenen Admin Center bestätigt. / From profile 2016 (Containers) or 2019 (Admin Center), install management tools, confirm Cockpit activation, approve engine packages and Docker startup separately in the existing Admin Center.

**Befristete Administration (lokal) / Time-limited administration (local):** ab Profil 2016 im vorhandenen Admin Center; sudo-Installation separat nach Vorschau. / From profile 2016 in the existing Admin Center; sudo installation separately after preview. No AD PAM.

**Speichermigrationsdienst / Storage Migration Service:** ab Profil 2019 im bestehenden Admin Center unter Dateien/Dateifreigaben; rsync/SSH-Pakete separat nach Vorschau. / From profile 2019 under Files/shares in existing Admin Center, rsync/SSH package approval separately.


## IP-Adressverwaltung (IPAM) ab Profil Server 2012

Kein weiteres Unterprojekt oder Paket. In der Übersicht **IP-Adressverwaltung**
bzw. in Rollen und Features **IP-Adressverwaltung (IPAM)** → Verwaltung öffnen.
Auch `servermgr --edition srv12 --ipam` öffnet die Ansicht; ältere Profile
zeigen das Feature nicht.

### DE

1. **Datenquellen**: lokales Kea (IPv4/IPv6) ist vorbelegt. **Auswahl
   aktualisieren** oder **Alle aktualisieren** führt nach Bestätigung eine
   lesende Abfrage durch; lokal über i2ksudo. Aktive Konfiguration über
   `config-get` und Leases seitenweise über `lease4-get-page` / `lease6-get-page`,
   wenn vorhandener UNIX-Kontrollsocket unter /run/kea und offizieller
   lease_cmds-Hook verfügbar sind. Sonst selbstständige Kea-Konfiguration aus
   /etc/kea bzw. Memfile-Historie (.2, .1, aktuelle Datei, letzte Meldung pro
   Adresse/Lease-Typ). Historie ist nicht Live-Status; externe Host-Datenbanken,
   Includes ohne erreichbaren Socket und nicht lesbare Quellen werden nicht
   vollständig erfasst. Kein Hook, Socket, Paket oder Dienst wird automatisch
   eingerichtet/startet oder neu gestartet. Live-API ggf. im Wartungsfenster
   mit den dokumentierten nativen Kea-Einstellungen vorbereiten.
2. **Kea per SSH**: zusätzliche Server als Benutzer@Host[:Port] (DNS/IPv4)
   eintragen. Das gleiche ice2k-servermgr-Paket auf dem Ziel installiert,
   vorhandener SSH-Schlüssel/Agent, zuvor authentisch geprüfter Hostschlüssel
   in known_hosts; bestehendes autorisiertes sudo -n für den festen
   Lesehelfer (oder ausdrücklich gewähltes root-SSH-Konto). Keine automatische
   Verteilung von SSH-Schlüsseln, sudo-Regeln oder Annahme unbekannter
   Hostschlüssel. Keine Kennwörter in der IPAM-Datenbank. Bei Fehler bleibt
   die letzte Beobachtung erhalten und wird als veraltet markiert.
3. **DNS-Zone**: DNS-Server-IP und zugelassene Forward- oder Reverse-Zone
   eintragen. AXFR via TCP nur auf ausdrücklich erlaubter Zone; A/AAAA/PTR
   werden übernommen, erster/letzter SOA müssen übereinstimmen. Keine
   automatische Änderung der Zonentransferrechte (insbesondere keine
   öffentliche AXFR-Freigabe). Bei Samba-AD oder BIND-DLZ ohne AXFR:
   **DNS-Adresse** (gezielte PTR-Abfrage, nachfolgend A/AAAA-Abfragen der
   Zielnamen, zusätzlicher Hostname optional). Kein Netzwerkscan. Die
   DNS-Verwaltung bleibt dnsmgr.
4. **Adressräume**: Netze mit CIDR, Bezeichnung, Standort, VLAN (1–4094) und
   Notiz dokumentieren oder beobachtete Kea-Bereiche übernehmen. Bereits
   dokumentierte Metadaten bleiben beim Import unverändert. Auswahl zeigt
   DHCP-Pools, delegierte IPv6-Präfixpools, pro Quelle beobachtete aktive
   Leases / Poolkapazität; unvollständige/inaktive Daten ausdrücklich
   unterscheidbar. HA-Quellen bleiben getrennt. Daten sind Momentaufnahmen,
   auch eine vollständige Live-Abfrage ist keine atomare Transaktion.
5. **IP-Adressen**: Netz oder alle Adressen, Suchfilter, nur Prüfhinweise.
   Statische/geplante/dokumentiert ausgeschlossene Adressen mit Hostname,
   Gerätekennung und Notiz anlegen, bearbeiten oder löschen. Eine
   dokumentierte Exklusion ändert keinen wirklichen DHCP-Pool. DNS-,
   DHCP- und manuelle Beobachtungen getrennt; abweichende DHCP-Kennungen,
   Überschneidungen mit DHCP-Pools und erkannte PTR/Forward-Diskrepanzen
   werden als Prüfhinweise angezeigt (keine bewiesenen Kollisionen).
   Quellen altern nach 15 Minuten; historische/teilweise Angaben und
   abgelaufene Leases nicht mit Verfügbarkeit verwechseln.
6. **Unbeobachtete Kandidaten**: erste Adressen außerhalb bekannter
   DHCP-/PD-Pools und vorhandener Beobachtungen; auch bei IPv6 ohne
   Adressraum-Enumeration. Kein Nachweis, dass sie frei sind! Vor Nutzung
   unabhängig prüfen, dann ggf. Reservierung in dhcpmgr und Einträge in
   dnsmgr erstellen; beide Programme direkt aus der Ansicht startbar.
   CSV exportiert alle Treffer (UI bis 10.000 Zeilen je Filteransicht,
   CSV-Formelinjektionen werden entschärft).

Persistenz: pro Administrationskonto lokal in
`$XDG_DATA_HOME/ice2k/ipam/inventory.sqlite3`, normalerweise
`~/.local/share/ice2k/ipam/inventory.sqlite3` (privat, 0600; Ordner 0700).
Enthält sensible Netz-Metadaten, nicht die Kea-Konfigurationskennwörter.
Datenbank bei geschlossener IPAM-Ansicht mit den Administrationsdaten sichern.
Keine gemeinsame Mehrbenutzer-Datenbank, keine getrennten VRF-Adressräume
(gleiche IP in mehreren Netzen nicht als getrennte Mandanten speicherbar),
kein automatisches DNS/DHCP-Schreiben, keine automatische Konfliktbehebung
oder kontinuierliche Netzwerkerkennung. Bis zu 50.000 Lease-Beobachtungen je
Quelle/Adressfamilie mit begrenzten Abfragezeiten; größere/fehlerhafte
Datenquellen werden als unvollständig oder fehlgeschlagen gekennzeichnet.
IPv6-Prefix-Delegation wird inventarisiert, nicht automatisch reserviert.
Ende-zu-Ende-Tests mit echter Kea-Instanz, DNS und SSH stehen noch aus.

### EN

Open **IP address management** in Server Manager overview or select the IPAM
feature (profile 2012 or newer). No new application or package. Under
**Data sources**, refresh the local Kea source after authorizing access.
Add authenticated SSH Kea sources using user@host[:port] (DNS/IPv4), installed
ice2k-servermgr on target, existing SSH keys/agent, already verified host key
and authorized sudo -n for the fixed read-only helper (or explicitly selected
root SSH account). No automatic key/sudo setup or host-key acceptance.
Read-only live config-get and paginated lease4/6-get-page require an existing
local UNIX socket under /run/kea and lease_cmds hook; otherwise disk
config and approximate memfile history are used. External reservation
databases or config includes without a reachable socket may be missing.
No automated hook/socket changes or service restart. Prepare native Kea
settings separately in a maintenance window where required.

Add explicit authorized DNS zones for AXFR (forward/reverse A/AAAA/PTR);
both SOAs must match. Do not enable public zone transfers automatically.
For Samba AD/BIND-DLZ without AXFR, add an individual IP source for PTR and
forward A/AAAA checks of returned names, optionally an additional hostname.
No scans. Failed refreshes retain previous observations marked stale.

Under **Address spaces**, document CIDR, name, site, VLAN and notes or import
observed Kea scopes without overwriting existing metadata. View DHCP and PD
pools and observed per-source active leases versus pool capacity, with
unverified/incomplete status. HA peers remain separate. Under **IP addresses**,
filter by network or search; document static, planned and excluded addresses
(and hostname/identifier/notes). Exclusion is documentation only, not a DHCP
configuration change. Review differences between comparable DHCP identifiers,
manual entries in DHCP pools, and detected PTR/forward discrepancies; no
automatic conflict resolution. Old/partial data and expired leases are not
evidence of availability. Refresh age threshold: 15 minutes. Unobserved
candidates are outside known pools and observed/documented addresses, but
must be independently checked; even a complete live enumeration is not
atomic. Open the existing DNS/DHCP management tools to actually configure
records/reservations. Export filtered CSV (UI displays up to 10,000 rows,
CSV contains all matches and defangs formula injection).
Persistent private per-operator SQLite database, normally
~/.local/share/ice2k/ipam/inventory.sqlite3; backup with IPAM closed. No
passwords stored, no shared multi-user backend or separate overlapping VRF
address spaces. Up to 50,000 lease observations per source/address family
with bounded queries. No continuous discovery or automated DHCP/DNS writes.
Live Kea/DNS/SSH and desktop acceptance tests remain outstanding.

Kea API: https://kea.readthedocs.io/en/kea-3.0.1/arm/hooks.html
