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

## Remote-VSS: Windows-Backupsoftware (FSRVP)

Die vorhandenen zeitgesteuerten Schattenkopien sind kein vollständiger Windows-VSS-Dienst.
Ab Server 2003 bietet das Register zusätzlich **Remote-VSS (FSRVP)...**:
Samba empfängt die Remote-Snapshot-Anfragen und reicht sie über `vfs_snapper`
an Snapper/D-Bus weiter. Es werden keine eigenen Windows-VSS-Writer implementiert.

1. Auf einem eigenständigen Samba-Dateiserver oder AD-Mitglied installieren:
   `apt install snapper samba-vfs-modules btrfs-progs lvm2`. Nicht auf dem AD-DC.
2. Eine normale Freigabe mit einem eigenen Btrfs-Untervolume oder exakt dem
   Mountpunkt eines ext4/XFS-Thin-LVs vorbereiten. Keine Pfad-Aliase, Root,
   Bind-Mounts oder Unterordner eines Thin-LVs. Kein anderes Snapshot-VFS
   auf dieser Freigabe; bestehende zeitgesteuerte Snapshots bleiben unabhängig.
3. Im Dialog Freigabe wählen. Vorhandene Snapper-Konfiguration mit exakt
   passendem Pfad wird erkannt; andernfalls mit eindeutigem Namen anlegen.
   Die neue Konfiguration aktiviert keine automatischen Snapper-Zeitpläne.
4. FSRVP aktivieren: Die GUI ergänzt bestehende VFS-Module um `snapper`
   und, falls noch nicht aktiv, `registry shares = yes` und
   `include = registry` in [global]. Vorhandene nicht aktive Registry-Daten,
   externe Includes und abweichende Snapshot-VFS werden nicht überschrieben.
   `testparm` prüft die Änderung; Sicherung: `smb.conf.ice2k-fsrvp`.
   Bei Bedarf Samba im Wartungsfenster neu starten und Clients neu verbinden.
5. Berechtigungen gezielt setzen, z.B.
   `snapper -c ice2k-vss set-config ALLOW_USERS=backupfachkonto SYNC_ACL=yes`.
   Das Konto muss auf Linux/NSS auflösbar sein, Samba-seitig die erforderlichen
   Backuprechte besitzen und auf die Freigabe zugreifen können. DiskShadow
   authentifiziert sich zunächst ggf. mit einem AD-Computerkonto, das ebenfalls
   geeignet berechtigt werden muss. Keine Freigabe an allgemeine Benutzergruppen.
   Der Dialog vergibt absichtlich keine Rechte automatisch.
6. Mit `snapper -c ice2k-vss list` und einem geeigneten FSRVP-Client (z.B.
   DiskShadow auf einem unterstützten Windows Server) einen Snapshot anfordern,
   lesen und wieder freigeben. Auf beiden Backend-Typen und mit den tatsächlich
   eingesetzten Backupkonten testen. Snapper-Platzverbrauch separat überwachen.

Deaktivieren entfernt nur das von ice2k hinzugefügte VFS-Modul; globale
Registry-Einstellungen, Snapper-Konfiguration und Snapshots bleiben bestehen.
Snapper und der interne Zeitplan sind getrennte Snapshot-Verwaltungen.
Kein lokaler Windows-VSS-Provider, keine Linux-Anwendungs-Writer, keine
garantierte anwendungs- oder volumenübergreifende Konsistenz. FSRVP-Live-Tests
stehen noch aus.

Referenz: [Samba vfs_snapper](https://www.samba.org/samba/docs/current/man-html/vfs_snapper.8.html),
[Snapper (Debian)](https://manpages.debian.org/trixie/snapper/snapper.8.en.html).

## Test

```sh
cd common/shadow
g++ -std=c++17 test_shadowcore.cpp shadowcore.cpp -o test_shadowcore && ./test_shadowcore
sudo ./test_shadow.sh ./test_shadowcore /mnt/test   # nur Testserver: leeres btrfs, ändert smb.conf
```

## Dateiversionen

`versionscript.h` ist ein Dienst (Python, nur Standardbibliothek), der über fanotify
jede gespeicherte Änderung freigegebener Dateien als Reflink in einen `@GMT-...`-Ordner
neben den Schattenkopien legt. `shadow_copy2` zeigt beides an. Gewöhnliche Ordner sind
Dateiversionen, Untervolumes sind Schattenkopien. Test: `test_versions.sh SKRIPT`
(Skript mit `test_shadowcore --versions`), der Umzug auf btrfs mit `test_move.sh`.
