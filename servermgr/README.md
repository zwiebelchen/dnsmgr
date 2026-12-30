# Server-Manager

Nachbau des Server-Managers aus Windows Server 2008 R2 (`ServerManager.msc`)
in C++/FOX: links Rollen, Features, Diagnose, Konfiguration und Speicher, in
der Mitte Übersichtsseiten und Listen, rechts "Aktionen". Symbole und Titel
stammen aus der deutschen `ServerManager.msc`. Die Texte der Übersichtsseiten
liegen in .NET-Dateien, die nicht vorlagen; sie sind dem Original
nachempfunden. Den Rahmen stellt [`common/mmc3`](../common/mmc3/).

## Start

    make && sudo make install
    servermgr                         # Übersicht
    servermgr --roles --wizard        # gleich "Rollen hinzufügen"
    servermgr --edition srv12 --ipam  # IP-Adressverwaltung
    servermgr --initial               # Aufgaben der Erstkonfiguration
    servermgr --computer=admin@srv2   # anderer Server

Das Programm läuft als normaler Benutzer; zum Installieren fragt `i2ksudo`
nach dem Kennwort. `srvcfg` startet es ab `tools=srv08` selbst.

## Aufbau

| Datei | Aufgabe |
|---|---|
| `servermgr.cpp` | Hauptfenster, Assistenten, Erstkonfiguration |
| `ipam.cpp` | IP-Adressverwaltung |
| `worker.py` | Anfragen als JSON: Bestand, Plan, IPAM; als root allein `apply` |
| `catalog.py`, `rolescore.py` | 76 Rollen, Rollendienste und Features je Windows-Version; Paketpläne |
| `ipamcore.py`, `ipamworker.py` | Kea und DNS lesen; Lesehelfer mit Root-Rechten |

## Windows-Version

Der Katalog folgt `common/edition`. Bis 2003 R2 heißt es "Serverfunktionen",
2008 und 2008 R2 haben getrennte Assistenten für Rollen und Features, ab 2012
gibt es einen gemeinsamen. "Windows-Version des Katalogs" schaltet nur für
dieses Fenster um. Ab 2012 sah der echte Server-Manager anders aus (Dashboard
mit Kacheln); hier bleibt vorerst der Aufbau von 2008 R2.

## Assistenten

1. Auswahl mit Kontrollkästchen. Ein Rollendienst wählt seine Rolle mit aus.
   Was ice2k nicht abdeckt, ist grau und als "nicht verfügbar" bezeichnet.
2. Bestätigung mit Paketen, Befehl und Vorschau von APT. Würde APT andere
   Pakete entfernen, bricht der Assistent ab.
3. Direkt vor der Ausführung bildet der Worker den Plan als root neu und
   vergleicht ihn mit dem bestätigten.
4. Ergebnis mit der Ausgabe von APT und Schaltflächen zum Einrichten.

Pakete sind noch keine eingerichtete Rolle. AD, DNS, DHCP, Dateidienste,
Routing, Zertifikate und SAN bereitet der Assistent nur vor; eingerichtet
werden sie im eigenen Programm. Entfernen lassen sich nur reine
Verwaltungsprogramme (`gpmc`, `perfmon`), ohne `--purge` und `autoremove`.

## Anderer Computer

Bestand und Assistenten arbeiten auf dem verbundenen Server; dort muss
`ice2k-servermgr` installiert sein. Verwaltungsprogramme starten mit derselben
Verbindung. Programme, die das nicht können (z.B. `dcpromo`), lehnt der
Server-Manager dann ab. IPAM gehört immer zum eigenen Computer.

## Tests

`make test` prüft Katalog, Pläne und IPAM ohne Oberfläche. In der Oberfläche
durchgespielt: Übersicht, Listen, Installation eines Features mit echtem APT
(Paket `snmp`), Erstkonfiguration, IPAM mit eigenen Netzen und Adressen.
Offen: Kea und DNS als echte Quellen, Rollen auf einem Debian-13-System.

## English

C++/FOX remake of the Windows Server 2008 R2 Server Manager. The user
interface is German, like the other consoles. Python workers provide inventory
and APT plans as JSON; only `apply` runs as root, after recomputing the plan
and comparing it with the one you confirmed. Installing packages does not
configure a role. Only pure management tools can be removed here. IPAM reads
Kea and DNS and writes to your private SQLite database only.

## IP-Adressverwaltung (IPAM) ab Profil Server 2012

Aktion "IP-Adressverwaltung (IPAM)" in der Übersicht oder "Verwalten" beim
gleichnamigen Feature; auch `servermgr --edition srv12 --ipam`.

### DE

1. **Serverbestand**: lokales Kea (IPv4/IPv6) ist vorbelegt. **Daten abrufen** (je
   Server oder für alle) führt eine lesende Abfrage durch; lokal über i2ksudo. Aktive Konfiguration über
   `config-get` und Leases seitenweise über `lease4-get-page` / `lease6-get-page`,
   wenn vorhandener UNIX-Kontrollsocket unter /run/kea und offizieller
   lease_cmds-Hook verfügbar sind. Sonst selbstständige Kea-Konfiguration aus
   /etc/kea bzw. Memfile-Historie (.2, .1, aktuelle Datei, letzte Meldung pro
   Adresse/Lease-Typ). Historie ist nicht Live-Status; externe Host-Datenbanken,
   Includes ohne erreichbaren Socket und nicht lesbare Quellen werden nicht
   vollständig erfasst. Kein Hook, Socket, Paket oder Dienst wird automatisch
   eingerichtet/startet oder neu gestartet. Live-API ggf. im Wartungsfenster
   mit den dokumentierten nativen Kea-Einstellungen vorbereiten.
