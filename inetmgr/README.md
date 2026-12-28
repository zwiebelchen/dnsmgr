# inetmgr -- Internetdienste-Manager

Nachbau des Snap-Ins "Internet-Informationsdienste" (IIS 5.0) für die
Websites von **Apache** (`/etc/apache2`, Aufbau von Debian) und FTP-Sites
mit **ProFTPD**. Ab `tools=srv03`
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

- FTP-Sites, siehe unten
- Sicherungskopien von `/etc/apache2` und den FTP-Sites unter
  `/var/lib/ice2k/inetmgr`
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

## FTP-Sites

Assistent, Register und Menüs folgen IIS 5.0. Fehlt ProFTPD, bietet das
Programm die Installation an, sobald die erste Site entsteht.

| Register | ProFTPD |
|---|---|
| FTP-Site | `<VirtualHost>`, `MaxClients`, `TimeoutIdle`, `ExtendedLog`; "Aktuelle Sitzungen" über `ftpwho` |
| Sicherheitskonten | `<Anonymous>`, Benutzer `ftp` |
| Meldungen | `DisplayLogin`, `DisplayQuit`, ab 2003 Banner (`ServerIdent`) |
| Basisverzeichnis | `DefaultRoot`, `<Limit READ/WRITE>` |
| Verzeichnissicherheit | `<Limit LOGIN>` |
| **Sicherheit (Zusatz)** | FTPS (`mod_tls`), SFTP (`mod_sftp`), Anschlussbereich und externe Adresse für passive Verbindungen, Konten ohne Anmeldeshell |

- Virtuelle Verzeichnisse laufen über `mod_vroot`. Sites ohne sie sperrt
  ProFTPD mit `chroot` ein, Sites mit ihnen nur innerhalb von ProFTPD.
- Ohne Isolierung beginnt ein lokaler Benutzer in `<Basisverzeichnis>/<Name>`,
  falls es den Ordner gibt.
- **Benutzerisolierung** (ab 2003): `LocalUser/<Name>`, `<DOMÄNE>/<Name>` und
  `LocalUser/Public`. "Neu > Benutzerordner (Zusatz)" legt den Ordner mit
  passendem Besitzer an, bei Domänenkonten auch den Verweis
  `LocalUser/<DOMÄNE>\<Name>`, den ProFTPD braucht. Ohne Ordner wird die
  Anmeldung abgelehnt, wie im Original.
- Die Einstellungen stehen in `/etc/ice2k/ftp.conf`. Daraus entsteht
  `/etc/proftpd/conf.d/ice2k-ftp.conf`; diese Datei **nicht von Hand ändern**.
- In der `proftpd.conf` ändert das Programm höchstens eine Zeile: Belegt ihr
  Hauptserver den Anschluss der neuen Site, setzt es nach Rückfrage `Port 0`
  und merkt sich den alten Wert im Kommentar. Eigene `<VirtualHost>` bleiben
  bestehen, erscheinen aber nicht in der Konsole.
- Jede Änderung prüft `proftpd --configtest`; bei einem Fehler gilt wieder der
  vorherige Stand. Danach startet ProFTPD neu, laufende Übertragungen brechen
  ab.
- Anmeldung über den PAM-Dienst `ice2k-ftp` (lokale und Domänenkonten).

## Was fehlt

- Dialoge nach `w3scfg.dll`
- Dialoge nach `fscfg.dll` (FTP)
- FTP: Verzeichnisformat MS-DOS (kennt ProFTPD nicht), Basisverzeichnis auf
  einer Netzwerkfreigabe, Isolierung nach Attributen im AD, SFTP mit
  Schlüsseln, Übernahme vorhandener ProFTPD-Server
- Virtuelle SMTP- und NNTP-Server
- Berechtigungs-Assistent, Operatoren, ISAPI-Filter, Mastereigenschaften
- Integrierte Windows-Authentifizierung (Kerberos), Clientzertifikate
- "Schreiben" (WebDAV), Inhalt von einer Netzwerkfreigabe
- Anhalten einer Site (kennt Apache nicht), andere Computer, nginx

Geprüft mit Apache 2.4.58 über die Oberfläche: Anlegen, Löschen, Start und
Stopp, SSL, Anmeldung, IP-Sperre, Umleitung, Fehlerseiten, Header, virtuelle
Verzeichnisse, Sichern und Wiederherstellen, Rücknahme bei Fehlern. Nicht
geprüft: Bandbreite unter Last, CGI, Domänenkonten, echtes systemd.

FTP geprüft mit ProFTPD 1.3.8b, `curl` und `sftp`: anonym, lokale und
Domänenkonten, Isolierung, virtuelle Verzeichnisse, Lesen/Schreiben, Ausbruch
aus dem Basisverzeichnis, IP-Sperre, FTPS, SFTP, Trennen von Sitzungen,
Sichern und Wiederherstellen, Rücknahme bei Fehlern. Nicht geprüft: passive
Verbindungen hinter NAT, IPv6, Mitgliedsserver, echtes systemd.

`make test` prüft den Kern (`iiscore`) ohne Oberfläche.
