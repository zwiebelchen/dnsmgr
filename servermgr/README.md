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
`ice2k-servermgr` (Python 3, Tk, APT, dpkg). Die Oberfläche läuft als normaler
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
