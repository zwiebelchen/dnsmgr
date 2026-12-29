# diskmgmt -- Datenträgerverwaltung

Nachbau von `diskmgmt.msc` aus Windows 2000. Dieselbe Ansicht zeigt die
Computerverwaltung unter "Datenspeicher → Datenträgerverwaltung"; beide
nutzen den Baustein `common/disk`.

## Aufbau

Wie im Original: oben die Volumeliste mit den Spalten Datenträger,
Layout, Typ, Dateisystem, Status, Kapazität, Freier Speicher, % frei,
Fehlertoleranz und Restkapazität; unten die grafische Ansicht mit einem Block
je Datenträger ("Datenträger 0 / Basis / 256 MB / Online") und farbigen
Balken je Abschnitt, darunter die Legende. Eine Auswahl in der Liste
markiert den Abschnitt in der Grafik und umgekehrt.

## SAN-Speicher, iSCSI- und NVMe-oF-Initiator

Über **SAN-Speicher / iSCSI / NVMe-oF...** in der Datenträgerverwaltung (auch in der
Computerverwaltung) steht eine gemeinsame Verwaltung für hostseitig
angeschlossene SAN-Datenträger bereit.

- **LUNs / Multipath:** Alias, WWID, Kernel-Gerät, DM-Status, Größe,
  Schreibschutz, Anzahl aktiver Pfade und Hersteller über multipathd.
- **Multipath-Pfade:** einzelne SCSI-Pfade samt H:C:T:L, WWID, DM- und
  Checker-Status. Auch fehlgeschlagene Pfade werden angezeigt.
- **SAN-Geräte:** Kernel-Inventar aus lsblk, dedupliziert nach
  Gerätepfad; einzelne FC-, iSCSI- und NVMe-oF-Pfade sowie Multipath-Maps und Partitionen.
- **iSCSI-Ziele:** vorhandene Node-Einträge; Portal mit DNS-Namen, IPv4 oder
  bracketed IPv6 (zum Beispiel [2001:db8::1]:3260) angeben. SendTargets
  Discover mit -o new legt nur neue Einträge an, ohne existierende Nodes
  zu überschreiben oder automatisch anzumelden. Danach den Ziel-Eintrag,
  das konfigurierte iSCSI-Interface (z. B. default) wählen und Verbindung
  bestätigen. Nur auf diesen Initiator zugewiesene LUNs verbinden.
- **iSCSI-Sitzungen:** aktive Sitzungen anzeigen und gezielt nach neuen
  LUNs suchen (Rescan). Kein Logout, Auswerfen, Map-Flush, Zoning,
  LUN-Erstellen/Löschen oder Formatieren in dieser Konsole.

Voraussetzungen sind ein passend eingerichteter Host, bei iSCSI open-iscsi
und bei DM-Multipath multipath-tools, laufende Dienste, HBA/iSCSI-Zugriff,
passende Multipath-Regeln, Initiator-ACL und gegebenenfalls CHAP. Diese
Pakete und deren Dienste werden bewusst nicht automatisch installiert oder
aktiviert (das kann auf einem laufenden SAN neue Maps erzeugen). CHAP,
automatischer Login nach Neustart, Multipath-Konfiguration, Target-ACL,
FC-Zoning und Storage-Array-Provisionierung bleiben der jeweiligen
System-/Storage-Verwaltung vorbehalten. Passwörter werden nicht abgefragt,
angezeigt oder auf der Befehlszeile übergeben.

**Schutz vor Verwechslung:** Erkannte FC-/iSCSI-/NVMe-oF-Geräte sowie NVMe-Namensräume mit unbekanntem Transport und Multipath-Maps
einschließlich ihrer zugrunde liegenden Pfade erscheinen nur im SAN-Dialog,
nicht als partitionierbare Basisdatenträger. LVM-Gruppen mit mindestens
einem erkannten SAN-PV werden ebenfalls aus der bearbeitbaren Ansicht
ausgenommen, einschließlich beteiligter lokaler PV-Platten. Vor Ausführung
der gewöhnlichen Datenträger-Befehlspläne wird die Topologie nochmals
geprüft; bei nicht lesbarer Topologie bzw. LVM-Abfrage mit erkanntem SAN
wird die Änderung gesperrt. Keine globale Sperre des Betriebssystems:
andere Programme und zeitgleiche Änderungen an der Storage-Topologie
sind nicht kontrollierbar. Ein Cluster-Dateisystem oder eine gemeinsame
LVM-Gruppe braucht weiterhin eigene Cluster-Koordination.

