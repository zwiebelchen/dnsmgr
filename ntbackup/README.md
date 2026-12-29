# ntbackup -- Sicherung

Nachbau des Sicherungsprogramms aus Windows 2000 und Server 2003 mit
Automatischer Systemwiederherstellung (ASR).

![Sichern](../docs/ntbackup/sichern.png)
![Medien wiederherstellen und verwalten](../docs/ntbackup/wiederherstellen.png)
![Aufträge planen](../docs/ntbackup/auftraege.png)

## Umfang

- **Sichern**: Laufwerke, Ordner und Dateien mit Kontrollkästchen auswählen,
  auch Ausnahmen; dazu *Systemstatus* und *Exchange-Postfächer*
- **Wiederherstellen** am ursprünglichen Ort oder in einem anderen Ordner;
  vorhandene Dateien behalten, nur ältere oder alle ersetzen
- **Aufträge planen** im Kalender, mit Aufbewahrung nach Tagen, Wochen, Monaten
- **ASR**: ganzes System samt Startabbild (ISO), das Partitionen, LVM,
  Dateisysteme und Startladeprogramm auf einer leeren Festplatte neu einrichtet
- **Assistenten** für Sicherung, Wiederherstellung, isolierte AD-Wiederherstellung und ASR, Berichte, Ereignisprotokoll, E-Mail bei Fehlern
- andere Server über "Verbindung mit anderem Computer herstellen..."

## Unterbau

