# printmgr -- Druckserver

Drucker einrichten, freigeben und verwalten mit **CUPS** und **Samba**.

| Aufruf | Ansicht |
|---|---|
| `printmgr` | Windows 2000: Ordner "Drucker"; 2003: "Drucker und Faxgeräte"; ab `tools=srv03r2`: "Druckverwaltung" |
| `printmgr --folder` | immer der Ordner |
| `printmgr --console` | immer die Druckverwaltung |
| `printmgr --queue NAME` | Warteschlange eines Druckers |

Die Dateien des Originals (`printui.dll`, `pmcsnap.dll`) lagen nicht vor.
Aufbau und Texte sind nachempfunden, die Symbole stammen aus dem Symbolthema
SE98 von ice2k.

## Funktionen

- **Druckerinstallations-Assistent**: gefundene Geräte (USB, Netzwerk) oder
  TCP/IP-Anschluss (RAW, LPR, IPP, IPPS), Treiber nach Hersteller und Modell
  mit Vorschlag anhand der Gerätekennung, "IPP Everywhere" ohne Treiber,
  Freigabe, Standort, Testseite
- **Warteschlange**: Aufträge anhalten, fortsetzen, neu starten, abbrechen,
  Priorität ändern; Drucker anhalten, keine neuen Aufträge annehmen
- **Eigenschaften**: Standort, Kommentar, Druckeinstellungen, Freigabe,
  Anschluss, Treiber, Trennseiten, Verhalten bei Fehlern, wer drucken darf,
  Geräteeinstellungen
- **Servereigenschaften**: Formulare, Anschlüsse, Treiber, Optionen von CUPS
- **Druckverwaltung**: Filter "Alle", "Nicht bereite", "Mit Druckaufträgen",
  Treiber, Formulare, Anschlüsse

## Freigaben

- Jeder freigegebene Drucker bekommt einen eigenen Abschnitt in der
  `smb.conf`. Von Hand ergänzte Zeilen darin bleiben erhalten.
- Bei der ersten Freigabe setzt das Programm `load printers = no` und schaltet
  nach Rückfrage `[printers]` ab. Sonst wären auch Drucker erreichbar, die
  "nicht freigegeben" sind.
- Windows-Clients bringen ihren Druckertreiber selbst mit; `print$` richtet das
  Programm nicht ein.
- Zusatz: Freigabe über IPP (TCP 631) für Linux, macOS und neuere
  Windows-Versionen. CUPS nimmt dann Aufträge aus dem lokalen Netz an.
- Wer drucken darf, prüft CUPS. Domänenkonten stehen dort ohne Domäne. Ein
  abgewiesener Auftrag verschwindet bei Samba ohne Meldung am Client. Über IPP
  nennt der Client seinen Benutzernamen selbst; verlassen Sie sich dort nicht
  auf die Beschränkung.

## Einschränkungen von CUPS

- Druckernamen ohne Leerzeichen; der Freigabename darf welche enthalten.
- Umbenennen heißt neu anlegen: Das geht nur bei leerer Warteschlange.

## Was fehlt

- Texte und Symbole des Originals
- Treiberverteilung an Clients (`print$`, zusätzliche Treiber)
- Verfügbarkeitszeiten, Druckerpool, eigene Formulare
- "Drucker offline verwenden", Verbindung mit fremden Druckservern
- Veröffentlichung in Active Directory, Bereitstellung über Gruppenrichtlinien
- eigene Druckerfilter

Geprüft mit CUPS 2.4.7 und Samba 4.19 über die Oberfläche: Anlegen, Testseite
(cups-pdf), Drucken über die Freigabe mit `smbclient`, Berechtigungen nach
Gruppe, Warteschlange, Umbenennen, Löschen, IPP-Freigabe. Nicht geprüft: echte
Drucker, Windows-Clients, Debian 13 mit systemd.
