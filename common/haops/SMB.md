# SMB-Einstellungen und Dateiservercluster

Computerverwaltung > Freigegebene Ordner > `SMB-Einstellungen...` (ab
`tools=srv12`), auch im Kontextmenü jeder Freigabe, im Server-Manager und im Admin
Center. Oberfläche: `console.cpp` und `smbwizard.h` (FOX), Arbeit: `smb_worker.py`,
`smb_core.py` (Einstellungen) und `smbha.py` (Cluster) aus `ice2k-cli`, auch auf einem
anderen Computer. Domänencontroller werden nicht geändert.

## Einstellungen

- **Server:** Verschlüsselung, Multichannel, nur SMB 3.0 und neuer.
- **Freigaben:** Verschlüsselung je Freigabe.
- Ein einzelner Server beendet Samba dafür nach Rückfrage kurz, ein Cluster nicht.
  `testparm` prüft die neue `smb.conf` vorher; die alte bleibt als
  `smb.conf.ice2k-*.bak`. Dateien mit `include`, Registry-Freigaben oder doppelten
  Einträgen ändert das Programm nicht.

## Samba 4.25

`Samba 4.25 installieren...` trägt bei Bedarf `trixie-backports` ein
(`/etc/apt/sources.list.d/ice2k-backports.sources`), zeigt die Pakete, beendet Samba,
sichert `/etc/samba`, `/etc/ctdb`, `/etc/ocfs2`, `/var/lib/samba` und `/var/lib/ctdb`
nach `/var/backups/ice2k-samba` und installiert. Ihre `smb.conf` bleibt. Parameter, die
4.25 nicht mehr kennt, werden auskommentiert (`getwd cache` und alles, was `testparm`
als unbekannt meldet). Knoten mit älterem Samba und mit 4.25 dürfen nicht gleichzeitig
in einem Cluster laufen: für den Wechsel alle Knoten beenden.

## Dateiservercluster

Mehrere Server bieten dieselben Freigaben von einer gemeinsamen SAN-LUN an. Fällt
einer aus, übernimmt ein anderer Adresse und offene Dateien. Der Assistent richtet alle
Server von einer Stelle aus über SSH ein.

| Baustein | Aufgabe |
| --- | --- |
| OCFS2 mit O2CB | gemeinsames Dateisystem; schließt einen toten Knoten sicher aus (er startet neu) |
| CTDB | gemeinsame Datenbanken, Adressen für Clients, startet Samba |
| Samba 4.25 | `persistent handles` mit `continuous availability` je Freigabe |
| `samba-dcerpcd`, `rpcd_witness` | meldet Clients den Umzug sofort |

**Voraussetzungen:** mindestens zwei Server mit Debian 13 und Standardkernel (nicht
`cloud`), keine Domänencontroller, dieselbe LUN auf allen Servern, je eine freie
Clientadresse, Clients mit SMB 3 (ab Windows 8 und Server 2012). In Proxmox den
gemeinsamen Datenträger im Format raw anlegen, nicht qcow2.

**Übernahme eines vorhandenen Clusters:** Läuft OCFS2/CTDB schon, schlägt der Assistent
Clustername, Ordner, Adresse und Namen daraus vor. Den Datenträger übernimmt er
unverändert. Abweichende Dateien werden vorher als `*.ice2k-*.bak` gesichert.

### Was der Assistent anders macht als viele Anleitungen

- **Sperrdatei:** CTDBs eigener Helfer sperrt mit `fcntl`. OCFS2 gibt das mit O2CB nur
  auf dem eigenen Knoten weiter; clusterweit ist dort `flock`. `ctdb_lock.py` verwendet
  `flock`. Der Assistent prüft zwischen allen Knoten, ob die Sperre wirkt, und bricht
  sonst ab.
- **Warten auf die Sperre:** CTDB bemerkt einen Ausfall meist vor O2CB. Bis dahin hält
  der tote Knoten die Sperre noch. Lehnt der Helfer sofort ab (`flock -n`), sperrt sich
  der gesunde Knoten selbst, ab Werk für 300 Sekunden. `ctdb_lock.py` wartet deshalb,
  aber nur beim Leiter: Der Hauptprozess prüft mit demselben Helfer, ob die Sperre belegt ist.
- **Dateikennung:** `vfs_fileid` mit `fsid`. Sonst steckt die Gerätenummer der Platte
  darin, und ein anderer Knoten findet die offenen Dateien nicht wieder.
- **Start:** Netz, O2CB, Datenträger, CTDB. `ocfs2.service` bleibt aus, weil es mit dem
  Einhängen durch systemd um die Wette liefe. `allow-hotplug` der Knotenverbindung wird
  zu `auto`, damit O2CB seine Adresse vorfindet.
- **Datenträger weg:** Fehlt er oder ist er schreibgeschützt, gibt der Knoten seine
  Adressen ab (`06.ice2k.script`).
- **Beenden:** Unter Last bleibt mitunter ein Hilfsprozess von CTDB übrig, und
  `ctdb shutdown` wartet ewig. Der Dienst wartet deshalb auf den Hauptprozess.
