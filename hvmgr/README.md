# hvmgr -- Hyper-V-Manager

Nachbau von `virtmgmt.msc` aus Windows Server 2008. Die virtuellen Computer
laufen mit **QEMU/KVM** (über libvirt) oder auf einem **Proxmox**-Knoten.

Die Dateien des Originals lagen nicht vor. Aufbau und Texte sind
nachempfunden, die Symbole selbst gezeichnet.

## Funktionen

- **mehrere Server** nebeneinander im Baum, verbunden über SSH
  (`common/remote`); was auf dem Server läuft, erkennt das Programm selbst
- **Virtuelle Computer**: Phase, CPU-Auslastung, Arbeitsspeicher, Betriebszeit,
  verkleinertes Bild des Bildschirms; starten, ausschalten, herunterfahren,
  speichern, anhalten, zurücksetzen, umbenennen, löschen
- **Assistent für neue virtuelle Computer**, Einstellungen (Startreihenfolge,
  Speicher, Prozessoren, IDE- und SCSI-Controller, DVD, Diskette,
  Netzwerkkarten, Notizen, Integrationsdienste, automatischer Start)
- **Snapshots** als Baum: erstellen, anwenden, umbenennen, löschen; mit
  `tools=srv12r2` oder höher heißen sie Prüfpunkte
- **Manager für virtuelle Netzwerke** (ab 2012 "Switches"): extern, intern,
  privat, als Zusatz NAT und DHCP
- **Festplatten** anlegen (dynamisch, fest, differenzierend), komprimieren,
  erweitern, in VHD, VHDX, VMDK und raw umwandeln, überprüfen
- **Exportieren und importieren**
- **1. und 2. Generation** (UEFI, sicherer Start, TPM 2.0), dynamischer
  Arbeitsspeicher, COM-Anschlüsse, VLAN, automatische Stoppaktion;
  Netzwerkkarten lassen sich im Betrieb umstecken
- **Klonen** (Zusatz, im Original geht das nur über Export und Import): vollständige
  Kopie auf demselben Server, auch im laufenden Betrieb, bei QEMU/KVM und Proxmox
- **Verschieben** auf einen anderen Server: QEMU/KVM nach QEMU/KVM im laufenden
  Betrieb oder ausgeschaltet, QEMU/KVM nach Proxmox und zurück
- **Gemeinsame Festplatte**: dieselbe Platte an mehrere Computer, für Cluster (OCFS2); neu,
  vorhanden oder direkt eine LUN, bei QEMU/KVM (`<shareable/>`) und Proxmox (`serial=`,
  `backup=0`, `args: -global scsi-hd.share-rw=on`, sonst lehnt QEMU den zweiten Computer auf
  demselben Knoten ab). Löschen ist gesperrt, solange andere die Platte mitbenutzen
- **Replikation** auf einen zweiten Server, geplantes Failover
- mehrere Computer zugleich markieren und starten, ausschalten, löschen ...
- **Verbindung mit virtuellem Computer**: eigenes Fenster mit Bildschirm,
  Tastatur und Maus, Strg+Alt+Entf, DVD wechseln, Text eingeben, Vollbild
  (Strg+Alt+Untbr); über VNC oder SPICE, mit SPICE auch Ton

## Übersetzung der Begriffe

| Hyper-V | Hier |
|---|---|
| Netzwerkkarte | virtio-net (Windows braucht einen Treiber) |
| Ältere Netzwerkkarte | e1000 |
| SCSI-Controller | virtio-scsi |
| Virtuelle Festplatte (VHD) | qcow2, wegen der Snapshots |
| DHCP für virtuelle Computer | libvirts `dnsmasq`; läuft auf dem Server schon ein DHCP-Server, eine zweite Kea-Instanz nur an der Bridge (`ice2k-vmdhcp-<bridge>.service`) |
| Externes Netzwerk | vorhandene Bridge, sonst macvtap an der Netzwerkkarte |
| Gespeicherter Zustand | `virsh managedsave` |
| Integrationsdienste | qemu-guest-agent |
| Generation 2 | Maschine `q35` mit OVMF |
| Dynamischer Arbeitsspeicher, Stoppaktion | Dienst `ice2k-hvhost` auf dem Server (Balloon, `managedsave`); die Werte stehen in den Metadaten des Computers |
| Livemigration | `virsh migrate --live --copy-storage-all` |
| Klonen | aus: `qemu-img convert`; laufend: `virsh backup-begin` (alle Festplatten zum selben Zeitpunkt); bei Proxmox `/clone` mit `full=1` |
| Replikat | `ice2k-replica-<UUID>.timer`: kurzer externer Snapshot, `rsync`, zurückführen; bei Proxmox dessen eigene Replikation (nur ZFS) |

Der Name eines Computers steht als Titel (`<title>`) in der Beschreibung, denn
libvirt kann den eigentlichen Namen im Betrieb nicht ändern. Was andere
Programme (virt-manager) eingestellt haben, bleibt beim Ändern erhalten.

## Sicherheit

- Der Bildschirm (VNC, SPICE) lauscht nur auf `127.0.0.1` des Servers und hat ein
  zufälliges Kennwort je Computer. Von außen führt ein Tunnel durch SSH hin.
- Importieren Sie nur Computer aus vertrauenswürdiger Quelle: Die Beschreibung
  kann Geräte des Servers einbinden.