Kein Ersatz für die Array-Verwaltung (LUN-Provisionierung, Replikation,
Controller-HA usw.) oder herstellerspezifische SAN-Array-Provisionierung. Die Parser und
Befehlsbildung werden mit `common/disk/test_sancore.cpp` geprüft; die
echte Anmeldung und FC-Multipath-Failover müssen am Test-SAN geprüft werden.


### NVMe-oF (DE)

- Register **NVMe-oF-Pfade**: Subsystem/NQN, Controller, Transport,
  Adresse, State, sofern vorhanden ANA sowie native Kernel-Multipath-
  Einstellung und Host-NQN. Auf ausgewähltem Controller SMART/Health
  lesen. Unter **SAN-Geräte** Namespace-/Partitionsinventar.
- Fehlendes nvme-cli nach Debian-APT-Vorschau und Bestätigung installieren;
  Host-NQN und ggf. Paketdienständerungen am Host prüfen.
- Register **NVMe-oF-Ziele**: TCP oder RDMA, Discovery-IP (literal IPv4
  oder IPv6), Port (meist 4420), optional lokale Quell-IP eingeben.
  Discovery ohne persistente Controller oder Connect-All. Ausgewählten
  NVMe-Subsystem-Eintrag prüfen, Verbindung bestätigen. Discovery wird
  vor Verbindung erneut geprüft, nur freigegebene Namespace-LUNs verbinden.
  Zusätzliche Pfade einzeln anhand der zugehörigen Storage-Adresse bzw.
  Quell-IP verbinden. Keine automatische Persistenz oder Multipath-
  Umschaltung. FC-NVMe nur Inventar, kein FC-Zoning.
- Dieser Verbindungsassistent ist nur für isolierte, vertrauenswürdige
  Storage-Netze ohne erforderliche TLS/DH-CHAP-Konfiguration gedacht.
  Er lädt keine bestehende JSON-Konfiguration; unklare/erforderliche
  Transport-Sicherheit wird abgelehnt. Keine Authentifizierungsgeheimnisse,
  kein automatisches Connect-All, Disconnect oder Namespace-Provisioning.
- NVMe-oF und unbekannter NVMe-Transport werden aus normaler
  Partitions-/LVM-Verwaltung ausgeschlossen. Kernel-Transport wird über
  sysfs geprüft, bei nativen Multipath-Heads alle Controller; nachweislich
  PCIe-lokale NVMe bleiben bearbeitbar. Schutz gilt auch für beteiligte VG.
  Keine globale Sperre. Test am realen SAN/NVMe-oF-Target ausstehend.
- Im Admin Center unter Speicher → SAN / NVMe-oF Status und Namespace-
  Inventar auf ausgewähltem Server (read-only).

### NVMe-oF (EN)

In Disk Management / Computer Management, **SAN-Speicher / iSCSI / NVMe-oF**:
NVMe-oF paths show subsystem/NQN, controller, transport, address, state,
ANA if reported, kernel native multipath and host NQN; select a controller
to read SMART/health. SAN devices includes namespace/partition inventory.
Install nvme-cli from Debian sources after APT preview and confirmation.
In NVMe-oF targets choose TCP or RDMA, literal IPv4/IPv6 discovery address,
port (usually 4420), optional local source address. Discover without
persistent controller or connect-all; select and confirm exactly one I/O
subsystem; rediscovery verifies the entry before connection. Connect
additional paths individually. No automatic persistence, multipath
setting change, FC discovery/zoning, disconnect or namespace provisioning.
FC NVMe is inventory only. Intended for trusted isolated storage networks
without mandatory TLS/DH-CHAP; existing JSON config is not loaded, unclear
or required transport security is blocked. No secrets passed via GUI.
Kernel sysfs transport checked including all controllers for multipath
heads; fabric/unknown NVMe devices and participating LVM groups protected
from normal disk edits, confirmed PCIe local drives remain editable.
Not a global storage lock. Admin Center Storage → SAN / NVMe-oF provides
selected-server read-only inventory. Real SAN, ANA failover and GUI
acceptance outstanding.

## Abbildung auf Linux

