# inetmgr -- Internetdienste-Manager

Nachbau des Snap-Ins "Internet-Informationsdienste" (IIS 5.0) für die
Websites von **Apache** (`/etc/apache2`, Aufbau von Debian). Ab `tools=srv03`
heißt es "Internetinformationsdienste-Manager".

Texte, Symbole sowie die Dialoge "Sicherungskopie erstellen/Konfiguration
wiederherstellen" und "Beenden/Starten/Herunterfahren" stammen aus der
deutschen `inetmgr.dll` (SP4). Eigenschaftenseiten und Assistenten liegen im
Original in `w3scfg.dll`; die lag nicht vor, sie sind frei nachgebaut.

## Funktionen

- Sites anzeigen, anlegen (Assistent), starten, beenden, umbenennen, löschen;
  Ordner und Dateien darunter
- Virtuelle Verzeichnisse mit Assistent
- Eigenschaften von Sites, virtuellen Verzeichnissen und Ordnern:

| Register | Apache |
|---|---|
| Website | `<VirtualHost>`, `ServerName`/`ServerAlias`, `KeepAlive`, `CustomLog` |
| Leistung | `mod_ratelimit`, gilt je Verbindung |
| Basisverzeichnis | `DocumentRoot`/`Alias`, `Options`, `Redirect` |
| Dokumente | `DirectoryIndex` |
| Verzeichnissicherheit | `Require`, Standardauthentifizierung über `pwauth` (PAM, damit auch winbind), SSL-Zertifikat |
| HTTP-Header | `Header`, `ExpiresDefault` |
| Benutzerdefinierte Fehler | `ErrorDocument` |

- Sicherungskopien von `/etc/apache2` unter `/var/lib/ice2k/inetmgr`
- Internetdienste starten, beenden, neu starten

## Umgang mit der Konfiguration

- Vorhandene Dateien bleiben erhalten: Kommentare, Reihenfolge und unbekannte
  Anweisungen werden nicht angefasst, geändert wird nur der betroffene Wert.
- Jede Änderung prüft `apache2ctl configtest`. Lehnt Apache sie ab, gilt
  wieder der vorherige Stand.
- Ein SSL-Anschluss ist bei Apache ein zweiter `<VirtualHost>`. Er entsteht
  als Kopie (`# ice2k-ssl`) und wird bei jeder Änderung neu geschrieben --
  dort nichts von Hand ändern.
- Fehlende Anschlüsse kommen in `ports.conf` (`# ice2k-inetmgr`) und
  verschwinden wieder, wenn keine laufende Site sie braucht.
- Zugriffsregeln, die sich nicht abbilden lassen (z.B. `Require ldap-group`),
  erkennt das Programm und sperrt dafür die Bearbeitung.
- Eine Site ohne Hostheader ist die Auffangsite ihres Anschlusses. Apache
  nimmt dafür die alphabetisch erste Datei, neue heißen deshalb `000-...`.

## Was fehlt

- Dialoge nach `w3scfg.dll`
- FTP-Sites, virtuelle SMTP- und NNTP-Server
- Berechtigungs-Assistent, Operatoren, ISAPI-Filter, Mastereigenschaften
- Integrierte Windows-Authentifizierung (Kerberos), Clientzertifikate
- "Schreiben" (WebDAV), Inhalt von einer Netzwerkfreigabe
- Anhalten einer Site (kennt Apache nicht), andere Computer, nginx

Geprüft mit Apache 2.4.58 über die Oberfläche: Anlegen, Löschen, Start und
Stopp, SSL, Anmeldung, IP-Sperre, Umleitung, Fehlerseiten, Header, virtuelle
Verzeichnisse, Sichern und Wiederherstellen, Rücknahme bei Fehlern. Nicht
geprüft: Bandbreite unter Last, CGI, Domänenkonten, echtes systemd.

`make test` prüft den Kern (`iiscore`) ohne Oberfläche.
