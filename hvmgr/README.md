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
- **Verbindung mit virtuellem Computer**: eigenes Fenster mit Bildschirm,
  Tastatur und Maus, Strg+Alt+Entf, DVD wechseln, Text eingeben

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

Der Name eines Computers steht als Titel (`<title>`) in der Beschreibung, denn
libvirt kann den eigentlichen Namen im Betrieb nicht ändern. Was andere
Programme (virt-manager) eingestellt haben, bleibt beim Ändern erhalten.

## Sicherheit

- Der Bildschirm (VNC) lauscht nur auf `127.0.0.1` des Servers und hat ein
  zufälliges Kennwort je Computer. Von außen führt ein Tunnel durch SSH hin.
- Importieren Sie nur Computer aus vertrauenswürdiger Quelle: Die Beschreibung
  kann Geräte des Servers einbinden.

## Proxmox

Vorhanden: Liste (ganzer Cluster), Phasen, Snapshots, umbenennen, Notizen,
**Verschieben** auf einen anderen Knoten (Livemigration, auch mit lokalen
Festplatten) oder nur der Festplatten auf einen anderen Speicher. Alle Befehle
laufen über `pvesh`; weil das auch bei gescheiterten Aufgaben mit 0 endet, wird
der Status der Aufgabe abgefragt. Das Verschieben läuft losgelöst weiter, auch
wenn das Programm endet. Einstellungen, neue Computer und das
Verbindungsfenster gibt es dort noch nicht. Container (LXC) und Vorlagen
erscheinen nicht.

## Dateien

| Datei | Inhalt |
|---|---|
| `/etc/ice2k/hvmgr.conf` | Standardordner für Festplatten |
| `/etc/libvirt/qemu/` | Beschreibungen der virtuellen Computer |
| `/var/lib/libvirt/images/` | Festplatten (Vorgabe) |

## Was fehlt

- Texte und Symbole des Originals (`C:\Program Files\Hyper-V`)
- Proxmox: Einstellungen, Assistent, Konsole
- Computer der 2. Generation (UEFI, Secure Boot), dynamischer Arbeitsspeicher,
  COM-Anschlüsse, automatische Stoppaktion, VLAN
- Netzwerkkarte im Betrieb umstecken, mehrere Computer zugleich auswählen
- Livemigration zwischen libvirt-Servern, Replikat
- Verbindungsfenster: Vollbild, SPICE, Ton

## Tests

`make test` prüft den Kern. `./test_hvcore --libvirt` spielt als root alles an
einem wirklichen libvirt durch und räumt wieder auf.

Geprüft mit libvirt 10.0 und QEMU 8.2, lokal und über SSH, nur in Emulation
(kein `/dev/kvm`). Proxmox: Liste und Anzeige an einem echten Server,
Verschieben und Neustarten nur mit einer Attrappe, deren Verhalten dem Quelltext
von Proxmox folgt. Nicht geprüft: Windows als Gast, echte Bridges, Debian 13.
