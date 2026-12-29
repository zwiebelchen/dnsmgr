# compmgmt -- Computerverwaltung für ice2k

Ein Nachbau des Windows-2000-"Computerverwaltung"-Snapins (MMC) für
[ice2k](https://github.com/comdlg32/ice2k), u.a. mit den Zweigen
**"Lokale Benutzer und Gruppen"** und **"Freigegebene Ordner"**.
Gebaut mit demselben FOX-Toolkit-Muster wie `dnsmgr`/`dhcpmgr`.
Backend: **echte Linux-Benutzer/-Gruppen**, parallel dazu **Samba**
(`smbpasswd`/`pdbedit`) synchron gehalten.

![Baumstruktur: Computerverwaltung -> Systemprogramme -> Lokale Benutzer und Gruppen -> Benutzer/Gruppen](../docs/compmgmt/screenshots/screenshot-baumstruktur.png)

## Warum Linux-User *und* Samba zusammen?

Samba kann keinen eigenständigen Benutzer ohne zugrundeliegenden
Unix-Account verwalten -- ein Samba-Konto ist technisch immer eine
Ergänzung zu einem echten Linux-User (Samba speichert zusätzlich nur
den NT-Passwort-Hash, den SMB für die Authentifizierung braucht und
der sich nicht aus dem Unix-`crypt()`-Hash berechnen lässt). Damit ein
Konto sich wie ein lokales Windows-2000-SAM-Konto verhält (eine
Anmeldung, gültig für Konsole **und** Netzwerkfreigaben), legt
`compmgmt` bei jeder Aktion **beides** synchron an:
- Linux-Seite: `useradd`/`usermod`/`userdel`/`groupadd`/`groupdel`/`gpasswd`
- Samba-Seite: `chpasswd` + `smbpasswd`/`pdbedit`

## Funktionsumfang
- Fenster/Menü/Toolbar im MMC-Look, mit denselben Original-Icons wie
  `dnsmgr`/`dhcpmgr`
- Baumansicht wie im deutschen Original: Computerverwaltung (Lokal) ->
  **System** (Ereignisanzeige, Freigegebene Ordner, Lokale Benutzer und
  Gruppen), **Datenspeicher** (Datenträgerverwaltung) und **Dienste und
  Anwendungen** (DHCP, Dienste, DNS, Routing und RAS) -- jeweils in der
  Reihenfolge des Originals
- Symbole der Knoten wie im Original (siehe unten)
- Root-Rechte beim Start über `i2ksudo` (identisches Muster wie
  `dnsmgr`/`dhcpmgr`)
- Benutzerliste zeigt **alle** Linux-Konten (auch Systemkonten wie
  `root`/`www-data`), mit erkanntem "(deaktiviert)"-Status aus
  `/etc/shadow`
- **Neuer Benutzer...**: Benutzername, Vollständiger Name,
  Beschreibung (beide im GECOS-Feld von `/etc/passwd`), Kennwort,
  Kennwort bestätigen, "Konto ist deaktiviert" -- "Hinzufügen"/
  "Schließen"-Muster wie im Original
- **Eigenschaften**: Vollständiger Name/Beschreibung/Deaktiviert
  editierbar (Benutzername bewusst read-only -- ein Unix-Account
  umzubenennen ist wegen Home-Verzeichnis/Dateibesitz heikel)
- **Kennwort festlegen...** als eigener Menüpunkt (wie im Original,
  nicht Teil der Eigenschaften). Setzt Unix- **und**
  Samba-Passwort synchron, ohne einen vorherigen Deaktiviert-Status
  zu verlieren.
- **Löschen** (`userdel -r` + `smbpasswd -x`)
- Gruppen: **Neue Gruppe...**, **Eigenschaften** mit Mitgliederliste
  (Hinzufügen/Entfernen, per `gpasswd -M` gespeichert), **Löschen**

## Freigegebene Ordner

Der zweite Zweig bildet "Freigegebene Ordner" nach. Backend sind
direkt die Freigabe-Abschnitte der `/etc/samba/smb.conf` sowie
`smbstatus` für die Laufzeitdaten.

- **Freigaben**: Liste mit Freigabename/Ordnerpfad/Beschreibung.
  "Neue Freigabe..." (Ordner auswählen, Name, Beschreibung,
  Schreibschutz) hängt einen neuen Abschnitt an die `smb.conf` an --
  der Dialog bleibt nach dem Anlegen offen, damit sich mehrere
  Freigaben hintereinander erstellen lassen. "Eigenschaften" bearbeitet
  Pfad/Beschreibung/Schreibschutz durch gezieltes Ersetzen der
  betroffenen Zeilen; "Freigabe aufheben" entfernt den Abschnitt
  wieder. Der Freigabename selbst bleibt fest -- wie im Original muss
  man dafür aufheben und neu anlegen.
- Die technischen Abschnitte `[global]`, `[homes]`, `[printers]`,
  `[print$]`, `[sysvol]` und `[netlogon]` werden ausgeblendet, analog
  dazu, dass das Original administrative Freigaben wie `C$`
  standardmäßig nicht anzeigt.
- **Sitzungen** (Benutzer/Computer/Freigaben/Protokoll) und
  **Geöffnete Dateien** (Datei/Benutzer/Freigabe) kommen live aus
  `smbstatus --json`, das über ein kurzes Python-Skript nach TSV
  umgesetzt wird -- robuster als eigenes JSON-Parsing in C++ für eine
  reine Anzeigefunktion.
- **Sitzung schließen** und **Alle Sitzungen trennen** beenden den
  smbd-Prozess des Clients (`smbcontrol <pid> shutdown`). **Geöffnete Datei
  schließen** und **Alle geöffneten Dateien trennen** trennen die Freigabe
  (`smbcontrol <pid> close-share <freigabe>`): Einen Befehl für eine einzelne
  Datei hat Samba nicht, die Rückfrage sagt das.
- **Umbenennen** von Benutzern und Gruppen: Kennung, Kennwort,
  Mitgliedschaften und Samba-SID bleiben, eine eigene Gruppe gleichen Namens
  zieht mit, das Home-Verzeichnis behält seinen Namen. Konten des Systems
  (Kennung unter 1000) lassen sich weder umbenennen noch löschen.

**NFS-Freigaben** und **NFS-Clients** (Zusatz; unter Windows in den Diensten für
UNIX): Freigaben aus `/etc/exports` und `/etc/exports.d/*.exports` anlegen,
ändern, aufheben. Je Computer oder Netz: Lesen/Schreiben, Stammzugriff,
anonyme Kennung, Kerberos. Geändert wird nur die betroffene Zeile; lehnt
`exportfs -ra` sie ab, kommt der vorherige Stand zurück. Kern mit Test:
`common/nfs`. Geprüft mit `exportfs`, nicht mit einem eingehängten Client. Zentrale UNIX-UID/GID, Home und Shell in AD lassen sich ab Server 2003 im Register UNIX von [`dsadmin`](../dsadmin/README.md) pflegen; NSS/idmap und Kerberos bleiben gesonderte Serverkonfiguration.

Ab Server 2003 (`tools=srv03`) steht im Kontextmenü von "Freigegebene Ordner"
und "Freigaben" der Befehl **Schattenkopien konfigurieren...**, siehe
[`common/shadow`](../common/shadow/README.md). Eine neue Freigabe auf einem
Volume mit Schattenkopien bekommt "Vorherige Versionen" gleich mit.

## Symbole

Die Symbole der Knoten (Computerverwaltung, System, Ereignisanzeige,
Freigegebene Ordner, Lokale Benutzer und Gruppen, Datenspeicher,
Datenträgerverwaltung, Dienste und Anwendungen, Dienste, DHCP, DNS,
Routing und RAS) sind aus einem Bildschirmfoto der deutschen
Windows-2000-Computerverwaltung ausgeschnitten (16×16, weißer Rand
transparent) und liegen in [`res/compmgmt/`](res/compmgmt/).

"Lokale Benutzer und Gruppen" trägt dort das rote Kreuz, das Windows auf
einem Domänencontroller zeigt. Dieses Symbol erscheint deshalb nur auf
einem Domänencontroller; sonst steht das allgemeine Benutzer-Symbol da,
bis das Original ohne Kreuz (aus `localsec.dll`) vorliegt.

## Dienste und Anwendungen

Wie im Original erscheinen unter "Dienste und Anwendungen" die
installierten Serverdienste: **DHCP**, **DNS** und **Routing und RAS**
-- jeweils nur, wenn das zugehörige Programm (`dhcpmgr`, `dnsmgr`,
`rras`) installiert ist. Rechts steht wie im Snap-In der Server
("server [192.168.0.10]" bei DHCP); ein Doppelklick oder "Öffnen" im
Kontextmenü startet das eigenständige Programm. Die Unterbäume
(Bereiche, Zonen, Schnittstellen) zeigt dieses Programm, nicht die
Computerverwaltung selbst.

### Dienste

Der Zweig "Dienste und Anwendungen -> Dienste" zeigt dieselbe Ansicht
wie das eigenständige Programm [`services`](../services/README.md) --
es ist buchstäblich dasselbe Widget aus
[`../common/svc`](../common/svc/), das hier nur in die rechte Hälfte
eingehängt wird (ein `FXSwitcher` schaltet zwischen der gewohnten Liste
und der Dienste-Ansicht um). Funktionsumfang, Abbildung auf systemd und
die bewussten Abweichungen vom Original stehen dort beschrieben.

## Bauen
```sh
cd compmgmt
make
./compmgmt
```
Voraussetzung: `samba`/`samba-common-bin` installiert (für
`smbpasswd`/`pdbedit`). Der Dienste-Zweig kompiliert `../common/svc`
mit -- die Quellen stehen im Makefile.

## Verhalten auf einem Domänencontroller

![Hinweis-Banner auf einem Domänencontroller](../docs/compmgmt/screenshots/screenshot-domaenencontroller-hinweis.png)

Anders als bei Windows verschwinden bei uns die lokalen Linux-Konten
**nicht**, wenn der Server per `dcpromo` zum Domänencontroller wird --
`samba-tool domain provision` ersetzt nur Sambas eigene Passwort-
Datenbank, nicht die Unix-Konten selbst (`/etc/passwd` bleibt
unangetastet). Diese Konten werden weiterhin für SSH/`sudo`/
Systemdienste benötigt.

Deshalb sperrt `compmgmt` auf einem Domänencontroller **nicht** wie im
Original, sondern deutet um: ein gelber Hinweis-Banner erklärt, dass
Netzwerk-Anmeldekonten jetzt über
[`dsadmin`](../dsadmin/README.md) verwaltet werden, und alle
`smbpasswd`-Aufrufe (Anlegen/Kennwort/Aktivieren/Deaktivieren/
Löschen) werden übersprungen -- die reine Linux-Kontoverwaltung
(`useradd`/`usermod`/`userdel`/`chpasswd`) läuft unverändert weiter.

## Bekannte Grenzen / mögliche nächste Schritte
- Bei Freigaben: keine Berechtigungsverwaltung (Freigabe- und
  NTFS-Berechtigungen).
- Weitere Zweige der Computerverwaltung (Systeminformationen,
  Leistungsprotokolle und Warnungen, Geräte-Manager, Logische Laufwerke,
  Wechselmedien, Telefonie, WMI-Steuerung, Indexdienst,
  Internet-Informationsdienste) fehlen noch.
- DHCP, DNS und Routing und RAS sind nicht in die Konsole eingebettet,
  sondern öffnen ihr Programm.
- Kein "Benutzer muss Kennwort bei der nächsten Anmeldung ändern" /
  "Kennwort läuft nie ab" (chage-basierte Flags) -- nur "Konto ist
  deaktiviert" wird abgebildet.
- Keine Prüfung, ob eine Gruppe noch die primäre Gruppe eines
  Benutzers ist, bevor sie gelöscht wird (schlägt dann einfach mit
  Fehlermeldung von `groupdel` fehl).
- Kein Sync über PAM (`pam_smbpass`) -- ändert ein Benutzer sein
  Passwort außerhalb von `compmgmt` (z.B. per `passwd`), läuft der
  Samba-Hash auseinander, bis er hier erneut gesetzt wird.

## SAN-Speicher

Unter **Datenspeicher → Datenträgerverwaltung → SAN-Speicher / iSCSI / NVMe-oF...** steht derselbe SAN-Dialog wie in [diskmgmt](../diskmgmt/README.md) bereit: FC-/iSCSI-/NVMe-oF-Geräte, Multipath-WWIDs und Pfadstatus, iSCSI-Discovery, Anmeldung und Sitzungs-Rescan sowie NVMe-TCP/RDMA-Discovery, explizite Verbindung, ANA/Health und Namespace-Inventar. Erkannte SAN-Pfade und beteiligte Volumegruppen bleiben von gewöhnlichen Partitions- und LVM-Aktionen ausgeschlossen. Kein automatischer Logout oder Array-Provisionierung.

## SMB3 / Datei-HA (ab Server 2012)

Unter **Freigegebene Ordner / Freigaben** im Kontextmenü SMB3- und Dateiserver-HA-Einstellungen öffnen. Eine vorhandene Freigabe kann direkt als Vorgabe gewählt werden. Kein eigener SMB-Manager; die bestehenden Freigaben/Sitzungen/Dateien bleiben unverändert. Der lokale Dialog verwendet die gemeinsamen Worker aus ice2k-cli; Server-Manager öffnet denselben Dialog. Details und Grenzen: [DE/EN](../common/haops/SMB.md).

EN: Shared Folders / Shares → SMB3 and file server HA settings (Server 2012+), also accessible through Server Manager. No separate console. Local only; remote status/actions via Admin Center.
