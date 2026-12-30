# Speicherreplikat (DRBD 9)

Datenträgerverwaltung > `Speicherreplikat...` (ab `tools=srv16`), auch in der
Computerverwaltung und im Server-Manager. Spiegelt ein logisches Volume laufend auf
einen zweiten Server; immer nur einer kann es verwenden. Kein Speicherreplikat-
Protokoll von Microsoft. Oberfläche: `console.cpp` (FOX), Arbeit:
`drbd_worker.py`/`drbd_core.py` aus `ice2k-cli`, auch auf einem anderen Computer.

## Voraussetzungen

- Kernelmodul DRBD 9.0.18 oder neuer. Der Debian-Kernel enthält 8.4; das Modul
  müssen Sie gesondert installieren (z.B. von LINBIT). Mit 8.4 zeigt das Programm
  nur an.
- Drei Server: zwei mit einem neuen, leeren, auf das Byte gleich großen LVM-Volume
  auf eigenen Festplatten, ein dritter als Zeuge (oder ebenfalls mit Volume).
  Kein gemeinsames SAN.
- Eigenes Netz für die Replikation, Anschluss nur zwischen den drei Servern offen.
- `drbd.service` beendet und deaktiviert.

## Ablauf

1. Auf jedem Server `Replikat erstellen...` mit denselben Angaben. Schreibt nur
   `/etc/drbd.d/NAME.res`, nach Prüfung durch `drbdadm`: Protokoll C, höchstens ein
   Primärer, Quorum mit Mehrheit, E/A-Fehler bei Verlust des Quorums.
2. `Metadaten anlegen...` auf den Servern mit Volume. Volumes mit vorhandenen
   Daten, eingehängte und benutzte lehnt das Programm ab.
3. `Starten...` auf allen drei Servern.
4. Erste Synchronisierung von Hand nach der
   [Anleitung von LINBIT](https://linbit.com/drbd-user-guide/drbd-guide-9_0-en/).
   Das Programm entscheidet nie, welche Kopie die richtige ist, auch nicht bei
   einem Split-Brain.
5. `Beenden...` auf allen Servern, dann `In den Failovercluster aufnehmen...`. Der
   Cluster braucht dieselben drei Knoten, Quorum und getestetes Fencing. Die
   Ressource (`ocf:linbit:drbd`, höchstens ein Primärer) ist zunächst deaktiviert;
   Dateisystem, Dienst, Adresse und Reihenfolge richten Sie selbst ein.

## Tests

Konfiguration, Prüfungen und Status sind mit nachgebildeten Antworten getestet.
Vor dem Einsatz mit drei Servern prüfen: erste Synchronisierung, Netzausfall,
Knotenausfall mit Fencing, keine zwei Primären, Daten danach unverändert.

## English

Storage Replica in Disk Management (from Server 2016) mirrors an LVM volume to a
second server with DRBD 9, single primary only, plus a diskless witness. It needs
the DRBD 9.0.18+ kernel module, which Debian does not ship. The program writes the
configuration, creates metadata on empty volumes and starts replicas; you trigger
the initial synchronization and resolve split brain yourself. A disabled
Pacemaker resource can be added. Not yet tested on real servers.
