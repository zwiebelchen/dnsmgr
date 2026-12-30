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
   **RDP-Anmeldung (optional):** Ausgeschaltet darf sich jedes gültige Konto
   per RDP am Sitzungshost anmelden, auch ohne zugewiesene Programme; der
   RemoteApp-Manager weist darauf hin. Eingeschaltet (`rdp-groups` in
   `[access]`) brauchen alle, auch Administratoren, eine der Gruppen, wie bei
   Windows "Remotedesktopbenutzer". Abgelehnte Clients melden fehlende
   Berechtigungen. Web Access hat seine eigene Regel.
4. In den Programmeigenschaften den Anwendungsgruppenalias eintragen. Eine
   optionale zusätzliche Benutzergruppenliste schränkt die geerbte Regel
   weiter ein (UND). Kommas in einer Liste bedeuten ODER; `*` = alle
   authentifizierten Nicht-root-Konten; leer = niemand.
5. Mit verschiedenen Konten Anmeldung, Liste, Feed und direkten RAIL-Start prüfen.

Die bestehende PAM-Anmeldung bleibt erhalten. Der Broker prüft beim Web-Login
zuerst PAM (Kennwort und Kontostatus), danach die Web-Gruppen über NSS, damit
Winbind gegebenenfalls seinen Gruppentoken aktualisieren kann. Ein gültiges
Kennwort ersetzt keine Gruppenberechtigung. Tatsächlichen NSS-Anmeldenamen
verwenden, kein stilles Entfernen von Domänenpräfixen.

Bei gleichnamigen lokalen und AD-Konten beide Identitäten separat prüfen, z. B.
`getent passwd user` / `getent passwd 'DOMAIN\user'` und `id user` /
`id 'DOMAIN\user'`. Die UID, das Homeverzeichnis und die NSS-Gruppen können
verschieden sein; NSS kann bei Namenskollisionen auch AD-Gruppen für lokale
Konten melden. Die Regel prüft Gruppen-IDs, nicht die Kontenherkunft. Für
AD-only-Zugriff solche Kollisionen vermeiden und lokale Mitgliedschaften prüfen.
Bei Ablehnung `journalctl -u weston-rail-broker` auswerten. AD-Sicherheitsgruppe
und NSS mit `getent group GRUPPE`, `id 'DOMAIN\user'` und
`wbinfo -r 'DOMAIN\user'` prüfen. Fehlt die Mitgliedschaft dort weiterhin,
Winbind-Cache, Domänenverbindung und AD-Replikation prüfen.

Praxistest 28.12.2026: Beide Kontoarten konnten sich im Webportal anmelden und
Dia im jeweils eigenen Homeverzeichnis öffnen. Nach Entzug der Dia-Gruppe
blieb die Web-Anmeldung möglich, aber die Programmliste war leer. Nach Entzug
auch der Web-Access-Gruppe wurde die Anmeldung abgelehnt. Direkte unberechtigte
Programmstarts, tatsächliche Prozess-UIDs und Windows-Feed/RAIL-Integration
sind gesondert zu prüfen.

Der Windows-Feed verlangt jetzt HTTPS-Basic-Anmeldung beim Broker; die Web-Access-Zugangsliste gilt nur für
das Browserportal. Die Anwendungsrechte gelten für beide und für native RAIL-
Starts. Nicht zugewiesene Programme sind bei aktiver Anwendungsrichtlinie gesperrt,
es sei denn, sie haben eigene Rechte. Ohne Richtlinie bleibt die alte App-Freigabe
für authentifizierte Konten erhalten. Die Oberfläche prüft den Broker und die
aktive Web-Version, validiert die Datei und ersetzt sie atomar. In der aktiven
Anwendungsrichtlinie sind RAIL-Aliase statt ausführbarer Pfade erforderlich.
NSS-Cache und bereits laufende Sitzungen beachten. Kein OS-Sandboxing;
HTTPS und eigenes Netz/VPN verwenden.

Gegen Kennwortraten lehnt der Broker nach 5 falschen Kennwörtern je Benutzername
und Client-Adresse (30 je Adresse) weitere Versuche 5 Minuten lang ab. Das gilt
für Web Access, Feed und RDP ohne NLA; was NLA selbst abweist, zählt nicht mit
(dafür die Kontosperrungsrichtlinie der Domäne). Ein Neustart des Brokers hebt
die Sperre auf. Steht vor Web Access noch ein Proxy auf einem anderen Rechner,
braucht `weston-rail-web` dessen Adresse mit `--trusted-proxy`.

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

