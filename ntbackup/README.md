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
- drei **Assistenten**, Berichte, Ereignisprotokoll, E-Mail bei Fehlern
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

- Das AD im laufenden Betrieb zurücksetzen geht nicht. Der Abzug wird mit
  `samba-tool domain backup restore` zu einem neuen Domänencontroller
  (Handbuch, Kapitel "Sicherung und Wiederherstellung").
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
