# dfs -- Verteiltes Dateisystem

Nachbau des Snap-Ins "Verteiltes Dateisystem" (DFS) aus Windows 2000
Server.

## Aufbau

Links der Baum mit "Verteiltes Dateisystem", darunter die DFS-Stämme
dieses Servers und je Stamm seine Verknüpfungen. Rechts die Liste --
je nach Auswahl die Stämme, die Verknüpfungen eines Stammes oder die
Verweisziele einer Verknüpfung. Angelegt, geändert und gelöscht wird
über das Kontextmenü und das Menü "Vorgang".

## Unterbau

Samba bildet DFS vollständig ab:

| Windows | Hier |
|---|---|
| DFS-Stamm | Freigabe in der `smb.conf` mit `msdfs root = yes` |
| DFS-Verknüpfung | Symlink im Verzeichnis dieser Freigabe mit dem Ziel `msdfs:server\freigabe` |
| Replikat einer Verknüpfung | weiteres Ziel im selben Symlink, durch Komma getrennt |

- **Neuer DFS-Stamm** legt das Verzeichnis an, ergänzt die Freigabe in
  der `smb.conf` und lädt die Konfiguration neu
  (`smbcontrol all reload-config`, ersatzweise `systemctl reload-or-restart`).
- **Stamm entfernen** nimmt nur die Freigabe aus der Konfiguration; das
  Verzeichnis und die Verknüpfungen darin bleiben erhalten. Die Rückfrage
  sagt das.
- **Neue DFS-Verknüpfung** und **Neues Replikat** schreiben den Symlink;
  eingegeben wird das Ziel als UNC-Pfad (`\\server\freigabe`).
- `host msdfs = yes` ist Samba-Vorgabe und wird vorausgesetzt.

## Abgleich mit dem Original

Texte und Symbole stammen aus der deutschen `dfsgui.dll` (Windows 2000
SP4; die DLL selbst liegt nicht im Repository):

- Fenster- und Wurzeltitel "Verteiltes Dateisystem (DFS)" (Text 102)
- Befehle "Ne&uen DFS-Stamm...", "Neue DFS-&Verknüpfung...", "Neues
  &Replikat...", "DFS-Stamm &löschen", "DFS-Ver&knüpfung entfernen",
  "&Replikat entfernen" (Texte 262, 300-303, 351-352, 400)
- Rückfragen beim Löschen von Stamm, Verknüpfung und Replikat
  (Texte 190, 192, 193)
- Dialogtitel "Assistent zum Erstellen eines neuen DFS-Stamms", "Neue
  DFS-Verknüpfung erstellen" und "Neues Replikat hinzufügen" samt ihren
  Beschriftungen (Dialoge 116, 194, 205)
- Symbole unter `res/dfsgui`: Wurzel, DFS-Stamm, Verknüpfung, Replikat

## Domänenbasierte Stämme

![Replikation](../docs/dfs/replikation.png)

Die Definition steht im Active Directory unter
`CN=Dfs-Configuration,CN=System`, im Format "Version 2" nach MS-DFSNM (Klassen
`msDFS-Namespacev2`, `msDFS-Linkv2`). Die Replikation des Verzeichnisses bringt
sie auf jeden Domänencontroller. Dort macht `ice2k-dfs.timer` alle fünf Minuten
daraus eine Freigabe mit `msdfs root = yes` und die Verweise unter
`/var/lib/ice2k/dfs/<Name>`.

Clients öffnen `\\firma.example\<Name>`. Der Domänenname führt auf irgendeinen
Domänencontroller. Deshalb gilt:

- Namespaceserver können nur Domänencontroller sein.
- **Der Stamm gehört auf alle.** "Stammreplikate..." richtet ihn über SSH auf
  den übrigen ein; die Statuszeile nennt Server, auf denen er fehlt.

Samba selbst wertet die AD-Einträge nicht aus, es sieht nur die Freigabe. Ob die
Windows-Konsole den Stamm lesen und ändern kann, ist nicht geprüft.

## Replikation

Eine Replikationsgruppe hält je einen Ordner auf zwei oder mehr Servern gleich,
in alle Richtungen. Den Abgleich macht **Syncthing** in einer eigenen Instanz
(`ice2k-dfsr.service`, `/var/lib/ice2k/dfsr`). Es überträgt nur geänderte Blöcke,
wie die "Remotedifferenzialkomprimierung" der DFS-Replikation.

- Verbindung direkt zwischen den Mitgliedern über TCP 22000, verschlüsselt und
  gegenseitig ausgewiesen. Relays, Suche im Netz, automatische Updates und
  Nutzungsberichte von Syncthing sind abgeschaltet; die Verwaltung lauscht nur
  auf einem Unix-Socket.
- Mit übertragen werden Besitzer, Rechte, POSIX- und NT-ACLs.
- Konflikte: Die neuere Fassung gewinnt, die ältere bleibt als
  `name.sync-conflict-….ext` liegen. Gelöschtes und Überschriebenes liegt 30 Tage
  in `.stversions`.
- Schattenkopien (`.shadowcopy`) und der Dateifilter (`~*`, `*.bak`, `*.tmp` wie im
  Original) bleiben außen vor.
- Eingerichtet wird jedes Mitglied über SSH; `/etc/ice2k/dfsr.conf` ist auf allen
  gleich.

**Grenzen:** Kennungen (UID, GID) müssen auf allen Mitgliedern dasselbe Konto
bedeuten. Domänenmitglieder mit gleicher `idmap`-Einstellung (`rid`, `ad`) erfüllen
das. Domänencontroller vergeben sie je für sich, dort sind einheitliche
`uidNumber`/`gidNumber` nötig. Dateisperren gelten nur je Server: Zwei Benutzer
können dieselbe Datei auf verschiedenen Servern gleichzeitig ändern, das ergibt
einen Konflikt. `sysvol` gehört nicht in eine Replikationsgruppe. Zeitpläne und
Topologien (Hub-and-Spoke) fehlen, jedes Mitglied verbindet sich mit jedem.

## Abweichungen vom Original

- Status "Aktiviert"/"Offline" ist die Einstellung; ob ein Ziel erreichbar ist,
  wird nicht geprüft. Offline schalten geht nur in Domänenstämmen.
- Verknüpfungen eigenständiger Stämme haben keinen Kommentar und keinen
  Zwischenspeicher-Wert (Timeout), weil ein Symlink dafür keinen Platz bietet.
- "Anzeige des DFS-Stamms entfernen" und "Status überprüfen" fehlen.
- Ab `tools=srv03r2` heißt das Programm "DFS-Verwaltung" mit den Knoten
  "Namespaces" und "Replikation"; deren Dialoge sind nachempfunden.

## Bauen

```sh
cd dfs && make && ./dfs
make test
sudo ./test_repl.sh                                  # zwei Instanzen auf einem Rechner
sudo ./test_domain.sh administrator%KENNWORT daten   # nur Testdomäne
```