**RDP logon (optional):** when switched off, every valid account may log on to
the session host by RDP, even without assigned programs; the manager shows a
note. When switched on (`rdp-groups` in `[access]`), everybody including
administrators needs one of the groups, like "Remote Desktop Users" in Windows.
Refused clients report insufficient privileges. Web Access has its own rule.

The existing PAM login remains. For web login, the broker checks PAM
(password and account status) first, then the web groups through NSS, allowing
Winbind to refresh a stale group token. A valid password does not replace
group permission. Use the actual NSS login name; domain prefixes are no longer
silently removed.

For local and AD accounts sharing a short name, check both separately, e.g.
`getent passwd user` / `getent passwd 'DOMAIN\user'` and `id user` /
`id 'DOMAIN\user'`. UIDs, home directories and NSS groups may differ; NSS can
also report AD groups for a local account when names collide. Rules check group
IDs, not account origin. For AD-only access, avoid such collisions and verify
local memberships. If login is denied, inspect
`journalctl -u weston-rail-broker`. Check the AD security group and NSS using
`getent group GROUP`, `id 'DOMAIN\user'` and `wbinfo -r 'DOMAIN\user'`.
If the membership is still missing, investigate the Winbind cache, domain
connection and AD replication.

Field test on 28 December 2026: both account types logged into the web portal
and opened Dia in their respective home directories. Removing the Dia group left web login available but the program list empty;
removing the Web Access group as well prevented login. Direct unauthorised
launches, actual process UIDs and Windows feed/RAIL integration remain to be
verified separately.

The HTTPS workspace feed authenticates via HTTP Basic and PAM. The portal admission rule applies only to the browser;
application permissions apply to the feed, browser and native RAIL launches.
Unassigned apps are denied with application policy enabled unless they have a
separate rule. Legacy app configurations without policy retain their original
authenticated access. The manager validates the policy before publishing it.
With application policy active, use RAIL aliases, not raw executable paths.
Membership changes follow the NSS cache; existing sessions need separate logoff.
This is a publication ACL, not OS application sandboxing. Use trusted TLS and
private network/VPN.

After 5 wrong passwords per user name and client address (30 per address) the
broker refuses further attempts for 5 minutes. This covers Web Access, the feed
and RDP without NLA; attempts rejected by NLA itself are not counted (use the
domain account lockout policy). Restarting the broker clears the block. If a
proxy on another host is in front of Web Access, pass its address to
`weston-rail-web` with `--trusted-proxy`.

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

## RD-Gateway / RD Gateway (DE/EN)

Über **RD-Gateway...** oder `rdgateway` lässt sich ein echter MS-TSGU-Gateway
für Windows-RDP-Clients neben dem bisherigen Sitzungshost einrichten.
Siehe [rdgateway](../rdgateway/README.md). OIDC/Keycloak übernimmt die
Gateway-Anmeldung (inklusive MFA); der Zielhost prüft weiterhin PAM bzw. NLA.
Die direkte RDP-Datei-Funktion und das bestehende Web Access bleiben unverändert.

Open **RD-Gateway...** or run `rdgateway` for the separate MS-TSGU gateway.
It uses OIDC/MFA at the gateway and the existing authentication on the session
host, not a replacement for the existing RAIL broker or direct RDP path.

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
- Vollständige Integration mit Windows-Clients ist noch ungeprüft. Ein direkter
  unberechtigter RAIL-Start wurde mit `xfreerdp` geprüft und abgelehnt

Geprüft: Bau und Aktualisierung des Sitzungshosts über die Oberfläche (unter
Ubuntu 24.04), Port, Programme, RDP-Datei, Veröffentlichen des Web Access mit
Apache 2.4 (Startseite, WebSocket, Zurückrollen), DNS-Eintrag im AD und in BIND. Programmsitzungen im Browser (Dia, XTerm, Chromium). Web-Anmeldung und Dia-Start
mit AD- und lokalem Konto auf Debian 13 mit systemd in einer Praxisinstallation.
Nicht geprüft: Installation des Web Access über die Oberfläche auf Debian 13.

`make test` prüft den Kern (`railcore`) ohne Oberfläche.