| Windows 2000 | Hier |
|---|---|
| Basisdatenträger | Platte mit klassischer Partitionstabelle (MBR oder GPT) |
| Primäre Partition, erweiterte Partition, logisches Laufwerk | dieselben Begriffe bei MBR; bei GPT sind alle Partitionen primär |
| Freier Speicherplatz | Lücke innerhalb der erweiterten Partition |
| Nicht zugeordnet | Lücke außerhalb von Partitionen bzw. freier Bereich eines LVM-PV |
| Dynamischer Datenträger | Platte (oder Partition), die ein LVM-PV trägt |
| Einfacher / übergreifender Datenträger | lineares LV auf einem / mehreren PVs |
| Stripeset-, gespiegelter, RAID-5-Datenträger | LV mit `striped`, `raid1`, `raid5` |
| Fehlerfrei (System) | Dateisystem ist unter `/` eingehängt |

Die Volumes heißen nach ihrer Bezeichnung und dem Mountpunkt, etwa
"SYSTEM (/)"; Laufwerkbuchstaben gibt es nicht.

## Woher die Angaben kommen

`lsblk -J -b` (Platten, Größe, Wechselmedium, Mountpunkte),
`parted -m ... unit B print` (Partitionstabelle mit Start und Größe),
`blkid -p` (Dateisystem und Bezeichnung -- ohne udev zuverlässiger als die
entsprechenden lsblk-Spalten), `df -B1` (Belegung) sowie
`lvs`/`pvs --segments` im JSON-Format für LVM. Lücken unter 1 MB
(Ausrichtungsreste) werden nicht gezeigt. Geräte, auf die kein Zugriff
möglich ist, erscheinen wie im Original als "Nicht lesbar".

Die LVM-Auswertung prüft ein Unit-Test gegen Beispielausgaben aller fünf
Volumetypen (`common/disk/test_diskcore.cpp`), weil sich LVs ohne
Device-Mapper -- etwa in Containern -- nicht anlegen lassen.

## Abgleich mit dem Original

Spalten, Legende, Plattentypen und Zustände stammen wortgleich aus der
deutschen `dmdskres.dll` (Windows 2000 SP4; Texte 5002, 6002, 6005/6006,
53288/53289, 53355/53357, 53381-53389). `dmdlgs.dll` und `dmview.ocx`
enthalten keine verwertbaren Texte. Die Farben der Legende folgen dem
Original.

## Basisdatenträger ändern

Rechtsklick in der grafischen Ansicht, Menütexte wortgleich aus
`dmdskres.dll`:

| Stelle | Befehle |
|---|---|
| Plattenblock einer leeren Platte | Signatur schreiben (MBR oder GPT) |
| Nicht zugeordneter Bereich | Partition erstellen... |
| Freier Speicherplatz einer erweiterten Partition | Logisches Laufwerk erstellen..., Erweiterte Partition löschen... (wenn leer) |
| Partition bzw. logisches Laufwerk | Laufwerkbuchstaben und -pfad ändern..., Formatieren..., Partition als aktiv markieren (MBR), Partition erweitern..., Partition verkleinern..., Partition löschen... |
| überall | Festplatten neu einlesen |

Der **Assistent zum Erstellen von Partitionen** hat die Seiten des
Originals: Willkommen, Partitionstyp, Größe, Laufwerkpfad, Formatieren,
Fertigstellen. Nicht mögliche Typen sind gesperrt (bei GPT nur primär,
logische Laufwerke nur in einer erweiterten Partition, höchstens vier
primäre bei MBR).

