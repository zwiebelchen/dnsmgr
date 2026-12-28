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