2. **DHCP-Server hinzufügen > Anderer Server über SSH**: zusätzliche Server als Benutzer@Host[:Port] (DNS/IPv4)
   eintragen. Das gleiche ice2k-servermgr-Paket auf dem Ziel installiert,
   vorhandener SSH-Schlüssel/Agent, zuvor authentisch geprüfter Hostschlüssel
   in known_hosts; bestehendes autorisiertes sudo -n für den festen
   Lesehelfer (oder ausdrücklich gewähltes root-SSH-Konto). Keine automatische
   Verteilung von SSH-Schlüsseln, sudo-Regeln oder Annahme unbekannter
   Hostschlüssel. Keine Kennwörter in der IPAM-Datenbank. Bei Fehler bleibt
   die letzte Beobachtung erhalten und wird als veraltet markiert.
3. **DNS-Quelle hinzufügen > Zone**: DNS-Server-IP und zugelassene Forward- oder Reverse-Zone
   eintragen. AXFR via TCP nur auf ausdrücklich erlaubter Zone; A/AAAA/PTR
   werden übernommen, erster/letzter SOA müssen übereinstimmen. Keine
   automatische Änderung der Zonentransferrechte (insbesondere keine
   öffentliche AXFR-Freigabe). Bei Samba-AD oder BIND-DLZ ohne AXFR:
   **Einzelne Adresse** (gezielte PTR-Abfrage, nachfolgend A/AAAA-Abfragen der
   Zielnamen, zusätzlicher Hostname optional). Kein Netzwerkscan. Die
   DNS-Verwaltung bleibt dnsmgr.
4. **IP-Adressblöcke**: Netze mit CIDR, Bezeichnung, Standort, VLAN (1–4094) und
   Notiz dokumentieren oder beobachtete Kea-Bereiche übernehmen. Bereits
   dokumentierte Metadaten bleiben beim Import unverändert. Auswahl zeigt
   DHCP-Pools, delegierte IPv6-Präfixpools, pro Quelle beobachtete aktive
   Leases / Poolkapazität; unvollständige/inaktive Daten ausdrücklich
   unterscheidbar. HA-Quellen bleiben getrennt. Daten sind Momentaufnahmen,
   auch eine vollständige Live-Abfrage ist keine atomare Transaktion.
5. **IP-Adressbestand**: Netz oder alle Adressen, Suchfilter, nur Prüfhinweise.
   Statische/geplante/dokumentiert ausgeschlossene Adressen mit Hostname,
   Gerätekennung und Notiz anlegen, bearbeiten oder löschen. Eine
   dokumentierte Exklusion ändert keinen wirklichen DHCP-Pool. DNS-,
   DHCP- und manuelle Beobachtungen getrennt; abweichende DHCP-Kennungen,
   Überschneidungen mit DHCP-Pools und erkannte PTR/Forward-Diskrepanzen
   werden als Prüfhinweise angezeigt (keine bewiesenen Kollisionen).
   Quellen altern nach 15 Minuten; historische/teilweise Angaben und
   abgelaufene Leases nicht mit Verfügbarkeit verwechseln.
6. **Freie Adressen suchen**: erste Adressen außerhalb bekannter
   DHCP-/PD-Pools und vorhandener Beobachtungen; auch bei IPv6 ohne
   Adressraum-Enumeration. Kein Nachweis, dass sie frei sind! Vor Nutzung
   unabhängig prüfen, dann ggf. Reservierung in dhcpmgr und Einträge in
   dnsmgr erstellen; beide Programme direkt aus der Ansicht startbar.
   CSV exportiert alle Treffer (UI bis 5.000 Zeilen je Filteransicht,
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
**Serverbestand** (sources), refresh the local Kea source after authorizing access.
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

Under **IP-Adressblöcke**, document CIDR, name, site, VLAN and notes or import
observed Kea scopes without overwriting existing metadata. View DHCP and PD
pools and observed per-source active leases versus pool capacity, with
unverified/incomplete status. HA peers remain separate. Under **IP-Adressbestand**,
filter by network or search; document static, planned and excluded addresses
(and hostname/identifier/notes). Exclusion is documentation only, not a DHCP
configuration change. Review differences between comparable DHCP identifiers,
manual entries in DHCP pools, and detected PTR/forward discrepancies; no
automatic conflict resolution. Old/partial data and expired leases are not
evidence of availability. Refresh age threshold: 15 minutes. Unobserved
candidates are outside known pools and observed/documented addresses, but
must be independently checked; even a complete live enumeration is not
atomic. Open the existing DNS/DHCP management tools to actually configure
records/reservations. Export filtered CSV (UI displays up to 5,000 rows,
CSV contains all matches and defangs formula injection).
Persistent private per-operator SQLite database, normally
~/.local/share/ice2k/ipam/inventory.sqlite3; backup with IPAM closed. No
passwords stored, no shared multi-user backend or separate overlapping VRF
address spaces. Up to 50,000 lease observations per source/address family
with bounded queries. No continuous discovery or automated DHCP/DNS writes.
Live Kea/DNS/SSH and desktop acceptance tests remain outstanding.

Kea API: https://kea.readthedocs.io/en/kea-3.0.1/arm/hooks.html