- Livemigration überträgt Arbeitsspeicher und Festplatten direkt und
  **unverschlüsselt** von Server zu Server. Nur in einem vertrauten Netz benutzen.
- Für Replikate meldet sich der Quellserver mit einem eigenen Schlüssel
  (`/etc/ice2k/replica/id_ed25519`) als root am Ziel an. Beim Entfernen der
  Replikation bleibt er in `authorized_keys` des Ziels stehen, weil ihn andere
  Computer noch brauchen können.

## Verschieben zwischen Servern

Beide Server müssen im Baum verbunden sein, einander aber nicht kennen. Auf der
Quelle gibt `qemu-nbd` die Festplatte nur lesend auf einem Unix-Socket frei; der
Socket läuft durch beide SSH-Verbindungen dieses Programms, und am Ziel schreibt
`qemu-img convert`. Leere Bereiche werden nicht übertragen. Der Computer wird
dafür heruntergefahren und startet am Ziel wieder. Erhalten bleiben Generation,
UEFI-Einträge, MAC-Adressen, VLAN, Arbeitsspeicher und Anschlüsse. Nicht
übernommen werden Snapshots, durchgereichte Geräte und zwischen QEMU/KVM und
Proxmox der Inhalt des TPM. Scheitert etwas, wird das Halbfertige am Ziel
gelöscht, und der Computer startet wieder auf der Quelle. Livemigration zwischen
QEMU/KVM und Proxmox gibt es nicht.

## Klonen

Die Kopie bekommt eine eigene Kennung (UUID, auch in den SMBIOS-Angaben), eigene
MAC-Adressen und ein eigenes Bildschirm-Kennwort. UEFI-Einträge und TPM werden
kopiert. Sie bleibt ausgeschaltet und startet nicht automatisch, auch wenn das
Original das tut.

Bei QEMU/KVM sind die Festplatten der Kopie immer qcow2 und unabhängig vom
Original. Läuft der Computer und hat er den qemu-guest-agent, werden die
Dateisysteme für den Augenblick des Kopierens angehalten. COM-Anschlüsse über
Socket oder TCP fehlen der Kopie, eine eingelegte Diskette wird ausgeworfen. Mit
`<shareable/>` eingebundene Festplatten benutzen beide gemeinsam.

Bei Proxmox läuft das Klonen losgelöst auf dem Server weiter. Die Kopie bleibt auf
demselben Knoten. Ein laufender Computer mit TPM muss vorher aus, das verlangt
Proxmox. Verknüpfte Klone gibt es nicht, weil Vorlagen nicht in der Liste stehen.

## Proxmox

Vorhanden: Liste (ganzer Cluster), Phasen, Snapshots, umbenennen, Notizen,
**Verschieben** auf einen anderen Knoten (Livemigration, auch mit lokalen
Festplatten) oder nur der Festplatten auf einen anderen Speicher. Alle Befehle
laufen über `pvesh`; weil das auch bei gescheiterten Aufgaben mit 0 endet, wird
der Status der Aufgabe abgefragt. Das Verschieben läuft losgelöst weiter, auch
wenn das Programm endet. Container (LXC) und Vorlagen erscheinen nicht.

**Einstellungen** und **Assistent** arbeiten mit den Schlüsseln der
Konfiguration (`scsi0`, `net0` ...). Geschrieben wird nur der Unterschied, mit
`digest`, damit gleichzeitige Änderungen auffallen. Die **Konsole** nutzt
`qm vncproxy` auf dem Knoten, auf dem der Computer liegt. Kopieren von und nach
Proxmox geht nur mit dem Knoten, mit dem man verbunden ist.

## Dateien

| Datei | Inhalt |
|---|---|
| `~/.config/ice2k/hvmgr-servers` | gemerkte Server, je Benutzer, ohne Kennwörter |
| `/etc/ice2k/hvmgr.conf` | Standardordner für Festplatten |
| `/etc/libvirt/qemu/` | Beschreibungen der virtuellen Computer |
| `/var/lib/libvirt/images/` | Festplatten (Vorgabe) |

## Was fehlt

- Texte und Symbole des Originals (`C:\Program Files\Hyper-V`)
- Livemigration zwischen QEMU/KVM und Proxmox
- Replikate von Festplatten, die nicht in Dateien liegen (QEMU/KVM)
- SPICE und Ton bei Proxmox, USB-Umleitung, Ton vom Mikrofon

## Tests

`make test` prüft den Kern. `./test_hvcore --libvirt` spielt als root alles an
einem wirklichen libvirt durch und räumt wieder auf. `make test_transfer` baut ein
Werkzeug, das Verschieben und Replikate von der Befehlszeile aus anstößt.

Geprüft mit libvirt 10.0 und QEMU 8.2, lokal und über SSH, nur in Emulation
(kein `/dev/kvm`). Livemigration, Verschieben und Replikate liefen mit einem
Linux-Gast zwischen zwei getrennten libvirt-Servern. Klonen lief aus, laufend und
angehalten, mit UEFI und TPM, samt Abbruch, aber ohne Betriebssystem im Gast. Proxmox: Liste und Anzeige
an einem echten Server, alles andere nur mit einer Attrappe, deren Verhalten dem
Quelltext von Proxmox folgt (mit echtem QEMU dahinter). Nicht geprüft: Windows
als Gast, echte Bridges, VLAN (libvirt ab 11.0), gemeinsamer Speicher,
Proxmox-Replikation, Debian 13.
