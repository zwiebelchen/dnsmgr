# fsrm -- Ressourcen-Manager für Dateiserver

Nachbau des Snap-Ins aus Windows Server 2003 R2.

![Kontingente](../docs/fsrm/kontingente.png)
![Dateiprüfung](../docs/fsrm/dateipruefung.png)
![Speicherbericht](../docs/fsrm/bericht.png)

## Umfang

- **Kontingente** je Ordner, hart oder weich, mit Schwellenwerten; auf Wunsch
  automatisch für jeden Unterordner. Vorlagen, deren Änderung auf Wunsch auf
  die daraus erstellten Kontingente durchschlägt.
- **Dateiprüfungen** nach Dateigruppen, aktiv (abweisen) oder passiv (melden)
- **Speicherberichte** als HTML: doppelte, große, lange nicht und zuletzt
  verwendete Dateien, nach Besitzer, nach Dateigruppe, Kontingentverwendung,
  Dateiprüfungsüberwachung; nach Zeitplan oder sofort
- **Meldungen** ins Ereignisprotokoll und per E-Mail

## Unterbau

| Aufgabe | Umsetzung |
|---|---|
| harte Grenze, btrfs | `btrfs qgroup limit` auf ein Untervolume. Leere Ordner werden nach Rückfrage umgewandelt, Besitzer, Rechte und ACLs bleiben |
| harte Grenze, ext4/XFS | Projektkontingent (`chattr -p`, `setquota -P`), Volume mit `prjquota` eingehängt; Projektnummern ab 420000 |
| weiche Grenze | Belegung zählen, auf jedem Dateisystem |
| aktive Dateiprüfung | `veto files` in der `smb.conf`, vorhandene und globale Muster bleiben erhalten |
| passive Dateiprüfung | regelmäßiger Durchlauf nach neuen Dateien |

Die Arbeit macht `ice2k-fsrm.py`, reines Python ohne Zusatzpakete. Es steckt im
Programm (`agent.h`) und wird beim Speichern als `/usr/local/lib/ice2k/ice2k-fsrm`
auf dem Server abgelegt, auch auf einem per SSH verwalteten. `ice2k-fsrm.timer`
startet es alle zehn Minuten. Teure Durchläufe legen danach eine Pause vom
Zwanzigfachen ihrer Dauer ein. Vor jeder Änderung der `smb.conf` prüft
`testparm` die neue Fassung; der vorige Stand liegt in `smb.conf.ice2k-fsrm`.

| Datei | Inhalt |
|---|---|
| `/etc/ice2k/fsrm.conf` | Einstellungen, Format in `fsrmcore.h` |
| `/var/lib/ice2k/fsrm/state.json` | Belegung, Höchststände, Meldungen |
| `/var/lib/ice2k/fsrm/berichte/` | die letzten 50 Berichte je Auftrag, nur für root |

## Abweichungen und Grenzen

- Eine aktive Prüfung gilt für ganze Freigaben, nicht für einzelne Unterordner,
  und nur für Zugriffe über Samba. Bereits vorhandene passende Dateien **blendet
  Samba aus**; das Programm zählt sie vorher und fragt nach. Unter Windows
  bleiben sie sichtbar.
- Abgewiesene Versuche meldet Samba nicht; die Überwachung nennt nur Dateien, die
  auf dem Server angekommen sind.
- Automatische Kontingente auf btrfs sind weich, solange die Unterordner keine
  Untervolumes sind. In solchen Fällen steht der Grund in der Spalte "Hinweis".
- Auf btrfs kosten qgroups zusammen mit vielen Snapshots Leistung.
- Offen: Ausnahmen, Ausschlussmuster in Dateigruppen, Befehle bei
  Schwellenwerten, E-Mail an den Benutzer, Berichte als CSV/XML.
- Das Original lag nicht vor; Aufbau und Texte sind nachempfunden, die Symbole
  eigene.

## Bauen und testen

```sh
cd fsrm && make && ./fsrm
make test                         # Kern ohne Oberfläche
sudo ./test_fsrm.sh /mnt/test     # nur Testserver: leeres btrfs, ändert smb.conf
```
