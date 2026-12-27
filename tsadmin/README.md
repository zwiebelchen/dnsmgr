# tsadmin -- Terminaldiensteverwaltung

Nachbau von `tsadmin.exe` aus Windows 2000: links Server und Sitzungen,
rechts die Register **Benutzer**, **Sitzungen** und **Prozesse**; bei einer
gewählten Sitzung **Prozesse** und **Info**. Texte, Kontextmenüs und Symbole
stammen aus der deutschen `tsadmin.exe` (SP4), die Datei selbst liegt nicht
im Repository. Ab `tools=srv03` steht "Dieser Computer" im Baum, ab
`srv08r2` heißt das Programm "Remotedesktopdienste-Manager".

## Woher die Sitzungen kommen

| Typ | Quelle |
|---|---|
| Microsoft RDP | X-Server unterhalb von `xrdp-sesman` (0.9) bzw. `xrdp-sesexec` (0.10); die Kennung ist die Nummer der Anzeige |
| RemoteApp (RAIL) | `weston-rail-sessions --json` aus [weston-mirror](https://github.com/zwiebelchen/weston-mirror), falls installiert |
| Console, SSH | systemd-logind |
| Abhören | der Port, auf dem xrdp oder `weston-rail-broker` wartet |

Eine RDP-Sitzung ist **aktiv**, solange ein xrdp-Prozess ihren
Bildschirm-Socket offen hält, sonst **getrennt**. Adresse des Clients,
übertragene Bytes und Leerlaufzeit (zuletzt vom Client empfangen) liefert die
TCP-Verbindung (`ss`).

## Hinweis beim Start

Laufen xrdp oder der RemoteApp-Sitzungshost nicht, zeigt das Programm beim
Öffnen den Zustand beider und bietet an, sie einzurichten (`termsvc` bzw.
[`remoteapp`](../remoteapp/README.md)). "Diese Meldung nicht mehr anzeigen"
schaltet das ab; "Extras → Terminaldienste einrichten..." öffnet es wieder.

## Befehle

| Befehl | Wirkung |
|---|---|
| Trennen | beendet nur die Verbindung (den xrdp-Prozess des Clients); die Programme laufen weiter. Nur RDP |
| Abmelden | beendet das Startprogramm der Sitzung, xrdp räumt den Rest ab; RemoteApp über den Broker, sonst `loginctl terminate-session` |
| Zurücksetzen | beendet alle Prozesse der Sitzung sofort |
| Nachricht senden | erscheint als Fenster in der Sitzung (`tsadmin --message`, unter dem Konto des Benutzers), bei SSH auf dem Terminal |
| Status | Bytes und Pakete der Verbindung, Laufzeit |
| Prozess beenden | erst `TERM`, nach zwei Sekunden `KILL` |

Mehrere Sitzungen oder Prozesse lassen sich gemeinsam markieren. Prozesse
ohne Sitzung zeigt "Ansicht → Systemprozesse anzeigen".

## Grenzen

- Remoteüberwachung (Mitsehen) und "Verbinden" mit einer fremden Sitzung
  fehlen; xrdp bietet dafür nichts Fertiges.
- Nur dieser Server, keine Liste weiterer Server und Domänen.
- Geprüft mit xrdp 0.9.24 und einer echten RemoteApp-Sitzung (Anzeige,
  Prozesse). Nur mit nachgestellten Ausgaben (`make test`): xrdp 0.10
  (Debian 13) und logind. Noch nicht geprüft: Abmelden einer
  RemoteApp-Sitzung über die Oberfläche.
