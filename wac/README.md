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
Oberfläche zurück. Auf weiteren Servern genügen SSH und `cockpit-bridge`; dieses
Paket hier brauchen sie nicht.

## Werkzeuge

| Werkzeug | Inhalt |
| --- | --- |
| Alle Verbindungen | mehrere Server; beim ersten Verbinden Fingerabdruck bestätigen, Anmeldung mit Kennwort oder SSH-Schlüssel |
| Übersicht | Eckdaten, Verlauf von CPU, Arbeitsspeicher, Netz, Datenträgern; Neu starten, Herunterfahren |
| Active Directory | Benutzer, Computer, Gruppen suchen; Konten aktivieren und deaktivieren (nur auf einem Domänencontroller) |
| Dateien und Dateifreigabe | blättern, hoch- und herunterladen (bis 64 MB), umbenennen, löschen; Samba-Freigaben ansehen |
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

- DNS, DHCP, RemoteApp und virtuelle Computer als Werkzeuge (über die
  oberflächenfreien Kerne `*core.cpp`)
- Active Directory: anlegen, Gruppenmitgliedschaft, Kennwort zurücksetzen
- Dateifreigaben anlegen; Netzwerkadapter einstellen; Partitionen ändern
- Firewall, Zertifikate, Geräte, Leistungsmonitor des Originals
- Oberfläche auf Englisch; dunkle Darstellung
- Symbole und genaue Texte des Originals (Bildschirmfotos fehlen)
- Pakete nur mit APT (Debian, Ubuntu), nicht mit DNF

Geprüft mit Cockpit 314 und echter SSH-Verbindung unter Ubuntu 24.04. Ohne
systemd, deshalb liefen Dienste, Ereignisse, Aufgaben und der Paketdienst nur
gegen Nachbildungen von `systemctl`, `journalctl` und `systemd-run`.
