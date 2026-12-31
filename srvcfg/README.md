# srvcfg -- Konfiguration des Servers

Nachbau von "Windows 2000 Server konfigurieren" (Menüpunkt "Konfiguration
des Servers" in der Verwaltung).

## Aufbau

Wie im Original: oben das Kopfbanner, links die dunkelblaue
Navigationsleiste mit den aufklappbaren Gruppen, rechts die Inhaltsseite
mit Text und blauen Verweisen, unten rechts "Dialog beim Start anzeigen".

Die Punkte folgen dem Original: Startseite, Jetzt registrieren, Active
Directory, Dateiserver, Druckserver, Web-/Mediaserver (Webserver,
Medienserver), Netzwerk (DHCP, DNS, Remotezugriff, Routing),
Anwendungsserver (Komponentendienste, Terminaldienste, Datenbankserver,
E-Mail-Server) und Erweitert (Computerverwaltung, Sicherheitsrichtlinien).

## Was die Seiten tun

Jede Seite sagt zuerst, wie es um den Dienst auf diesem Server steht --
genau wie das Original ("Auf diesem Server ist DHCP installiert").
Ermittelt wird das aus `smb.conf` (Domänencontroller und Domäne), den
systemd-Units (Samba, BIND, Kea, CUPS, Apache/nginx, xrdp) und
`/etc/ice2k/rras.conf` (Routing und RAS).

Die Verweise starten die Programme dieses Projekts:

| Seite | Verweis startet |
|---|---|
| Active Directory | `dsadmin`, `dcpromo`, `secpol --domain` |
| Dateiserver | `compmgmt`, ab 2003 auch `dfs`, ab 2003 R2 `fsrm` |
| Druckserver | `printmgr` |
| Webserver | `inetmgr` |
| Datenbankserver, E-Mail-Server | `services` |
| DHCP | `dhcpmgr` |
| DNS | `dnsmgr` |
| Remotezugriff, Routing | `rras` |
| Terminaldienste | `termsvc`, `tsadmin`, `remoteapp` |
| Computerverwaltung | `compmgmt`, `services` |
| Sicherheitsrichtlinien | `secpol --local`, `--domain`, `--dc` |

Fehlt ein Programm im Suchpfad, sagt das eine Meldung mit dem Namen des
Programms, statt still nichts zu tun.

## Abweichungen vom Original

- **Jetzt registrieren** entfällt inhaltlich: ice2k baut auf freier
  Software auf. Der Punkt bleibt an seinem Platz und erklärt das.
- **Druckserver** verweist auf CUPS, **Webserver** auf Apache oder nginx,
  **Medienserver**, **Komponentendienste**, **Datenbankserver** und
  **E-Mail-Server** nennen die Linux-Gegenstücke. Eigene
  Verwaltungsprogramme gibt es dafür (noch) nicht, und die Seiten sagen
  das.
- Der Kopfbereich verwendet die Originalgrafik `BANNER.GIF` aus
  `srvwiz.dll`; der Schriftzug "Server konfigurieren" steht wie im
  Original bei 262/37 darüber (dort per Stylesheet in `TOP.HTM`).
  Die Symbole der Navigationsleiste (`MNU_*.GIF`) und der Verweise
  (`WIZ.GIF` für Assistenten, `MMC.GIF` für Konsolen) stammen ebenfalls
  von dort und liegen unter `res/srvwiz`. Die DLL selbst liegt nicht im
  Repository.
- Die Hintergrundgrafiken der einzelnen Seiten (`*_BG.GIF`, im Original
  als Wasserzeichen hinterlegt) sind noch nicht übernommen.

"Dialog beim Start anzeigen" merkt sich die Einstellung in
`~/.ice2k-srvcfg-off`; ausgewertet wird sie vom Autostart in ice2k (`programs/welcome/welcomewrap`):
Auf einem Server erscheint dieses Fenster nach der Anmeldung eines Administrators
anstelle von "Erste Schritte".

## Windows Server 2003: Serververwaltung

Steht der [Versionsschalter](../README.md#versionsschalter) auf 2003 oder
später, erscheint statt "Konfiguration des Servers" die **Serververwaltung**
(`manage03.h`), Layout und Texte nach Bildschirmfotos eines deutschen
Windows Server 2003 R2:

![Serververwaltung](../docs/srvcfg/screenshots/srv03-serververwaltung.png)
![Eingerichtete Funktionen](../docs/srvcfg/screenshots/srv03-serverfunktionen.png)

- **Funktion hinzufügen oder entfernen** öffnet den
  **Serverkonfigurations-Assistenten**: Vorbereitung, Liste der zwölf
  Serverfunktionen mit "Konfiguriert: Ja/Nein", Zusammenfassung. Er
  startet das passende Programm (`dcpromo`, `dnsmgr`, `dhcpmgr`, `rras`,
  `termsvc`, `exsetup`, `compmgmt`), wartet auf dessen Ende und prüft dann,
  ob die Funktion wirklich eingerichtet ist.
- Eingerichtete Funktionen stehen danach auf der Startseite, mit Verweisen
  auf ihre Verwaltungsprogramme.

![Serverkonfigurations-Assistent](../docs/srvcfg/screenshots/srv03-assistent.png)

Offen: Entfernen geht nur beim Domänencontroller; Druck- und
Anwendungsserver haben noch kein Programm; SharePoint, Streaming Media und
WINS sind nicht vorgesehen. Die Seite "Netzwerkverbindungen werden
ermittelt" des Originals fehlt. Symbole und die Beschreibungen der
Funktionen (außer "Domänencontroller") sind eigenes Material.

## Bauen

```sh
cd srvcfg && make && ./srvcfg
```

## Ab Windows Server 2008: Rollen und Features

Mit `tools=srv08` oder höher startet `srvcfg` den eigenständigen [Server-Manager](../servermgr/README.md), sofern `ice2k-servermgr` installiert ist. Die bisherigen Versionen und ihre Assistenten bleiben erhalten. Ab 2003 ist der neue Rollenkatalog über die Informationen zu Serverfunktionen erreichbar.