| Aufgabe | Umsetzung |
|---|---|
| Daten | [restic](https://restic.net): verschlüsselt, ohne Doppelte; jede Sicherung ist vollständig, übertragen wird nur Neues. Die Arten Normal, Inkrementell, Differenziell entfallen deshalb |
| Sicherungsmedium | Ordner (USB, zweite Platte, eingehängtes Netzlaufwerk), Windows-Freigabe, SFTP, S3 |
| geöffnete Dateien | Schattenkopie auf btrfs (mit Untervolumes) und LVM-Thin-Pool; sonst wird direkt gelesen, das steht im Bericht |
| Active Directory | `samba-tool domain backup offline`, auch bei laufendem Dienst |
| Datenbanken | `pg_dumpall`, `mariadb-dump`, wenn die Server laufen |
| Startabbild | [Relax-and-Recover](https://relax-and-recover.org) mit `BACKUP=EXTERNAL`; `/etc/rear/local.conf` gilt weiter und bleibt unverändert |
| Zeitplan | systemd-Timer `ice2k-backup@<Auftrag>`, Versäumtes wird nachgeholt |

Der Systemstatus umfasst `/etc`, `/root`, `/usr/local`, die Daten von Samba,
Kea, BIND, Prosody und CUPS, die Paketliste und die Partitionstabelle.

Die Arbeit macht `ice2k-backup.py`, reines Python ohne Zusatzpakete. Es steckt im
Programm und legt sich beim ersten Auftrag unter `/usr/local/lib/ice2k/` ab.
Gelesen wird aus einem Abbild des Dateisystems in einem eigenen
Mount-Namensraum: Die Pfade in der Sicherung sind die gewohnten, und nach einem
Absturz bleibt nichts eingehängt.

| Datei | Inhalt |
|---|---|
| `/etc/ice2k/backup/backup.conf` | Medien, Aufträge, Optionen |
| `/etc/ice2k/backup/<ID>.key`, `.secret` | Schlüssel und Kennwörter, nur für root |
| `/var/lib/ice2k/backup/berichte/` | Berichte |
| `/var/lib/ice2k/backup/asr/` | Startabbild |

**Der Schlüssel des Mediums muss außerhalb des Servers liegen.** Ohne ihn sind
die Sicherungen verloren. Mit ihm geht es notfalls auch ohne ice2k:
`restic -r /media/sicherung/server1 snapshots`

## Grenzen

- Kein AD-Rollback im laufenden Betrieb, keine Wiederherstellung eines einzelnen DC neben gesunden DCs. Der AD-Assistent erstellt einen neuen DC im geschützten Zielordner, nicht in der Live-Konfiguration.
- Vorhandene Dateien beim Wiederherstellen auszulassen braucht restic 0.17
  (Debian 13); mit älteren geht nur "immer ersetzen".
- ASR braucht ein Medium außerhalb der Systemfestplatte.
- Bandlaufwerke, `.bkf`-Dateien und Medienpools gibt es nicht.

## Bauen und testen

```
make && ./ntbackup
make test                                # Kern
sudo ./test_backup.sh /mnt/btrfs /mnt/medium    # Dienstteil, nur auf einem Testserver
```

`ntbackup /backup` und `ntbackup /asr` öffnen gleich den Assistenten.


## Active Directory wiederherstellen / Active Directory recovery

Die Systemstatus-Sicherung enthält auf einem Samba-DC einen nativen
`samba-tool domain backup offline`-Abzug einschließlich SYSVOL. Ein
fehlgeschlagener Abzug wird als Fehler im Bericht markiert und nicht als
Teilarchiv abgelegt.

1. Einen isolierten Wiederherstellungsserver mit installierten Samba-Werkzeugen
   (passende Samba-Version, `samba-tool`, `testparm`), ohne vorhandene AD-Daten
   und ohne laufende Samba-Dienste bereitstellen. Sicherungsmedium und Schlüssel
   mit ntbackup verbinden.
2. **Active Directory wiederherstellen…** im Menü oder auf der Startseite
   öffnen, Sicherung und AD-Archiv auswählen. Neuer NetBIOS-Name und geplante
   IPv4-Adresse angeben; Isolation bestätigen. Bei gesunden anderen DCs
   abbrechen und stattdessen den ausgefallenen DC neu beitreten lassen.
3. Der Assistent pinnt die vollständige restic-Snapshot-ID, liest das
   verschlüsselte Archiv, prüft Archivpfade und Platzbedarf und führt
   `samba-tool domain backup restore` aus. Neuer root-geschützter Ordner:
   `/var/lib/ice2k/backup/ad-recovery/<DC>-<Zufall>/`. Die Konfiguration
   und DB-Pfade werden geprüft; der Bericht nennt das Ergebnis.
4. Keine Live-Konfiguration, keine Aktivierung oder produktive Umschaltung.
   Im isolierten Netz DNS, SYSVOL, Benutzeranmeldung und Domänenzustand
   prüfen. Alte DCs nicht erneut mit der wiederhergestellten Domäne verbinden.
   Bei Fehlschlag bleibt der unvollständige Ordner geschützt zur Diagnose.
   Schützen Sie die gespeicherten AD-Geheimnisse und entfernen Sie nicht
   mehr benötigte Wiederherstellungen kontrolliert. Normale Sicherungen
   schließen den Wiederherstellungsordner aus.

System-state backup on a Samba DC includes its native offline domain backup
with SYSVOL; failed archives are not included. In an isolated recovery
environment, install compatible Samba tools first, with no existing AD data
or running Samba services. Connect the backup medium and key, open
**Active Directory wiederherstellen…** (Restore Active Directory) from
the menu or welcome page, choose snapshot and native archive, enter a new
NetBIOS server name and planned IPv4 address, and confirm isolation.
The wizard pins the full snapshot ID, extracts the authenticated archive,
checks archive paths and space, invokes native Samba domain restore and checks
the resulting configuration in a fresh root-protected directory under
`/var/lib/ice2k/backup/ad-recovery/`. No live configuration replacement,
service start or production cutover. Test DNS, SYSVOL, logon and domain
consistency in an isolated network before proceeding. Never reconnect old
DCs to the restored domain; if healthy replicas remain, rejoin a new DC
instead. Partial results remain protected for diagnosis. Recovery directories
are excluded from normal backup. The native Samba/restic integration needs
a real disaster-recovery lab test; unit tests do not establish production
readiness.
