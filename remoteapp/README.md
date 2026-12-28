# remoteapp -- RemoteApp-Manager

Einzelne Programme dieses Servers per RDP bereitstellen, die sich auf dem
Client wie lokale Fenster verhalten. Die Arbeit machen
[weston-mirror](https://github.com/zwiebelchen/weston-mirror) (Zweig
`freerdp3-debian13`) und
[weston-rail-web](https://github.com/zwiebelchen/weston-rail-web); dieses
Programm richtet sie ein und verwaltet sie.

RemoteApp gibt es bei Windows erst seit Server 2008. Unter 2000 und 2003
heißt das Programm deshalb "RemoteApp-Manager (Zusatz)", ab `tools=srv08`
"TS RemoteApp-Manager". Aufbau und Texte sind eigene, weil die Dateien von
Server 2008 nicht vorlagen; die Symbole stammen aus `tsadmin.exe` und
`smlogcfg.dll`.

## Rollendienste

| Rollendienst | Unit | Port |
|---|---|---|
| RemoteApp-Sitzungshost | `weston-rail-broker` | 3389, wählbar |
| RemoteApp- und Desktopverbindung | `weston-rail-feed` | 443 |
| Web Access | `weston-rail-web` | 8081, nur auf `127.0.0.1`; veröffentlicht über Apache |

- **Installieren / Neue Version**: holt die Quellen von GitHub nach
  `/usr/local/src/ice2k`, installiert die Pakete und baut nach `/usr/local`
  (einige Minuten, die Ausgabe läuft im Fenster mit). Vorgesehen ist
  Debian 13; auf anderen Systemen bricht die Einrichtung ab, außer
  `ICE2K_RAIL_FORCE=1` ist gesetzt.
- **Port**: xrdp und der Sitzungshost wollen beide 3389. Ist der Port
  belegt, fragt das Programm und schlägt 3390 vor. Gespeichert wird er in
  `/etc/systemd/system/weston-rail-broker.service.d/zz-ice2k.conf`.

- **Web Access veröffentlichen**: legt in Apache eine eigene Website an
  (`ice2k-webaccess.conf`, HTTPS, wahlweise Umleitung von HTTP) und zeigt die
  Adresse. Das Zertifikat stellt die Zertifizierungsstelle dieses Servers aus,
  ein eigener Aussteller, oder Sie geben ein vorhandenes an. Ein eigener Name
  ist nötig, weil `weston-rail-web` feste Pfade ab `/` benutzt. Lehnt Apache
  die Konfiguration ab, wird der vorherige Stand wiederhergestellt.
  Ist der Name im DNS unbekannt und der Server selbst DNS-Server, legt das
  Programm den Eintrag auf Wunsch an: in der passenden Zone, sonst in einer
  neuen Zone nur für diesen Namen (Kern aus `dnsmgr`).

## Programme

Liste aus `/etc/weston-rail/apps.conf`; Kommentare und unbekannte Einträge
der Datei bleiben erhalten. Hinzufügen aus dem Startmenü oder als eigener
Befehl, Eigenschaften, Entfernen, RDP-Datei erstellen.

## Was fehlt

- Dialoge des Originals: RemoteApp-Manager und RemoteApp-Assistent aus Server
  2008 R2, in jeder Schalterstellung (auch unter 2000 als Zusatz)
- Debian-Pakete für weston-mirror und weston-rail-web -- bisher wird auf dem
  Server selbst gebaut
- Deinstallieren
- Zertifikate: weston-rail erzeugt ein selbstsigniertes. Die RDP-Dateien
  enthalten deshalb wie die Vorlage in `README-RAIL.md`
  `authentication level:i:0` (der Client prüft den Server nicht); mit
  eigenem Zertifikat gehört dort `2` hin
- Kennwörter für den Arbeitsbereich (`weston-rail-passwd`) und der Port von
  `weston-rail-feed`
- Freigabe einzelner Programme nur für bestimmte Gruppen

Geprüft: Bau und Aktualisierung des Sitzungshosts über die Oberfläche (unter
Ubuntu 24.04), Port, Programme, RDP-Datei, Veröffentlichen des Web Access mit
Apache 2.4 (Startseite, WebSocket, Zurückrollen), DNS-Eintrag im AD und in BIND. Programmsitzungen im Browser (Dia, XTerm, Chromium). Nicht geprüft: Installation des
Web Access über die Oberfläche, Debian 13, echtes systemd.

`make test` prüft den Kern (`railcore`) ohne Oberfläche.
