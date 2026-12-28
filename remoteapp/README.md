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

## Gruppen und Rechte (DE)

1. Vor dem Aktivieren der Rechte den Sitzungshost samt Feed und **Web Access** über
   **Neue Version...** aktualisieren. Alte RemoteApp-Sitzungen abmelden.
2. In AD Sicherheitsgruppen anlegen, z. B. `RemoteApp-Web`, `RemoteApp-Office`
   und `RemoteApp-Finanzen`. Mit `getent group GRUPPE` und `id BENUTZER`
   auf dem Sitzungshost prüfen. Lokale Gruppen sowie per Winbind/SSSD sichtbare
   AD-Gruppen werden durch NSS aufgelöst.
3. **Gruppen und Rechte...**: Web-Access-Beschränkung aktivieren und die
   zugelassenen Benutzergruppen eintragen; Anwendungsrechte aktivieren.
   Anwendungsgruppen zeilenweise als `office=RemoteApp-Office`,
   `finanzen=RemoteApp-Finanzen` definieren.
4. In den Programmeigenschaften den Anwendungsgruppenalias eintragen. Eine
   optionale zusätzliche Benutzergruppenliste schränkt die geerbte Regel
   weiter ein (UND). Kommas in einer Liste bedeuten ODER; `*` = alle
   authentifizierten Nicht-root-Konten; leer = niemand.
5. Mit verschiedenen Konten Anmeldung, Liste, Feed und direkten RAIL-Start prüfen.

Bestehende Anmeldung über PAM bleibt unverändert. Tatsächlichen NSS-Anmeldenamen
verwenden, kein stilles Entfernen von Domänenpräfixen. Der Windows-Feed verlangt
jetzt HTTPS-Basic-Anmeldung beim Broker; die Web-Access-Zugangsliste gilt nur für
das Browserportal. Die Anwendungsrechte gelten für beide und für native RAIL-
Starts. Nicht zugewiesene Programme sind bei aktiver Anwendungsrichtlinie gesperrt,
es sei denn, sie haben eigene Rechte. Ohne Richtlinie bleibt die alte App-Freigabe
für authentifizierte Konten erhalten. Die Oberfläche prüft den Broker und die
aktive Web-Version, validiert die Datei und ersetzt sie atomar. In der aktiven
Anwendungsrichtlinie sind RAIL-Aliase statt ausführbarer Pfade erforderlich.
NSS-Cache und bereits laufende Sitzungen beachten. Kein OS-Sandboxing oder
Schutz gegen Kennwortraten; HTTPS und eigenes Netz/VPN verwenden.

## Groups and permissions (EN)

Update the session host (including the feed) and Web Access first; log off any
old RemoteApp sessions. Create AD security groups and verify their membership
with `getent group GROUP` and `id USER` on the session host. Local Linux groups
also work; AD groups must be visible to NSS through Winbind/SSSD.

Open **Gruppen und Rechte...** (Groups and permissions). Enable the Web Access
restriction and specify the permitted NSS groups. Enable application permissions
and define one logical application group per line, e.g.
`office=RemoteApp-Office` and `finance=RemoteApp-Finance`. Assign the group alias
in the program properties. The optional additional group restriction is an
intersection (AND); comma-separated group names within one rule are OR.
`*` permits all authenticated non-root accounts; an empty list denies access.

The existing PAM login remains. Use the actual NSS login name; domain prefixes
are no longer silently removed. The HTTPS workspace feed authenticates via
HTTP Basic and PAM. The portal admission rule applies only to the browser;
application permissions apply to the feed, browser and native RAIL launches.
Unassigned apps are denied with application policy enabled unless they have a
separate rule. Legacy app configurations without policy retain their original
authenticated access. The manager validates the policy before publishing it.
With application policy active, use RAIL aliases, not raw executable paths.
Membership changes follow the NSS cache; existing sessions need separate logoff.
This is a publication ACL, not OS application sandboxing. Use trusted TLS and
private network/VPN; password-guessing throttling is not implemented.

Configuration example (same file for all services):

```ini
[access]
web-groups=RemoteApp-Web
app-policy=required

[app-group]
name=office
allowed-groups=RemoteApp-Office

[app]
name=writer
title=Writer
command=/usr/bin/libreoffice --writer
group=office
client-arguments=false
```

Check manually with `sudo weston-rail-access --validate /etc/weston-rail/apps.conf`.
See [Weston RAIL access policy](https://github.com/zwiebelchen/weston-mirror/blob/freerdp3-debian13/README-RAIL.md)
for more details.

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
- Bremse gegen Kennwortraten und vollständiger Integrationstest der neuen Gruppenrechte mit AD und Windows-Clients

Geprüft: Bau und Aktualisierung des Sitzungshosts über die Oberfläche (unter
Ubuntu 24.04), Port, Programme, RDP-Datei, Veröffentlichen des Web Access mit
Apache 2.4 (Startseite, WebSocket, Zurückrollen), DNS-Eintrag im AD und in BIND. Programmsitzungen im Browser (Dia, XTerm, Chromium). Nicht geprüft: Installation des
Web Access über die Oberfläche, Debian 13, echtes systemd.

`make test` prüft den Kern (`railcore`) ohne Oberfläche.
