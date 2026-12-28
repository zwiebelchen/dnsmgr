# owa -- Outlook Web Access 2000 und 2003

Weboberfläche im Stil von **Outlook Web Access aus Exchange 2000 oder
Exchange 2003** für den Exchange-Nachbau von ice2k. Welche Fassung läuft,
bestimmt der Schalter `exchange=2000|2003` ([unten](#outlook-web-access-2003)).

**Exchange 2000** (Voreinstellung): Aufbau, Farben, Symbole und Beschriftungen wie
im deutschen Original: Navigationsleiste "Verknüpfungen"/"Ordner" links,
Werkzeugleiste, graue Titelzeile "Benutzer : Ordner", Nachrichten, Termine
und Kontakte in eigenen Fenstern.

![Posteingang](docs/posteingang.png)

![Kalender, Monatsansicht](docs/kalender-monat.png)

Die Oberfläche speichert **nichts selbst**. Alles liegt in fertigen
Diensten, eingerichtet vom Installations-Assistenten
([`exsetup`](../exadmin/README.md#installation-exsetup), Komponente
"Microsoft Outlook Web Access"):

| Bereich | Dienst | Zugriff |
|---|---|---|
| Mail | Dovecot | IMAP (127.0.0.1:143) mit dem Windows-Konto |
| Versand | Postfix | SMTP (127.0.0.1:25); Kopie nach "Gesendete Objekte" |
| Kalender, Kontakte | **SOGo** | CalDAV/CardDAV (`/SOGo/dav/<benutzer>/Calendar/personal/`, `.../Contacts/personal/`) |
| Globales Adressbuch, Kennwort | Active Directory (Samba) | LDAPS mit dem Windows-Konto |
| Webserver | Apache | `http(s)://server/exchange` -> 127.0.0.1:8100 |

SOGo arbeitet im Hintergrund: Seine eigene Weboberfläche ist gesperrt
(außer sie ist als Weboberfläche gewählt),
CalDAV/CardDAV (Thunderbird, Evolution, DAVx⁵) und ActiveSync
(`/Microsoft-Server-ActiveSync`, Handys und Outlook) bleiben erreichbar.
Was ein Programm dort ändert, sieht die Weboberfläche sofort -- und
umgekehrt.

## Outlook Web Access 2003

![Anmeldeseite](docs/owa2003-anmeldung.png)

![Posteingang mit Lesebereich](docs/owa2003-posteingang.png)

Einschalten: `exchange=2003` in `/etc/ice2k/edition` (gilt für den ganzen
Exchange-Nachbau) oder in `/etc/ice2k/owa.conf` (nur die Weboberfläche),
dann `systemctl restart ice2k-owa`.

| Neu gegenüber 2000 | Umsetzung |
|---|---|
| Formularbasierte Anmeldung | Anmeldeseite mit Client (Premium/Basic) und Sicherheit (öffentlicher/privater Computer). Ohne Aktivität endet die Sitzung nach 15 Minuten bzw. 24 Stunden (`timeout_public`, `timeout_trusted` in `owa.conf`). Das Kennwort bleibt im Arbeitsspeicher des Dienstes, der Browser bekommt nur eine zufällige Kennung (HttpOnly, SameSite). Nach fünf Fehlversuchen wächst eine Wartezeit. `logon=basic` schaltet zurück auf das Anmeldefenster des Browsers |
| Navigationsbereich | Ordnerbaum oben, Schaltflächen unten, beides einklappbar, Breite verschiebbar |
| Lesebereich | rechts, unten oder aus; Verhalten für "gelesen" in den Optionen |
| Ansichten | Nachrichten, Ungelesene, Zweizeilig, Nach Absender/Betreff/Unterhaltung, Ungelesene nach Unterhaltung, Gesendet an; je Ordner gemerkt |
| Kennzeichnungen | sechs Farben und "erledigt", als IMAP-Schlüsselwörter wie bei Apple Mail (`$MailFlagBit0..2`), "erledigt" als `$FlagComplete` |
| Regeln, Abwesenheits-Assistent, Junk-E-Mail-Listen | als **Sieve**-Skript `outlook-web-access`, ausgeführt von Dovecot bei der Zustellung, auch ohne Anmeldung. Ein vorher aktives Skript wird eingebunden, nicht ersetzt. Der Junk-Filter wertet die Listen und die Kopfzeile eines vorgeschalteten Spamfilters aus (`X-Spam-Flag`), er erkennt selbst keinen Spam |
| Aufgaben | als VTODO im Kalender (CalDAV), sichtbar auch in Thunderbird und auf dem Handy |
| Suche | Von, An, Betreff, Nachrichtentext, mit Unterordnern |
| Verfassen | HTML-Editor (Schrift, Farbe, Listen, Einzug), Signatur, Lesebestätigung anfordern und senden |
| Datenschutz | externe Bilder in HTML-Mails blockiert, auf Wunsch anzeigen; eingebettete Bilder erscheinen |
| Farbschemas | Blau, Olivgrün, Silber, Burgund, Dunkelblau |
| Kontextmenüs, Tastenkombinationen, Meldung neuer Post | wie im Original |

Die Anmeldeseite verlangt wie im Original SSL: `exsetup` leitet
`http://.../exchange` auf `https://` um.

**Noch nicht:** Teilnehmer einladen und Besprechungsanfragen beantworten,
S/MIME, Rechtschreibprüfung (es prüft der Browser), gelöschte Elemente
wiederherstellen, Kalender- und Aufgabenerinnerungen, Notizen, Journal,
Suchordner, Serienmuster für Aufgaben, Nachrichten auf Ordner ziehen,
Farben im Kalender je Schema. "Öffentliche Ordner" zeigt nur freigegebene
IMAP-Namensräume (`Public/`, `Shared/`).

**Geprüft** mit Dovecot 2.3 samt Sieve, Radicale als CalDAV-Server und Samba,
in Chrome. **Ungeprüft:** Dovecot 2.4 (Debian 13; die Einstellungen folgen
der Dokumentation), Aufgaben mit SOGo, Firefox.

## Anmeldung (2000)

Wie OWA 2000 mit der **Standardauthentifizierung** des Browsers:
Windows-Benutzername (auch `DOMÄNE\name` oder `name@domäne`) und
Kennwort. Geprüft wird bei jeder Anfrage über IMAP gegen Dovecot und damit
gegen das Active Directory. Über `http://` geht das Kennwort unverschlüsselt
durchs Netz (wie beim Original) -- außerhalb des Testnetzes `https://`
verwenden; Apache bedient beides mit dem Zertifikat des Mailservers.

## Umfang (2000)

| Bereich | Umgesetzt |
|---|---|
| Posteingang und Ordner | Liste mit Wichtigkeit, Symbol gelesen/ungelesen, Kennzeichnung, Anlage, Von/An, Betreff, Erhalten, Größe; Sortieren per Spaltenkopf, Seiten zu 25, Ansicht "Ungelesene Nachrichten"; Auswahl mit Klick, Strg und Umschalt; Entf löscht |
| Ordner | Ordnerbaum mit ungelesenen Nachrichten; Sonderordner mit den deutschen Namen (Posteingang, Entwürfe, Gesendete Objekte, Gelöschte Objekte, Junk-E-Mail) -- gefunden über SPECIAL-USE, sonst angelegt; neue Ordner; verschieben, kopieren, "Gelöschte Objekte" leeren |
| Nachricht lesen | Kopf wie im Original, Anlagen zum Herunterladen, vorige/nächste Nachricht, "Als Webseite anzeigen" für HTML-Mails (gefiltert: ohne Skripte, Formulare, externe Bilder) |
| Neue Nachricht | An/Cc/Bcc mit "Namen suchen" (globales Adressbuch), "Namen überprüfen" (Adressbuch bzw. Kontakte, Reihenfolge einstellbar), Wichtigkeit, Anlagen, Speichern unter "Entwürfe"; Antworten, Allen antworten, Weiterleiten (mit Anlagen) |
| Kalender | Tag (halbstündlich, Geschäftszeit gelb, überlappende Termine nebeneinander), Woche (Mo-Mi links, Do-Fr rechts, Sa/So halb), Monat (Sa/So in einer Spalte), Monatskalender rechts; Termine anlegen, ändern, löschen: Betreff, Ort, Beginn/Ende, ganztägig, "Zeitspanne zeigen als", Wichtigkeit, Serientyp (täglich bis jährlich) |
| Kontakte | Ansichten Adresskarten, Adresskarten mit Details, Telefonliste, Nach Firma, Nach Ort; Formular mit den Registerkarten Allgemein und Details wie im Original (Telefonarten, drei Adressen mit Postanschrift, drei E-Mail-Adressen, Webseite, Abteilung, Büro, Beruf, Vorgesetzter, Assistent, Spitzname, Partner, Frei/Gebucht-Adresse) |
| Optionen | Zeitzone, Woche beginnt am, Geschäftstag von/bis, "Namen zuerst vergleichen mit", Kennwort ändern (im Active Directory) |

Unbekannte Felder in Terminen und Visitenkarten (von Outlook, Thunderbird,
Handys) bleiben beim Speichern erhalten. Serientermine werden als ganze
Serie geändert bzw. gelöscht.

Abwesenheits-Assistent, Aufgaben und HTML-Editor gibt es ab der Fassung
2003. Noch nicht: Notizen, Journal, Teilnehmer einladen.

## Weboberfläche wechseln

Unter `/exchange` läuft diese Oberfläche, SOGos eigene Weboberfläche
(Weiterleitung nach `/SOGo/`) oder später Roundcube mit dem Skin
"owa2000". Gewählt wird im Installations-Assistenten, später
im Exchange System-Manager: Server -> Protokolle -> HTTP -> "Virtueller
Exchange-Server" -> Eigenschaften. Der Wechsel ändert nur die Apache-
Einstellung (`/etc/apache2/ice2k-exchange.inc`), keine Daten.

## Dateien

| Datei | Inhalt |
|---|---|
| `/etc/ice2k/owa.conf` | Einstellungen (Schlüssel=Wert, siehe `ice2k_owa/config.py`) |
| `/var/lib/ice2k-owa/<benutzer>.json` | Optionen je Benutzer |
| `ice2k-owa.service` | `python3 -m ice2k_owa` als Benutzer `ice2k-owa` (waitress, 127.0.0.1:8100) |

## Entwickeln

```sh
make test                                   # Tests ohne Dienste
ICE2K_OWA_CONF=/tmp/owa.conf make run       # Flask-Testserver
```

Bausteine in `ice2k_owa/`: `web.py` (Seiten), `web03.py` (Seiten ab 2003),
`session.py` (Sitzungen), `sieve.py` (Regeln), `imapmail.py` (IMAP),
`dav.py` (CalDAV/CardDAV), `ical.py` (iCalendar/vCard), `directory.py`
(LDAP), `sanitize.py` (HTML-Filter), Vorlagen in `templates/` (die in
`templates/2003/` gehen bei 2003 vor), Bilder aus dem Original in
`static/img/` und `static/2003/`.

Abhängigkeiten (Debian): `python3-flask`, `python3-waitress`,
`python3-ldap3`, `python3-dateutil` (Serien, falls der Server sie nicht
selbst auflöst).
