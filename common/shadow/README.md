# common/shadow -- Schattenkopien freigegebener Ordner

Neu in Windows Server 2003: Der Server hält den Stand eines Volumes zu festen
Zeiten fest. Benutzer holen gelöschte oder überschriebene Dateien im Explorer
unter "Vorherige Versionen" selbst zurück.

Zu finden (ab `tools=srv03`) in der Datenträgerverwaltung unter Eigenschaften
eines Volumes, Register "Schattenkopien", und in der Computerverwaltung im
Kontextmenü von "Freigegebene Ordner".

## Voraussetzungen

| Volume | Geht? |
|---|---|
| btrfs (eingehängt ist ein Untervolume) | ja, braucht `btrfs-progs` |
| ext4/XFS auf LVM im Thin-Pool | ja, braucht `lvm2` |
| ext4/XFS auf gewöhnlichem LVM | nein: jeder Snapshot bremst alle Schreibzugriffe und wird ungültig, wenn sein Platz voll ist |
| ext4/XFS direkt auf einer Partition | nein |

Clients: ab Windows Vista eingebaut. Windows 2000 und XP brauchen den
"Shadow Copy Client" von Microsoft.

## Ablauf

- Eine Kopie ist ein schreibgeschützter Snapshot namens `@GMT-2026.12.28-11.00.00`
  (UTC), bei btrfs in `.shadowcopy` auf dem Volume, bei LVM eingehängt unter
  `/var/lib/ice2k/shadowcopy`.
- Samba zeigt sie über das Modul `shadow_copy2`. "Aktivieren" trägt es bei jeder
  Freigabe des Volumes hinter den vorhandenen `vfs objects` ein, "Deaktivieren"
  nimmt es zurück. Von Hand eingerichtete `shadow_copy2`-Freigaben bleiben
  unberührt. Vor dem Schreiben prüft `testparm` die neue Datei; der vorige Stand
  liegt in `/etc/samba/smb.conf.ice2k-shadowcopy`.
- Zeitplan: systemd-Timer `ice2k-shadowcopy@….timer`, Vorgabe wie im Original
  Mo-Fr 7:00 und 12:00 Uhr. Einstellungen in `/etc/ice2k/shadowcopy/*.conf`.
- Die Arbeit macht `/usr/local/lib/ice2k/ice2k-shadowcopy`. Das Programm legt es
  beim Aktivieren auf dem Server ab, auch auf einem per SSH verwalteten.

## Abweichungen und Grenzen

- Statt einer Größe in MB gibt es eine Höchstzahl (Vorgabe 64) und einen
  Mindestanteil freien Platzes (Vorgabe 10 %, bei LVM im Pool). Wie viel eine
  einzelne Kopie belegt, lässt sich bei Snapshots nur aufwendig ermitteln.
- Ausgenommen sind `[homes]`, Drucker, `sysvol`, `netlogon`, DFS-Stämme und
  Pfade mit Platzhaltern wie `%U`, ebenso Ordner in einem eigenen
  btrfs-Untervolume: Dessen Inhalt steckt nicht in der Kopie des Volumes.
- Bereits verbundene Clients sehen die Kopien erst nach dem Neuverbinden.
- "Wiederherstellen..." für ein ganzes Volume fehlt.
- Das Original (`shell32.dll` von Server 2003) lag nicht vor; Aufbau und Texte
  sind nachempfunden.
- **Keine Sicherung:** Die Kopien liegen auf demselben Volume.

## Test

```sh
cd common/shadow
g++ -std=c++17 test_shadowcore.cpp shadowcore.cpp -o test_shadowcore && ./test_shadowcore
sudo ./test_shadow.sh ./test_shadowcore /mnt/test   # nur Testserver: leeres btrfs, ändert smb.conf
```
