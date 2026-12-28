# Admin Center

Server im Browser verwalten, im Aussehen des Windows Admin Center (seit 2018).
Darunter arbeitet [Cockpit](https://cockpit-project.org): Es liefert Webserver,
Anmeldung, Administratorzugriff und den Kanal zum Server. Die Oberfläche ist ein
eigenes Cockpit-Paket und ersetzt Cockpits Hülle; es entsteht kein weiterer
Dienst mit Root-Rechten.

## Einrichten

    apt install cockpit-ws cockpit-bridge cockpit-system
    make install
    ice2k-wac-setup on

Danach: `https://server:9090`. `ice2k-wac-setup off` bringt Cockpits eigene
Oberfläche zurück. Auf weiteren Servern genügen SSH und `cockpit-bridge`, für DNS, DHCP
und virtuelle Computer dazu `ice2k-cli`.

## Werkzeuge

| Werkzeug | Inhalt |
| --- | --- |
| Alle Verbindungen | mehrere Server; beim ersten Verbinden Fingerabdruck bestätigen, Anmeldung mit Kennwort oder SSH-Schlüssel |
| Übersicht | Eckdaten, Verlauf von CPU, Arbeitsspeicher, Netz, Datenträgern; Neu starten, Herunterfahren |
| Active Directory | Benutzer und Gruppen anlegen und löschen, Kennwort zurücksetzen, Mitgliedschaften, Konten aktivieren und deaktivieren (nur auf einem Domänencontroller) |
| DNS | Zonen und Einträge, BIND-Dateien und Active Directory (Paket `ice2k-cli`) |
| DHCP | Bereiche, Adressleases, Reservierungen von Kea (Paket `ice2k-cli`) |
| Virtuelle Computer | starten, herunterfahren, anhalten, speichern, Snapshots; QEMU/KVM und Proxmox (Paket `ice2k-cli`) |
| Dateien und Dateifreigabe | blättern, hoch- und herunterladen (bis 64 MB), umbenennen, löschen; Samba-Freigaben anlegen, ändern, beenden |
| Lokale Benutzer und Gruppen | anlegen (mit Samba-Konto), Kennwort, Gruppen, deaktivieren, löschen |
| Dienste | starten, beenden, Starttyp, letzte Meldungen |
| Ereignisse | systemd-Journal mit Ebene, Zeitraum, Suche und CSV-Export |
| Geplante Aufgaben | systemd-Timer: ausführen, deaktivieren |
| Installierte Apps, Updates | Pakete entfernen mit Vorschau, Updates suchen und installieren; läuft weiter, wenn der Browser geschlossen wird |
| Netzwerke, Prozesse, Speicher | ansehen, Task beenden |
| Terminal | Cockpits Terminal, auch für andere Server |

## Aufbau

- `ice2k-wac/core.js`: wertet Befehlsausgaben aus, ohne Oberfläche; Tests mit `make check`
- `ui.js`: Listen, Bereiche, Diagramme; `tools.js`: die Werkzeuge; `app.js`: Rahmen
- `remote.js`: andere Server. Seiten im Rahmen stammen immer von hier, nie vom
  anderen Server. Ein übernommener Server kann so keinen Code im Browser ausführen.

## Was noch fehlt

- RemoteApp; DNS: Weiterleitungen, sekundäre Zonen, Alterung; DHCP: Ausschlüsse
- Active Directory: Organisationseinheiten anlegen, Objekte verschieben, weitere
  Angaben zum Benutzer
- Virtuelle Computer: Einstellungen, neue Computer, Bildschirm
- Netzwerkadapter einstellen; Partitionen ändern
- Firewall, Zertifikate, Geräte, Leistungsmonitor des Originals
- Oberfläche auf Englisch; dunkle Darstellung
- Symbole und genaue Texte des Originals (Bildschirmfotos fehlen)
- Pakete nur mit APT (Debian, Ubuntu), nicht mit DNF

Geprüft mit Cockpit 314 und echter SSH-Verbindung unter Ubuntu 24.04. Ohne
systemd, deshalb liefen Dienste, Ereignisse, Aufgaben und der Paketdienst nur
gegen Nachbildungen von `systemctl`, `journalctl` und `systemd-run`.
