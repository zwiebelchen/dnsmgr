# RD-Gateway (MS-TSGU) — DE / EN

## Deutsch

Separater RemoteApp-Rollendienst mit [rdpgw v3.2.1](https://github.com/bolkedebruin/rdpgw/releases/tag/v3.2.1).
Native Windows-RDP-Clients tunneln über HTTPS zum internen RDP-/RAIL-Host.
OIDC (z. B. Keycloak) übernimmt die Gateway-Anmeldung, einschließlich dessen
MFA. Der RDP-Host bleibt für PAM/NLA, Konten und App-ACL verantwortlich.
Dies ist kein Windows-Domänenlogin mit MFA und kein Ersatz für die bestehende
Web-Access-Veröffentlichung.

1. `ice2k-rdgateway` installieren bzw. `make install`; Docker samt Compose V2
   separat bereitstellen (`docker compose version`). Docker-Berechtigung ist
   privilegiert; Console als berechtigter, nicht-root Deployment-Benutzer starten.
2. Eigenen DNS-Namen und vertrauenswürdiges TLS-Zertifikat (PEM inkl. Kette)
   samt unverschlüsseltem Schlüssel vorbereiten. Alle Sitzungshosts brauchen
   ebenfalls ein vom Client akzeptiertes Zertifikat mit passendem DNS-Namen.
3. Im Keycloak-Realm einen vertraulichen OIDC-Client mit Standard Flow,
   exakt `https://gateway.example.org/callback` (ggf. Port), den Scopes
   openid/profile/email einrichten. Direkten Password Grant deaktivieren.
   Den Zugang zu diesem Client auf die berechtigten Benutzer beschränken
   (z. B. dedizierter Realm/geeignete Client-Authentifizierungsrichtlinie).
   Browser-Flow mit TOTP/WebAuthn verpflichtend machen; mit einem nicht
   berechtigten Benutzer ausdrücklich negativ testen.
4. Über RemoteApp → RD-Gateway oder `rdgateway --lang de` Hostliste
   (FQDN:Port, z. B. RAIL auf 3390), HTTPS-Port, Bind-IP, Issuer, Client und
   Secret, Zertifikat/Schlüssel angeben. Optional einen fest vorgegebenen
   RemoteApp-Alias eintragen (auf allen ausgewählten Hosts identisch).
   Standard-Bind-IP 127.0.0.1 für lokale Tests; für externe Clients die
   gewünschte lokale Adresse wählen. Private CA des IdP zuerst in der
   Container-Vertrauenskette bereitstellen; aktuell erwartet das Image
   einen öffentlich vertrauenswürdigen IdP.
5. Konfiguration in einen **neuen** Ordner erzeugen. Das Verzeichnis und seine
   Dateien sind privat (0700/0600), enthalten Geheimnisse im Klartext und
   müssen entsprechend gesichert werden. `Starten` zieht das auf v3.2.1
   festgelegte Image und startet Compose nach Bestätigung. Docker veröffentlicht
   ausschließlich den angegebenen TCP-Port. Bestehende Apache-/RAIL-Ports,
   DNS und Firewall werden nicht verändert. Separater Listener/IP/Port
   erforderlich; kein beliebiger HTTP-Reverse-Proxy.
6. In Windows im Browser `https://gateway.example.org/` öffnen,
   anmelden, Ziel auswählen und heruntergeladene RDP-Datei direkt in mstsc
   starten. Token ist fünf Minuten gültig und an die Client-IP und Zieladresse
   gebunden; Datei wie Zugangsdaten behandeln. Erneut herunterladen, wenn
   abgelaufen. RDP-Host-Authentifizierung bleibt getrennt.

Die Zielserverliste ist für alle an diesem OIDC-Client berechtigten Benutzer
gleich. Keine freie Zieleingabe, kein NTLM, keine Smartcard, keine
Geräteumleitung, keine RDP-Parameter-Overrides. Falsche Host-Zertifikate
werden mit authentication level:i:1 abgelehnt. Zielhost-ACL/NLA weiterhin
erforderlich. Firewall muss direkte RDP-Zugriffe von außen sperren und
Gateway-Egress auf die ausgewählten Hosts/Ports und IdP begrenzen; Docker
Firewall-Regeln separat kontrollieren. Für Internetbetrieb /metrics
über kompatiblen Reverse-Proxy sperren (siehe Upstream-Doku); ein
HTTP-Proxy muss RDG-Methoden/WebSocket und lange Verbindungen unterstützen.

Status/Protokoll/Stop über die Konsole (oder `docker compose` im Ordner).
Stoppen kann laufende Sitzungen trennen. Neue Konfigurationen in einem
neuen Ordner erzeugen und vorher alte Instanz stoppen; keine stillen Änderungen
an laufenden Gateways. Secret/Schlüssel beim erneuten Export neu erzeugt;
alte RDP-Tokens gelten nicht für die neue Instanz.

## English

Install `ice2k-rdgateway` and provide Docker with Compose V2 independently.
Run the console as a non-root deployment owner allowed to invoke Docker.
Use a dedicated DNS name and trusted PEM certificate/full chain and private
key; all internal session hosts also need trusted certificates matching their
DNS names. Configure a confidential OIDC client in Keycloak, authorization
code flow, exact https callback (/callback), scopes openid/profile/email,
restrict admission to authorised users and require MFA in its browser flow.
Disable direct password grants; independently verify negative access tests.
Run `rdgateway --lang en` or open it from RemoteApp. Enter the deliberate
IPv4 binding, HTTPS port, approved session host DNS:port list, IdP credentials,
and certificates. Optionally select a single published RemoteApp alias shared
by all hosts. Loopback is the default binding; select a reachable address
explicitly. The container needs a trusted IdP certificate (private CA requires
separate container trust configuration).

Create a new private deployment directory, review the callback URI and
start/stop explicitly. The tagged upstream image is started through Compose;
no host DNS, Apache, PAM, RAIL or firewall configuration is altered. Treat
the directory as secrets; never commit it. The browser portal at the gateway
selects a host from the fixed allowlist and issues a five-minute, IP- and
target-bound RDP token for native mstsc. Do not share RDP files. Download
a fresh file when expired. The client must also authenticate to the RDP host
and verify its certificate. No arbitrary destination, NTLM, smartcard, device
redirection or RDP query overrides; all admitted users share the host list,
and backend application and OS ACLs remain required.

Restrict inbound access and direct RDP at the firewall; limit gateway egress
to admitted hosts/ports and the IdP, including Docker forwarding rules.
Block /metrics for Internet deployments using an RDG-compatible reverse proxy.
Use a separate IP or port to avoid collisions. Review status and logs in the
manager. Stop may interrupt active sessions. For changes, stop the old
deployment and create a fresh directory; new keys invalidate old tokens.

## Tests / limitations

`make test` exercises validation, TLS key/certificate checks, safe RDP
template, strict destination allowlist and private, non-overwriting export.
Native Windows mstsc, RemoteApp, Docker deployment, IdP MFA and failed
authentication cases need a live lab test. No production service is started
by the package. Farm mode is described below. This is a functional routing alternative,
not an implementation of the Microsoft Connection Broker redirection protocol. Upstream documentation:
[configuration](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/configuration.md),
[OIDC](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/openid-authentication.md),
[security](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/security-model.md),
[reverse proxy](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/reverse-proxy.md).

## Connection Broker / Farm (DE)

Der Broker verteilt neue Benutzer nach der Anzahl persistenter Reservierungen
auf erreichbare Hosts (TCP-Probe), und schickt denselben OIDC-Benutzer später
immer wieder zum gleichen Host. Der lokale Weston-RAIL-Broker übernimmt
dort die echte Wiederverbindung mit der bestehenden Benutzer-Sitzung.
Die Datenbank speichert den Hash aus OIDC-Issuer und Subject, einen rein
informativen Anzeigenamen, Ziel und Zeitpunkte; keine AD-Kennwörter oder
OIDC-Tokens. Ein einzelnes Gateway/Broker-Paar ist eine Farm, kein HA-Cluster.

1. Bei der Erzeugung eines **neuen** Gateway-Ordners die Option Farm /
   Connection Broker aktivieren. Dann ist nur die signierte Zielauswahl
   erlaubt. Private Schlüssel für Host- und Gateway-Tokens bleiben im Ordner.
   Gateway wie oben starten. Das Docker-Bundle setzt einen rootful Docker-Daemon
   mit dem unprivilegierten Benutzer im Container voraus (rootless UID-Mapping
   und private Bind-Mount-ACL sind separat zu prüfen).
2. In Keycloak einen **zweiten** vertraulichen Client (z. B. rd-broker) mit
   exakt `https://gateway.example.org:8443/callback` anlegen; Standard Flow,
   PKCE S256, openid/profile und verpflichtende MFA. Beide Clients müssen
   dieselbe berechtigte Nutzerpopulation haben. Auch bestehende SSO-Sitzungen
   und MFA-Ausnahmen negativ testen. Der Broker validiert den ID-Token mit
   Authlib; der Gateway authentifiziert sich unabhängig über OIDC.
3. In der Konsole **Connection Broker...** öffnen, IP, Port (z. B. 8443)
   und die zweite Client-ID/Secret eingeben. Die Broker-Konfiguration erzeugen,
   anschließend starten (systemd-Benutzerdienst, Gunicorn über TLS).
   Das vorhandene Gateway-Zertifikat wird verwendet, derselbe DNS-Name,
   anderer Port. Benutzer öffnen jetzt die Broker-URL und klicken
   Verbinden; rdpgw erhält einen signierten, auf genau einen Zielhost
   beschränkten Link, prüft zusätzlich seine eigene OIDC-Anmeldung und liefert
   die native RDP-Datei. Der Link gilt fünf Minuten und ist kein Login-Token;
   er ist nicht an den Portal-Subject gebunden, daher kein per-user Gateway-RAP.
   Der Zielhost kontrolliert die separate RDP-Anmeldung und App-Berechtigungen.
4. Über Reservierungen / Hoststatus die Zuordnung anzeigen. Wartungsmodus
   nimmt einen Host aus neuen Zuweisungen heraus; bestehende bleiben.
   Ist ein früher zugewiesener Host nicht erreichbar, wird kein anderer
   Host stillschweigend gewählt. Erst nach echter Abmeldung auf dem Host
   die Reservierung explizit freigeben. Direkte RDP-Zugriffe außerhalb des
   Brokers und bestehende Sitzungen vor Einrichtung können nicht automatisch
   zugeordnet werden. Kein Live-Session-Transfer, keine Microsoft
   Client-Redirection und kein automatisches Farm-HA.
5. Für echte Sitzungsinventare (RAIL-Sitzungen / SSH) auf allen RAIL-Hosts
   ein dediziertes SSH-Konto und öffentlichen Schlüssel sowie geprüfte
   known_hosts des Deployment-Benutzers vorbereiten. Nur
   `sudo -n /usr/local/bin/weston-rail-sessions --json` freigeben
   (genauer Pfad auf dem Host prüfen). Beispiel-Sudoers-Regel über
   `visudo -f /etc/sudoers.d/railmon`:
   `railmon ALL=(root) NOPASSWD: /usr/local/bin/weston-rail-sessions --json`.
   Kein allgemeines sudo, kein Logoff-Recht. Weitere Härtung: SSH-Key über
   forced command auf exakt diesen Befehl einschränken und Forwarding
   verbieten. Inventory-Abfrage ist read-only, zeigt die echten verbundenen/
   getrennten RAIL-Sitzungen; nicht erreichbare oder nicht parsebare Hosts
   sind "unavailable", nicht "leer". Der Anzeigename in der Reservierung
   ist kein verifizierter NSS-Kontoname; administrativ abgleichen.
   XRDP/Windows-Sitzungsinventar ist nicht integriert.
6. Optional dauerhaften Benutzer-Dienst aktivieren:
   `systemctl --user daemon-reload`, dann
   `systemctl --user enable --now "$(systemd-escape --path --template=ice2k-rdbroker@.service /absoluter/deployment/pfad)"`.
   Für Start vor Anmeldung ggf. bewusst Linger des Deployment-Kontos aktivieren.
   SQLite-Datei und Konfiguration geschützt sichern. Neuaufbau erzeugt eine
   neue Farm/Schlüssel; kein automatischer Import oder Replikation.

CLI: `rdgateway-broker configure ORDNER --bind IP --port 8443 --client rd-broker`
fragt das Secret verdeckt ab. `rdgateway-broker list ORDNER`,
`drain ORDNER --target host.firma.example:3390`,
`resume ORDNER --target ...`, `release ORDNER --identity HASH --confirmed-logged-off`,
`sessions ORDNER --ssh-user railmon --ssh-key PFAD` sind dieselben Operationen.
`rdgateway-broker serve ORDNER` startet Gunicorn im Vordergrund.

## Connection Broker / farm (EN)

Choose farm mode when creating a **new** gateway deployment; it enables signed
host selection. Configure a separate confidential OIDC client for the broker
in the same Keycloak realm, exact redirect URI
`https://gateway.example.org:8443/callback`, standard flow, PKCE S256 and
openid/profile; enforce MFA including tests with existing SSO sessions.
Both clients must admit the same authorised population. The gateway still
independently authenticates the user, and the RDP host checks its own login
and application ACL. The signed destination link is valid for five minutes
and does not authenticate the user or bind the portal subject to the gateway
identity. This is not a per-user gateway RAP. Keep direct RDP blocked.

Open **Connection Broker...**, configure the separate HTTPS port/bind address
and client ID/secret, then start the user service (Gunicorn with TLS, the same
certificate and DNS name as the gateway). Users visit the broker URL instead
of the gateway root. A persistent OIDC issuer/subject reservation directs
returning users to the same host; new users go to the reachable, non-drained
host with the fewest reservations. TCP readiness is not proof of working RDP
or measured CPU capacity. A removed/unreachable assigned host fails closed.
Drain preserves existing assignments. Release only after verifying actual
host logoff; release does not terminate a session. Existing external sessions
are not automatically discovered for routing, no live migration, protocol-level
Microsoft broker redirection or replicated HA. The local Weston broker provides
actual session reconnection on its assigned host. The old browser-based Web
Access and direct RDP/feed routes are not transparently brokered.

For the read-only RAIL session directory, configure a dedicated SSH account
and trusted host keys on each host. Permit only the exact
`sudo -n /usr/local/bin/weston-rail-sessions --json` command, using an
argument-specific sudoers entry and preferably a forced-command restricted
SSH key (check the installed binary path). Choose the SSH account/optional
key in the manager. Actual connected/disconnected sessions are shown;
errors or invalid JSON are reported as unavailable. Reservation display
names are informational, not verified NSS account mappings. Windows and
xrdp session inventory is not integrated.

CLI and systemd user unit commands are listed in the German section.
Use `systemctl --user daemon-reload` before enabling the unit and enable
lingering deliberately if boot without login is desired. Back up the private
directory including assignments.sqlite3; changing deployments does not
automatically migrate reservation state. Docker Compose assumes rootful Docker
with a non-root container user; rootless UID mapping needs separate validation.

Broker tests cover signed destination JWT, configuration, affinity after
restart, concurrent allocation, unavailable/removed hosts, drain/release,
and read-only SSH inventory parsing. The actual Gunicorn/Authlib/Keycloak
browser flow and native Windows/RAIL reconnection require an integration test.
