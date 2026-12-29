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
by the package. This first step is the gateway, not session affinity or an
MS-RDP Connection Broker. Upstream documentation:
[configuration](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/configuration.md),
[OIDC](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/openid-authentication.md),
[security](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/security-model.md),
[reverse proxy](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/reverse-proxy.md).
