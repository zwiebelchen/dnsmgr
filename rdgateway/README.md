# Remotedesktopgateway-Manager

Nachbau des Remotedesktopgateway-Managers und des
Remotedesktopverbindungs-Managers aus Windows Server 2008 R2
(`tsgateway.msc`, `sbmgr.msc`) in C++/FOX. Symbole und Titel stammen aus den
deutschen .msc-Dateien, die übrigen Texte sind nachempfunden. Das Gateway ist
[rdpgw v3.2.1](https://github.com/bolkedebruin/rdpgw/releases/tag/v3.2.1) (MS-TSGU)
in einem Docker-Container, der Verbindungsbroker ein eigener kleiner Dienst.

    make && sudo make install
    rdgateway              # als normaler Benutzer mit Docker-Rechten, nicht als root
    rdgateway --broker     # gleich mit den Farmen
    rdgateway --computer=benutzer@srv2

| Zweig | Inhalt |
|---|---|
| RD-Gateway | erstellen, vorhandenes aufnehmen, starten, beenden, Status, Ablauf des Zertifikats |
| Richtlinien | Wer darf sich verbinden (Anmeldedienst), welche Sitzungshosts sind erreichbar |
| Überwachung | Protokoll des Containers |
| Remotedesktopverbindungs-Manager | Verbindungsbroker, Sitzungshosts mit Wartung, Zuordnungen, RemoteApp-Sitzungen |

`rdgateway.cpp` ist die Oberfläche, `worker.py` nimmt Anfragen als JSON
entgegen, `core.py` legt Gateways an, `broker.py` und `brokercore.py` sind der
Verbindungsbroker. Die Liste der Gateways steht in `~/.config/ice2k/rdgateways`.

## Gateway einrichten

1. DNS-Namen und vertrauenswürdiges Zertifikat (PEM mit Kette) samt Schlüssel
   ohne Kennwort vorbereiten. Auch jeder Sitzungshost braucht ein Zertifikat,
   das auf seinen Namen lautet und dem die Clients vertrauen.
2. Im Anmeldedienst (z.B. Keycloak) einen vertraulichen Client anlegen:
   Standard Flow, Rückadresse genau `https://gateway.firma.example/callback`
   (gegebenenfalls mit Anschluss), Bereiche openid, profile, email. Direct
   Access Grants ausschalten, zweiten Faktor verlangen und den Client auf
   berechtigte Benutzer beschränken. Mit einem unberechtigten Konto gegenprüfen.
   Der Container erwartet ein öffentlich vertrauenswürdiges Zertifikat des
   Anmeldedienstes; eine eigene CA muss man ihm gesondert bekannt machen.
3. `RD-Gateway erstellen...` ausführen. Voreingestellt ist 127.0.0.1; für
   Clients von außen die passende Adresse des Servers angeben.
4. `Starten` lädt das Abbild und startet den Container.
5. Benutzer öffnen `https://gateway.firma.example/`, melden sich an, wählen das
   Ziel und starten die heruntergeladene RDP-Datei. Sie gilt fünf Minuten, nur
   für ihre IP-Adresse und dieses Ziel. Am Sitzungshost melden sie sich noch
   einmal an; dort gelten weiter dessen Rechte.

Der Ordner enthält Geheimnisse und Schlüssel im Klartext (Rechte 0700/0600);
sichern Sie ihn entsprechend. Alle berechtigten Benutzer sehen dieselben
Hosts. NTLM, Smartcards, Geräteumleitung und freie Ziele gibt es nicht.
Firewall, DNS und Apache ändert das Programm nicht: Sperren Sie direkte
RDP-Zugriffe von außen, begrenzen Sie ausgehende Verbindungen des Gateways auf
Sitzungshosts und Anmeldedienst, und beachten Sie die eigenen Regeln von Docker.
Für den Betrieb im Internet `/metrics` über einen passenden Reverse-Proxy sperren.
Beenden trennt laufende Verbindungen.

## Verbindungsbroker

1. Beim Erstellen des Gateways `Farm` ankreuzen; nachträglich geht das nicht.
2. Im Anmeldedienst einen **zweiten** vertraulichen Client für dieselben Benutzer
   anlegen: Rückadresse genau `https://gateway.firma.example:8443/callback`,
   Standard Flow, PKCE S256, zweiter Faktor.
3. `Einrichten...` und `Starten`. Der Dienst läuft als Benutzerdienst
   (`ice2k-rdbroker@.service`) mit dem Zertifikat des Gateways. Damit er ohne
   Anmeldung startet: `loginctl enable-linger BENUTZER`.
4. Benutzer öffnen die Adresse des Brokers statt der des Gateways.

Neue Benutzer kommen auf den erreichbaren Host mit den wenigsten Zuordnungen und
danach immer wieder auf denselben; dort nimmt der Broker von weston-rail die
Sitzung wieder auf. Erreichbar heißt nur, dass der Anschluss antwortet.

**Ausfall eines Hosts:** Ist der Wechsel erlaubt (Voreinstellung in der
Oberfläche), prüft der Broker zweimal im Abstand von drei Sekunden und ordnet
den Benutzer dann einem anderen Host zu. Eine Sitzung, die auf dem alten Host
noch lebt, ist für ihn nicht mehr erreichbar, auch wenn dieser zurückkommt.
Ohne die Einstellung wartet der Benutzer auf seinen Host. Früher angelegte
Broker verhalten sich weiter so, bis `"failover": true` in `broker.json` steht.
Gateway und Broker selbst sind nicht redundant.

`RemoteApp-Sitzungen anzeigen...` fragt die Hosts über SSH ab. Legen Sie dafür auf
jedem Host ein eigenes Konto mit Schlüssel an und erlauben Sie nur diesen Befehl
(`visudo -f /etc/sudoers.d/railmon`), dazu geprüfte Host-Schlüssel in `known_hosts`:

    railmon ALL=(root) NOPASSWD: /usr/local/bin/weston-rail-sessions --json

Ein nicht erreichbarer Host erscheint als Fehler, nicht als leer. Der Name in
einer Zuordnung kommt vom Anmeldedienst und muss nicht das Konto auf dem Host sein.
Der signierte Link zum Ziel gilt fünf Minuten und ersetzt keine Anmeldung; er ist
nicht an den Benutzer gebunden. Das Microsoft-Protokoll zur Umleitung im Client
ist nicht nachgebaut. Zuordnungen liegen in `assignments.sqlite3`; mitsichern.

CLI: `rdgateway-broker configure ORDNER --bind IP --port 8443 --client rd-broker`
fragt das Secret verdeckt ab. `rdgateway-broker list ORDNER`,
`drain ORDNER --target host.firma.example:3390`,
`resume ORDNER --target ...`, `release ORDNER --identity HASH --confirmed-logged-off`,
`sessions ORDNER --ssh-user railmon --ssh-key PFAD` sind dieselben Operationen.
`rdgateway-broker serve ORDNER` startet Gunicorn im Vordergrund.

## Tests

`make test` prüft Eingaben, Zertifikate, Vorlagen, Zuordnung und Wechsel bei
Ausfall. Die Oberfläche ist mit einem erzeugten Gateway durchgespielt. Offen
sind Tests mit laufendem Container, Keycloak und `mstsc`.

Dokumentation von rdpgw:
[configuration](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/configuration.md),
[OIDC](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/openid-authentication.md),
[security](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/security-model.md),
[reverse proxy](https://github.com/bolkedebruin/rdpgw/blob/v3.2.1/docs/reverse-proxy.md).


## English

Clone of the Remote Desktop Gateway Manager and Remote Desktop Connection
Manager consoles of Windows Server 2008 R2; the interface is German. It creates
an rdpgw container configuration and an optional connection broker. Run it as a
non-root user who may use Docker. Setup needs a DNS name with a trusted
certificate and one confidential OIDC client (redirect URI
`https://gateway.example.org/callback`), plus a second client for the broker
(`https://gateway.example.org:8443/callback`), both with enforced MFA. If
failover is enabled, users of an unreachable session host are moved to another
one and lose access to the session on the old host. The English manual
(`docs/handbuch/manual-en.pdf`) has the steps. Not yet tested with a live
container, Keycloak and mstsc.
