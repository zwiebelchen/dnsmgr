# Kommandozeilenprogramme

DNS, DHCP und virtuelle Computer ohne Oberfläche verwalten, Ausgabe als JSON.
Sie benutzen dieselben Kerne wie `dnsmgr`, `dhcpmgr` und `hvmgr` und stehen
hinter den Werkzeugen des [Admin Center](../wac/README.md). Alle laufen als root.

    ice2k-dns zones
    ice2k-dns records firma.example _tcp
    ice2k-dns add firma.example "" "srv5 IN A 192.168.1.15"
    ice2k-dhcp show
    ice2k-dhcp add-reservation 192.168.1.0/24 192.168.1.50 00:11:22:33:44:55 drucker
    ice2k-hv list
    ice2k-hv shutdown <ID>

Ohne Angaben zeigen sie alle Befehle. Fehler gehen nach stderr, Rückgabewert 1.
`ice2k-dhcp` liefert 3, wenn die Änderung gespeichert ist, der Dienst aber nicht
startet; Kea prüft jede Änderung vorher (`kea-dhcp4 -t`). Kommentare in
`kea-dhcp4.conf` gehen beim Speichern verloren, eine unlesbare Datei bleibt
unangetastet.

Bauen: `make` (braucht `libboost-json-dev`), Test: `make test`.

Gemeinsame Worker für SMB3 und DRBD (JSON, kein Shell-Zugriff) liegen unter /usr/lib/ice2k/haops. Native Dialoge werden ausschließlich von Computer- und Datenträgerverwaltung sowie Server-Manager geöffnet; WAC nutzt dieselben Worker, ohne FOX oder Tk auf Zielservern. Die Übergangspakete ice2k-smbmgr und ice2k-drbdmgr enthalten keine Programme mehr und können nach vollständigem Upgrade entfernt werden. Alte CTDB systemd-Mount-Guards bleiben über den Kompatibilitätspfad funktionsfähig.

Shared SMB and DRBD worker documentation: [SMB](../common/haops/SMB.md), [DRBD](../common/haops/DRBD.md). Upgrade CLI and existing frontends together. Transitional package names exist only for migration.

Container-Worker: dieselbe feste lokale JSON-Schnittstelle für Docker/Podman und verwaltete Compose-Projekte im Admin Center. Keine zusätzliche GUI; siehe [WAC](../wac/README.md). / Container worker: fixed local JSON protocol for Docker/Podman and managed Compose projects in Admin Center; no additional GUI.

JIT-Worker: feste Aufgaben mit sudoers-Zeitgrenze und lokaler Konto-Prüfung; Verwaltung in Admin Center. / Scoped time-limited local sudo tasks managed in Admin Center. See [WAC](../wac/README.md).

Migration-Worker: lesende SSH/rrsync-Quelle, privates Job-Staging und Dry-run-Vergleich; keine automatische Übernahme von Serveridentität. / Read-only SSH/rrsync source, private job staging and dry-run compare; no automatic server identity cutover. See [WAC](../wac/README.md).