**Laufwerkpfad** heißt hier Mountpunkt: Der Eintrag kommt per UUID in die
`/etc/fstab` (mit `nofail` und dem Kommentar "ice2k
Datenträgerverwaltung"), der Ordner wird angelegt und das Dateisystem
eingehängt. Laufwerkbuchstaben gibt es nicht.

**Formatieren** (und die Seite "Formatieren" der Assistenten) bietet
dieselben Dateisysteme wie gparted an: ext4, ext3, ext2, xfs, btrfs,
f2fs, jfs, nilfs2, reiserfs, FAT32, FAT16, exFAT, NTFS, hfs+, hfs, udf,
minix und linux-swap. Fehlt das Werkzeug, steht in der Auswahl
"(Paket … wird installiert)"; die Befehlsvorschau enthält dann vorab
`apt-get install` für das Paket (`f2fs-tools`, `exfatprogs`, `jfsutils`,
`nilfs-tools`, `reiserfsprogs`, `hfsprogs`, `udftools`, `xfsprogs`,
`btrfs-progs`, `dosfstools`, `ntfs-3g`). Beim Anlegen einer Partition
setzt `parted` den passenden Partitionstyp (82 für Swap, 07 für
NTFS/exFAT, 0c für FAT32 …). Ein neuer **linux-swap**-Bereich wird in
die fstab eingetragen und gleich aktiviert; ein Pfad ist dafür nicht
nötig. QuickFormat wirkt bei NTFS, bei den übrigen ist ohnehin schnell.
Bis auf nilfs2 (braucht mindestens 128 MB) sind alle mit Loop-Geräten
getestet.

### Sicherheit

- Jede Aktion wird als Liste von Befehlen geplant (`common/disk/diskops`)
  und **vor der Ausführung angezeigt**; ausgeführt wird erst nach "Ja".
  Dazu stehen die Warntexte des Originals ("Alle Daten auf ... werden
  verloren gehen", "WARNUNG: Alle Daten auf diesem Datenträger werden
  durch die Formatierung gelöscht").
- Die Systempartition (`/`) lässt sich weder löschen noch formatieren
  noch umhängen; eingehängte Partitionen müssen zuerst ausgehängt werden;
  LVM-PVs sind hier gesperrt.
- Eine Signatur lässt sich nur auf eine leere Platte ohne
  Partitionstabelle schreiben.
- Schlägt ein Schritt fehl, bricht die Ausführung ab und zeigt das
  vollständige Protokoll.

Die Prüfungen stecken im GUI-freien Kern, nicht in der Oberfläche, und
sind mit Image-Dateien als Loop-Geräte getestet: logisches Laufwerk
anlegen, formatieren, einhängen, aushängen, löschen; Signatur auf eine
leere Platte; Ablehnen bei eingehängter und bei Systempartition.

### Partition erweitern / verkleinern

Windows 2000 kann Basisdatenträger nicht in der Größe ändern; Menütexte
und Dialoge folgen deshalb späteren Windows-Versionen ("Gesamtgröße vor
dem Verkleinern in MB", "Zu verkleinernder Speicherplatz in MB" …).
Erweitert wird in den nicht zugeordneten Speicherplatz **direkt hinter**
der Partition, verkleinert wird am Ende; Verschieben (Platz davor nutzen)
gibt es bewusst nicht. Liegt ein logisches Laufwerk am Ende der
erweiterten Partition und folgt dahinter freier Platz, wächst die
erweiterte Partition mit. Typischer Fall: die VM-Platte wurde in Proxmox
vergrößert, die Systempartition soll den Platz bekommen.

| Dateisystem | Erweitern | Verkleinern |
|---|---|---|
| ext2/3/4 | auch eingehängt (online, `resize2fs`) | nur ausgehängt (`e2fsck`, `resize2fs`) |
| xfs | ja, ggf. vorübergehend eingehängt (`xfs_growfs`) | nicht möglich (xfs kann das nicht) |
| btrfs | ja, ggf. vorübergehend eingehängt | nur eingehängt (`btrfs filesystem resize`) |
| NTFS | nur ausgehängt (`ntfsresize`) | nur ausgehängt |
| f2fs | nur ausgehängt (`resize.f2fs`) | nein |
| linux-swap | ja (`mkswap` mit derselben UUID, fstab bleibt gültig; ein aktiver Bereich wird kurz abgeschaltet) | ja |
| LVM-PV | ja (`pvresize`) | nein |
| ohne erkanntes Dateisystem | ja (nur die Partition) | nein -- blkid könnte das Gerät auch nur nicht gelesen haben |

Ablauf beim Verkleinern: Dateisystem prüfen, Dateisystem auf die neue
Größe **minus 16 MB** verkleinern, Partition verkleinern
(`sfdisk -N`), danach das Dateisystem wieder bis ans Partitionsende
vergrößern -- so bleibt es auch dann innerhalb der Partition, wenn
`sfdisk` deren Ende beim Ausrichten etwas nach vorn legt. Die
Mindestgröße im Dialog stammt aus `resize2fs -P`, `ntfsresize -i` bzw.
`btrfs inspect-internal min-dev-size` (plus Reserve). Bei GPT wird die
Sicherungskopie der Tabelle vorher ans Plattenende gelegt
(`sfdisk --relocate gpt-bak-std`) -- nötig, wenn die Platte vergrößert
wurde. Der Kernel erfährt die neue Größe über `partx -u`; das klappt
auch bei eingehängten Partitionen (wie bei `growpart`).

Getestet mit Loop-Geräten (MBR und GPT, Daten per Prüfsumme
kontrolliert): ext4 erweitern und verkleinern (primär und logisch, mit
Mitwachsen der erweiterten Partition), NTFS erweitern und verkleinern,
xfs erweitern über vorübergehendes Einhängen, Swap erweitern mit
gleicher UUID, Ablehnen zu großer Werte und nicht unterstützter
Dateisysteme. In der Testumgebung (Container) **nicht** prüfbar waren
Online-Vergrößerung von ext4 und alle btrfs-Größenänderungen -- dem
Container fehlen dafür die Rechte; das sollte einmal auf einer echten VM
ausprobiert werden.

## Dynamische Datenträger (LVM)

| Stelle | Befehle (Texte aus `dmdskres.dll`) | Unterbau |
|---|---|---|
| Plattenblock einer leeren Basisfestplatte | In dynamische Festplatte umwandeln... | `pvcreate`, dann `vgcreate` bzw. `vgextend` |
| Plattenblock einer leeren dynamischen Festplatte | In eine Basisfestplatte zurückkonvertieren | `vgreduce` bzw. `vgremove`, dann `pvremove` |
| Nicht zugeordneter Bereich einer dynamischen Festplatte | Datenträger erstellen... | `lvcreate` |
| Datenträger (LV) | Laufwerkbuchstaben und -pfad ändern..., Formatieren..., Datenträger erweitern..., Datenträger löschen... | fstab/`mount`, `mkfs`, `lvextend -r`, `lvremove` |

Beim Umwandeln wählt man eine vorhandene oder neue Volumegruppe --
Windows 2000 hat eine einzige Datenträgergruppe je Rechner, LVM beliebig
viele.

Der **Assistent zum Erstellen von Datenträgern** hat die Seiten des
Originals: Willkommen, Typ des Datenträgers (mit den Beschreibungen des
Originals), Festplatten (zwei Listen mit "Hinzufügen >>", "<< Entfernen",
"<< Alle entfernen" und "Für jede ausgewählte Festplatte: ... MB"),
Laufwerkpfad, Formatieren, Fertigstellen. Hinzu kommt ein Feld für den
Namen, den LVM verlangt.

Die Größe wird wie im Original **je Festplatte** angegeben; daraus ergibt
sich die nutzbare Größe:

| Typ | Festplatten | nutzbar | `lvcreate` |
|---|---|---|---|
| Einfach | 1 | 1 × Größe | linear |
| Übergreifend | ≥ 2 | n × Größe | linear über alle |
| Stripeset | ≥ 2 | n × Größe | `-i n` |
| Gespiegelt | 2 | 1 × Größe | `--type raid1 -m 1` |
| RAID-5 | ≥ 3 | (n − 1) × Größe | `--type raid5 -i n−1` |

**Erweitern** geht wie im Original nur für einfache und übergreifende
Datenträger; `lvextend -r` vergrößert das Dateisystem gleich mit.
**Löschen** verweigert eingehängte und den Systemdatenträger.

Nur **leere** Basisfestplatten lassen sich umwandeln: Windows 2000
behält beim Umwandeln die Partitionen, LVM könnte das nur, indem es die
Daten verschiebt. Ebenso lassen sich nur leere dynamische Festplatten
zurückkonvertieren.

### Stand der Tests

Umwandeln und Zurückkonvertieren sind mit Loop-Geräten vollständig
getestet. Das Anlegen, Erweitern und Löschen von LVs braucht den
Device-Mapper des Kernels, der in der Testumgebung (Container) fehlt;
dort ist deshalb nur geprüft, dass die richtigen Befehle geplant, zur
Bestätigung angezeigt und bei einem Fehler sauber abgebrochen werden --
mit der vollständigen Meldung von LVM im Protokoll. Die Planung aller
fünf Typen sowie Erweitern, Löschen und Umwandeln sichert zusätzlich der
Unit-Test `common/disk/test_diskcore.cpp`. **Auf einem echten Server
sollten diese Befehle einmal mit Testplatten ausprobiert werden.**

### Spiegelungen und Reparatur

| Datenträger | Befehle (Texte aus `dmdskres.dll`) | Unterbau |
|---|---|---|
| Einfach | Spiegelung hinzufügen... | `lvconvert --type raid1 -m 1` |
| Gespiegelt | Spiegelung erneut synchronisieren... | `lvchange --syncaction repair` |
| Gespiegelt | Spiegelung aufteilen... | `lvconvert --splitmirrors 1 --name` |
| Gespiegelt | Spiegelung entfernen... | `lvconvert -m 0` (Kopie auf der gewählten Platte) |
| Gespiegelt, RAID-5 | Datenträger reparieren... | `lvconvert --repair` auf eine Ersatzplatte |
| RAID-5 | Parität erneut erzeugen | `lvchange --syncaction repair` |

Die Auswahldialoge folgen "Spiegelung zu ... hinzufügen" (Dialog 165)
und "RAID-5-Datenträger reparieren" (Dialog 383) samt Beschreibungen;
angeboten werden nur Platten derselben Volumegruppe, auf denen der
Datenträger noch nicht liegt und die genug Platz haben.

Der **Zustand** kommt aus `lvs` (`lv_health_status`, `sync_percent`) und
steht in Liste und Grafik: "Fehlerfrei", "Fehlerhafte Redundanz",
"Fehlgeschlagen" (Texte 6503-6505) sowie "Wird neu synchronisiert (…%)"
-- dafür hat das Original keinen eigenen Text.

Wie beim Anlegen gilt: Die Befehle sind geplant, unit-getestet und in
der Oberfläche bis zur Befehlsvorschau geprüft (die Anzeige mit
gespiegelten und RAID-5-Datenträgern über eingespielte `lvs`/`pvs`-
Ausgaben); ausgeführt werden können sie nur mit Device-Mapper.

Benötigt: `parted`, `fdisk` (`sfdisk`), `util-linux` (`partx`, `wipefs`) und `lvm2`.

## Eigenschaften

"Eigenschaften" steht im Kontextmenü von Platten und Datenträgern;
ein Doppelklick in der Liste oder in der Grafik öffnet sie ebenso.

- **Datenträger** (Plattenblock), Reiter "Allgemein" nach
  `dmdskres.dll`, Dialog 348: Laufwerk, Typ, Status, Kapazität,
  Verfügbarer Speicher, Gerätetyp, Hardwarehersteller, dazu Seriennummer
  und Partitionstabelle; unten "Datenträger auf diesem Laufwerk" mit
  eigenem "Eigenschaften"-Knopf.
- **Volume** (Partition oder LVM-Datenträger) mit den Reitern des
  Explorer-Dialogs, den Windows 2000 hier zeigt:
  - *Allgemein*: Bezeichnung (änderbar über `e2label`, `fatlabel`,
    `ntfslabel`, `btrfs filesystem label` bzw. `xfs_admin`), Typ,
    Dateisystem, Gerät, Pfad, Belegter und Freier Speicher samt
    Kreisdiagramm.
  - *Tools*: Fehlerüberprüfung "Jetzt prüfen..." -- eingehängt nur lesend
    (`fsck -n`, `xfs_repair -n`, `btrfs check --readonly`), ausgehängt auf
    Wunsch mit "Dateisystemfehler automatisch korrigieren". Das Ergebnis
    wird immer angezeigt. Defragmentierung entfällt mit Hinweis.
  - *Hardware*: die Platten, auf denen der Datenträger liegt -- bei
    dynamischen Datenträgern alle beteiligten.

  - *Schattenkopien* (ab Server 2003, `tools=srv03`): siehe
    [`common/shadow`](../common/shadow/README.md).

![Schattenkopien](../docs/diskmgmt/schattenkopien.png)

Der Explorer-Dialog stammt im Original aus `shell32.dll`, die nicht
vorliegt; dessen Beschriftungen sind nach dem bekannten Aufbau gesetzt.
Die Reiter Freigabe, Sicherheit und Kontingent gibt es nicht.

## Bauen

```sh
cd diskmgmt && make && ./diskmgmt
```

## Speicherreplikat / Storage Replica (2016+)

In der Datenträgerverwaltung (auch eingebettet in die Computerverwaltung) **Speicherreplikat** öffnen. DRBD-9-Assistent mit gemeinsamen Worker aus ice2k-cli, kein zusätzliches Programm. Nur lokal; Admin Center → Speicher → Speicherreplikat zeigt Remote-Status. [DE/EN, Voraussetzungen und Grenzen](../common/haops/DRBD.md).