- **IPv6:** Samba öffnet die RPC-Anschlüsse nur, wenn der Kernel IPv6 kennt. Mit
  `ipv6.disable=1` fehlt der Witness-Dienst; die Statusseite weist darauf hin.
- **smb.conf:** Ein Zeitgeber gleicht sie alle 30 Sekunden über den gemeinsamen
  Datenträger ab.

### Erkennungszeit

| Auswahl | O2CB Schwelle | CTDB | geeignet |
| --- | --- | --- | --- |
| etwa 4 s | 3 | 3 s | nur ohne Multipath |
| etwa 14 s | 8 | 5 s | schneller Pfadwechsel |
| etwa 30 s | 16 | 10 s | Vorgabe |
| etwa 60 s | 31 | 25 s | langsames SAN; knapp, weil Clients nach 60 s aufgeben |

Ein Knoten, der die LUN so lange nicht erreicht, startet neu. Die Zeit muss deshalb
länger sein als ein Pfadwechsel im SAN.

### Grenzen

- "Nahtlos" heißt: Programme behalten ihre offenen Dateien. Der Zugriff steht während der
  Übernahme still.
- Persistent Handles gelten in Samba 4.25 noch als Versuch.
- Clients mit SMB 2 oder ohne Persistent Handles verlieren offene Dateien, ebenso
  alternative Datenströme.
- Kontinuierlich verfügbare Freigaben nur über SMB verwenden, nicht über NFS oder lokale
  Programme. Schreiben ist langsamer, weil jeder Vorgang sofort auf die LUN geht.
- Die LUN bleibt ein einzelner Punkt; das SAN muss selbst redundant sein.
- Zwei Knoten, die sich nur gegenseitig nicht erreichen: Der mit der höheren Nummer startet neu.

### Wartung

`Wartung beginnen...` verschiebt die Clients auf die anderen Server. Danach darf der
Server neu starten. `Wartung beenden` nimmt ihn wieder auf.

## Tests

Geprüft am 30.12.2026 mit selbst gebautem Samba 4.25.4 und CTDB: zwei Knoten in
getrennten Namensräumen auf einem Rechner, gemeinsamer Ordner statt OCFS2, Client in
Python (SMB 3.1.1, Persistent Handles), Erkennung "etwa 14 s".

| Fall | Zugriff steht still | Ergebnis |
| --- | --- | --- |
| Stromausfall, Datei offen und gesperrt | 7 s | offen, Inhalt und Sperre erhalten; andere Clients kommen inzwischen nicht an die Datei |
| Stromausfall, OCFS2-Sperre wird erst nach 14 s frei (nachgestellt) | 14,5 s | wie oben, 4007 fortlaufende Schreibvorgänge vollständig |
| Stromausfall, je 600 MB hoch und herunter | 5,4 bis 6,4 s | 5 von 5 Läufen, Prüfsummen gleich |
| Wartung, dieselben Kopien | 0,2 bis 0,3 s | 5 von 5 Läufen, Prüfsummen gleich |
| Wartung, dann Knoten herunterfahren, dieselben Kopien | 0,3 s | 15 von 15 Läufen, Prüfsummen gleich |
| `smbd` abgestürzt | 2,1 s | offen |
| beide Knoten gleichzeitig abgestürzt und neu gestartet | 26 s | offen |

Außerdem: Übernahme lokaler Samba-Benutzer nach CTDB, Migration einer vorhandenen
`smb.conf` mit `testparm` 4.25.4, Witness meldet beide Clientadressen. Den Assistenten
hat ein Durchlauf über echtes SSH mit nachgebildeten Antworten geprüft.

**Offen:** OCFS2/O2CB mit echter LUN samt Knotenausschluss und Pfadwechsel, Windows-Clients
(auch Office und Explorer-Kopien), Domänenbeitritt des Clusters, Paketupdate aus den
Backports auf einem echten Debian 13, Systemstart. Abnahme: `docs/ha-plan-de.md`.

## English

Computer Management > Shared Folders > `SMB-Einstellungen...` manages encryption,
multichannel and minimum dialect. The `Dateiservercluster` node contains a wizard that
sets up a highly available file server on all nodes from one place: Samba 4.25 from
trixie-backports (backup and configuration migration included), OCFS2 with O2CB on a
shared LUN, CTDB, the witness service and persistent handles. Open files survive a node
failure; access pauses meanwhile.

`ctdb_lock.py` replaces CTDB's `fcntl` lock helper, because OCFS2 with O2CB honours only
`flock` across nodes. It waits for O2CB to release a dead node's lock, so the survivor
does not ban itself. The wizard checks the lock between all nodes before it continues.

Limits: persistent handles are experimental in Samba 4.25; clients need SMB 3; shares
with continuous availability must be used through SMB only; the SAN itself must be
redundant. Tested with two nodes on one machine, not yet with real OCFS2, a SAN or
Windows clients.
