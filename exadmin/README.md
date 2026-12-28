# exadmin -- Exchange System-Manager

Nachbau des Exchange System-Managers aus Exchange 2000 Server. Optik,
Baum und Beschriftungen wie im deutschen Original; dahinter stehen freie
Dienste statt Exchange:

| Exchange 2000 | hier | Stand |
|---|---|---|
| Instant Messaging (RVP) | **Prosody** (XMPP) | **umgesetzt**: virtuelle Server anlegen, starten/beenden, Eigenschaften, löschen; Benutzerkonten eigen oder aus Active Directory; Anmeldung mit dem MSN Messenger Service aus Windows 2000 ([unten](#msn-messenger-service-windows-2000)) |
| SMTP | **Postfix** | **umgesetzt**: einrichten, starten/beenden, Eigenschaften (Allgemein, Zugriff, Nachrichten, Übermittlung), Warteschlangen |
| POP3, IMAP4 | **Dovecot** (2.3 und 2.4) | **umgesetzt**: aktivieren/deaktivieren, Klartextanmeldung nur über TLS, Zertifikat |
| Postfachspeicher | Maildir unter `/var/vmail` | Liste der Postfächer mit Größe |
| Empfängerrichtlinien, Empfängeraktualisierungsdienst | eigene Logik, AD-Attribut `proxyAddresses` | **umgesetzt** |
| HTTP (Outlook Web Access) | Apache, **SOGo** (Kalender, Kontakte, ActiveSync), Weboberfläche [`owa`](../owa/README.md) | **umgesetzt**: Einrichtung über `exsetup`, Zustand der Dienste, Weboberfläche wechseln ([unten](#outlook-web-access-http)) |
| NNTP | INN2 | Status des Dienstes; Verwaltung folgt |

## Aufbau

Fenster wie die MMC: Menüzeile "Konsole, Fenster, ?", darunter "Vorgang,
Ansicht" mit den Schaltflächen (Zurück/Vorwärts, Eine Ebene nach oben,
Konsolenstruktur ein/aus, Eigenschaften, Aktualisieren, Liste
exportieren, Hilfe), links der Reiter "Struktur" mit dem Baum, rechts der
Titel des gewählten Knotens über der Liste, unten die Statusleiste.

Der Baum entspricht dem Original:

```
<Organisation> (Exchange)
├─ Globale Einstellungen (Internet-Nachrichtenformate, Nachrichtenübermittlung,
│                         Einstellungen von Instant Messaging)
├─ Empfänger (Empfängerrichtlinien, Alle Adresslisten, Alle Globalen Adresslisten,
│             Offlineadresslisten, Empfängeraktualisierungsdienste,
│             Detailvorlagen, Adressvorlagen)
├─ Server
│  └─ <SERVER>
│     ├─ Protokolle: HTTP, IMAP4, NNTP, POP3, SMTP, Instant Messaging (RVP), X.400
│     └─ Erste Speichergruppe (Postfachspeicher, Informationsspeicher für Öffentliche Ordner)
├─ Connectors
├─ Extras (Standortreplikationsdienste, Nachrichtenstatus, Überwachung und Status)
└─ Ordner (Öffentliche Ordner)
```

Der Name der Organisation steht in `/etc/ice2k/exchange.conf`
(`organisation=...`); fehlt die Datei, nimmt das Programm den ersten Teil
der DNS-Domäne. Container zeigen ihren Inhalt in der Liste, die
virtuellen Protokollserver den Zustand des zugehörigen Dienstes.

## Instant Messaging über Prosody

Ein *virtueller Instant Messaging-Server* ist ein `VirtualHost` von
Prosody. Jeder liegt in einer eigenen Datei

```
/etc/prosody/conf.d/ice2k-im-<domäne>.cfg.lua
```

die Debians `prosody.cfg.lua` über `Include "conf.d/*.cfg.lua"` einbindet.
Kopfzeilen `-- ice2k-im-name:` und `-- ice2k-im-web:` halten den
Anzeigenamen und die Website fest. VirtualHosts, die nicht von ice2k
stammen (etwa `localhost`), werden angezeigt, aber nicht verändert.

**Rechtsklick auf "Instant Messaging (RVP)" → Neu → Virtueller Instant
Messaging-Server...** startet den Assistenten des Originals (Texte
wortgleich, Wasserzeichen und Kopfbild aus dem Original):

| Seite | Original | hier |
|---|---|---|
| Anzeigename | Name in der MMC | Kopfzeile `-- ice2k-im-name:` |
| Virtuelle IIS-Website | IIS-Website für RVP | "Standardwebsite" = Prosodys HTTP-Dienst (Anschluss 5280) mit BOSH und WebSocket für Webclients, oder "(Keine)" |
| Domänenname | DNS-Name, Anschluss 80 | XMPP-Domäne, Anschluss 5222 |
| Instant Messaging-Stammserver | führt Benutzerkonten | `authentication = "internal_hashed"`; ohne Haken `"anonymous"` (nur Gastzugänge, wie die Gastdomäne bei Jitsi) |

"Weiter" auf der Stammserver-Seite legt den Server an -- wie im Original.
Dabei:
1. Datei schreiben,
2. Zertifikat nach `/etc/prosody/certs/<domäne>.crt|.key` -- ausgestellt
   von der eigenen Zertifizierungsstelle aus [`certsrv`](../certsrv/README.md),
   wenn eine eingerichtet ist, sonst von einem Aussteller, der nur für dieses
   Zertifikat erzeugt wird (`<domäne>.ca`; sein Schlüssel wird sofort
   verworfen). Selbstsigniert geht nicht: Pidgin lehnt das ohne Rückfrage
   ab. Name und `*.<domäne>` stehen im SAN, Server- und
   Clientauthentifizierung für Server-zu-Server,
3. `prosodyctl check config` -- lehnt Prosody die neue Fassung ab, wird
   die alte wiederhergestellt,
4. `systemctl reload prosody`.

Fehlt Prosody oder läuft es nicht, bietet das Programm wie die anderen
an, es zu installieren bzw. zu starten.

Am virtuellen Server: **Starten/Beenden** (`enabled = true/false`),
**Eigenschaften** (Anzeigename, Website, Stammserver, Zertifikat neu
ausstellen), **Löschen** (auf Wunsch samt Benutzerkonten unter
`/var/lib/prosody`).

**Benutzerkonten**: Exchange 2000 aktivierte Instant Messaging je
Benutzer in "Active Directory-Benutzer und -Computer". Bis das dort
eingebaut ist, zeigt die Liste des virtuellen Servers seine Konten
("Benutzerkonto", "Instant Messaging-Adresse"); Rechtsklick legt neue
an, setzt Kennwörter oder löscht sie (`prosodyctl adduser/passwd/deluser`;
das Kennwort geht über eine Datei, nicht über die Befehlszeile).

Anmelden lässt sich jeder XMPP-Client, z.B. Pidgin: Benutzer
`name@<domäne>`, Server die Adresse des Rechners, Anschluss 5222.

## Installation (exsetup)

Wie bei Exchange 2000 richtet nicht der System-Manager Exchange ein,
sondern der **Microsoft Exchange 2000-Installations-Assistent** --
`exsetup`, ein eigenes Programm im Stil von `dcpromo` (im Paket
`ice2k-exadmin`). Aufruf wie `setup.exe` von der CD:

```
exsetup               Server installieren (Komponentenauswahl)
exsetup /forestprep   nur die Gesamtstruktur vorbereiten
exsetup /domainprep   nur die Domäne vorbereiten
```

Der System-Manager bietet den Assistenten beim Start an, solange
Exchange nicht installiert ist; "Exchange-Dienste einrichten..." im
Kontextmenü von Server/Protokolle startet ihn ebenfalls. Voraussetzung
ist ein Domänencontroller (`dcpromo`).

Seiten: Willkommen, Lizenzvertrag (GPL statt Microsoft-EULA),
**Komponentenauswahl** (Spalten Aktion, Komponentenname, Aktuell; ein
Klick in die Spalte "Aktion" öffnet die Auswahl), Installationsart und
Organisationsname (nur ohne vorhandene Organisation), bei ForestPrep das
**Microsoft Exchange Server-Administratorkonto**, die E-Mail-Domäne
(ice2k-Ergänzung, daraus wird die "Default Policy"),
Komponentenzusammenfassung, **Komponentenfortschritt** (läuft in einem
eigenen Thread, mit Protokoll) und Fertigstellen.

| Stufe | Original | hier |
|---|---|---|
| ForestPrep | Schemaerweiterung, Organisationsobjekt, Berechtigungen für das Administratorkonto | Container `CN=<Organisation>,CN=Microsoft Exchange,CN=Services,CN=Configuration,...` samt `Administrative Groups/Erste administrative Gruppe/Servers`, `Global Settings`, `Recipient Policies`; das Konto steht in der Beschreibung der Organisation. Kein Schema nötig: Adressen liegen in `proxyAddresses`/`mail` (Grundschema) |
| DomainPrep | Gruppen "Exchange Domain Servers" (global) und "Exchange Enterprise Servers" (lokal) | dieselben Gruppen über `samba-tool group add`, die erste Mitglied der zweiten |
| Server | Serverobjekt, Computerkonto in "Exchange Domain Servers", Komponenten | `CN=<SERVER>` unter `Servers`, Computerkonto in die Gruppe, `organisation=` in `/etc/ice2k/exchange.conf`, dann die Komponenten |

Fehlt ForestPrep oder DomainPrep, holt die Serverinstallation sie nach
(wie das Original mit ausreichenden Rechten). Wiederholte Läufe
überspringen Erledigtes.

Installationen aus der Zeit vor `exsetup` (eingerichtet über den früheren
Dialog im System-Manager, ohne Organisation im AD) übernimmt der Assistent
ohne Rückfrage: ForestPrep legt die Organisation mit dem Namen an, den der
System-Manager schon anzeigt (`organisation=` in `/etc/ice2k/exchange.conf`,
sonst der erste Teil der DNS-Domäne). Ist das Active Directory nicht lesbar,
bricht der Assistent gleich zu Beginn ab, statt eine neue Organisation
anzubieten.

| Komponente | Pakete | Einrichtung |
|---|---|---|
| Microsoft Exchange Messaging and Collaboration Services | `postfix`, `dovecot-*`, `ldap-utils`, `ldb-tools` | SMTP, POP3, IMAP4, Empfängeraktualisierungsdienst (siehe unten) |
| Microsoft Outlook Web Access | `sogo`, `sogo-activesync`, `postgresql`, `memcached`, `apache2`, `ice2k-owa` samt Python-Paketen | SOGo, Datenbank, Apache und Weboberfläche ([unten](#outlook-web-access-http)); setzt Messaging and Collaboration voraus |
| Microsoft Exchange System Management Tools | `ice2k-exadmin`, `ice2k-dsadmin` | -- |
| Microsoft Exchange Instant Messaging Service | `prosody`, `lua-ldap` | Prosody aktivieren und starten; virtuelle Server legt der System-Manager an |

"Typisch" wählt wie im Original Messaging and Collaboration Services
(samt Outlook Web Access) und die System Management Tools, ohne Instant
Messaging. Mit Outlook Web Access fragt der Assistent nach der
Weboberfläche (mit Vorschaubild). "Entfernen" gibt es
noch nicht.

Kern ohne Oberfläche: `setupcore.h`; Test gegen ein echtes Samba-AD:
`make test` (als root, legt eine Testorganisation an).

## SMTP, POP3 und IMAP4 (Postfix, Dovecot)

Wie Exchange 2000 setzt das Active Directory voraus: Der Server muss
Samba-Domänencontroller sein (`dcpromo`). Eingerichtet wird über den
Installations-Assistenten (Komponente "Messaging and Collaboration
Services", [oben](#installation-exsetup)); er installiert bei Bedarf
`postfix`, `dovecot-imapd`, `dovecot-pop3d`, `dovecot-lmtpd` und
`dovecot-ldap` und richtet ein:

| Teil | Umsetzung |
|---|---|
| Postfächer | Maildir unter `/var/vmail/<konto>`, Besitzer `vmail` |
| Anmeldung (POP3, IMAP4, SMTP) | Dovecot meldet sich per LDAP-Bind mit dem Windows-Konto am lokalen Samba an (`konto` oder `konto@domäne`); Postfix fragt Dovecot (SASL) |
| Zustellung | Postfix → Dovecot über LMTP; Anschluss 25 und 587 (Übermittlung, nur mit Anmeldung und TLS) |
| Zertifikat | `/etc/ice2k/exchange/mail.crt` aus der Zertifizierungsstelle von `certsrv`, sonst von einem eigens erzeugten Aussteller (`mail.ca`), damit NSS-Programme wie Thunderbird nachfragen statt abzulehnen |
| Dovecot | eigene Datei `conf.d/99-ice2k-exchange.conf`, je nach Fassung für 2.3 oder 2.4 (Debian 13); die Debian-Anmeldung über Systemkonten (`auth-system.conf.ext`) wird abgeschaltet, sonst fände Dovecot AD-Benutzer über winbind als Systemkonten |
| Postfix | über `postconf`: virtuelle Postfächer (`virtual_mailbox_domains`, `virtual_mailbox_maps`), SASL, TLS, Anschluss 587 |

**Wer ein Postfach hat**, steht wie bei Exchange im AD: im Attribut
`proxyAddresses` des Benutzers. Eine SMTP-Adresse (`SMTP:` = Hauptadresse,
`smtp:` = weitere) heißt Postfach. Eingetragen wird sie in
[`dsadmin`](../dsadmin/README.md), Eigenschaften, Reiter
**"E-Mail-Adressen"**.

**Empfängerrichtlinien** (`/etc/ice2k/exchange-policies.conf`) legen
fest, welche Adressen ein Postfach bekommt -- Vorlagen wie im Original:
`@firma.de` (Alias = Windows-Benutzername), `%g.%s@firma.de`
(vorname.nachname), `%1g%s@firma.de`; Umlaute werden umgeschrieben (ü →
ue). Filter: alle Postfächer oder Mitglieder einer Gruppe; Reihenfolge =
Priorität, "Default Policy" zuletzt. Kontextmenü: Neu, Eigenschaften,
Priorität erhöhen/verringern, "Diese Richtlinie jetzt anwenden", Löschen.

Der **Empfängeraktualisierungsdienst** liest die Postfächer aus dem AD,
ergänzt fehlende Adressen nach der passenden Richtlinie (in AD über
`ldbmodify`, dazu `mail` = Hauptadresse) und schreibt daraus die
Tabellen für Postfix (`/etc/postfix/ice2k-domains`, `ice2k-mailboxes`)
und Dovecot (`/etc/dovecot/ice2k-users`). Er läuft alle fünf Minuten
(`ice2k-exchange-rus.timer`, ruft `exadmin --rus` auf), auf Knopfdruck
("Jetzt aktualisieren") und gleich nach dem Speichern in dsadmin, wenn
sich Adressen geändert haben.

Unter **SMTP → Warteschlangen** stehen die Nachrichten aus `postqueue`
mit Absender, Empfänger, Größe und Grund der Verzögerung; erneut senden
oder löschen. **Postfachspeicher → Postfächer** zeigt alle Postfächer
mit Größe.

Eigenschaften des **SMTP**-Servers (Postfix-Parameter):

| Reiter | Einstellung | Parameter |
|---|---|---|
| Allgemein | IP-Adresse, Verbindungen begrenzen, Verbindungstimeout | `inet_interfaces`, `smtpd_client_connection_count_limit`, `smtpd_timeout` |
| Zugriff | Standardauthentifizierung, Anmeldung nur über TLS, TLS erforderlich, Relaybeschränkungen | `smtpd_sasl_auth_enable`, `smtpd_tls_auth_only`, `smtpd_tls_security_level`, `mynetworks`, `smtpd_relay_restrictions` |
| Nachrichten | Nachrichtengröße, Empfänger pro Nachricht, Kopie der Unzustellbarkeitsberichte | `message_size_limit`, `smtpd_recipient_limit`, `bounce_notice_recipient`/`notify_classes` |
| Übermittlung | Wiederholungen, Verzögerungsbenachrichtigung, Ablauftimeout, Hopanzahl, FQDN, Smarthost | `minimal_backoff_time`, `maximal_backoff_time`, `delay_warning_time`, `maximal_queue_lifetime`, `hopcount_limit`, `myhostname`, `relayhost` |

Mailprogramme (Thunderbird, Outlook Express ...): Benutzername = Windows-
Benutzername, IMAP 143/993 bzw. POP3 110/995, SMTP 587 mit Anmeldung.

## Verteilergruppen

Der Empfängeraktualisierungsdienst löst Gruppen mit E-Mail-Adresse
(`mail`/`proxyAddresses`) in ihre Mitglieder auf, auch verschachtelt und mit
Kontakten, und schreibt sie nach `/etc/postfix/ice2k-groups`
(`virtual_alias_maps`). Leere Gruppen fehlen dort: Mail an sie wird abgelehnt.

**Abfragebasierte Verteilergruppen** (Exchange 2003) legt
[`dsadmin`](../dsadmin/README.md) an. Exchange hat dafür eine eigene
Objektklasse; hier ist es ohne Schemaerweiterung eine universelle
Verteilergruppe mit LDAP-Filter in `msDS-AzLDAPQuery` und Suchbasis in
`msDS-AzGenericData` (`common/exchange/dynlist.h`).

## Neuerungen von Exchange 2003

Eingeschaltet mit `exchange=2003` in `/etc/ice2k/edition` (zum Ausprobieren
`ICE2K_EXCHANGE=2003 exadmin`).

| Original | hier |
|---|---|
| Globale Einstellungen → Nachrichtenübermittlung: Standardwerte, Absender-, Verbindungs-, Empfängerfilterung | `/etc/ice2k/exchange-filter.conf`; daraus `/etc/postfix/ice2k-filter-{sender,recipient,exceptions,network}` und `smtpd_recipient_restrictions` |
| SMTP → Allgemein → Erweitert...: Filter je Server anwenden | welche Filter in `smtpd_recipient_restrictions` stehen |
| Warteschlangen direkt am Server, je Ziel eine Zeile, Zustand und weitere Informationen | `postqueue -j` |
| Nachrichten suchen; Fixieren, Freigeben, Löschen mit/ohne Bericht | `postsuper -h/-H`, `-f` (ab Postfix 3.5), `-d` |
| Intelligente Nachrichtenfilterung (IMF, SP2): SCL-Schwellen für Gateway und Junk-E-Mail | rspamd als Milter (`/etc/rspamd/local.d`), `/etc/dovecot/ice2k-junk.sieve` als Vorgabeskript |
| Postfachspeicher → Grenzwerte; Benutzer → Exchange Allgemein | Dovecot-Quota (Empfang), `/etc/postfix/ice2k-overquota` (Senden), Warnung durch den Empfängeraktualisierungsdienst |
| Übermittlungsoptionen: Weiterleitung, Senden im Auftrag | `/etc/postfix/ice2k-groups`, `ice2k-senders` mit `reject_authenticated_sender_login_mismatch` |
| HTTP → Einstellungen → Formularbasierte Authentifizierung | `logon=` in `/etc/ice2k/owa.conf` |
| (Zusatz) DKIM-Signatur je Domäne | rspamd, Schlüssel in `/var/lib/rspamd/dkim` |
| Ausgehende E-Mail deaktivieren | `defer_transports = smtp relay` |

Einstellungen je Postfach liegen im Attribut `extensionName` des Benutzers
(`common/exchange/mailboxopts.h`), weil Samba das Exchange-Schema nicht hat.
rspamd-Einstellungen in `local.d/actions.conf`, `worker-proxy.inc`,
`milter_headers.conf` und `dkim_signing.conf` werden überschrieben; eigene
gehören nach `override.d`.

Filter gelten nur für nicht angemeldete Verbindungen von außerhalb der
Relaybeschränkungen. Zugelassene Adressen umgehen alle Filter. Unbekannte
Empfänger lehnt Postfix immer ab, der Haken dafür ist deshalb fest gesetzt.

Geprüft mit Postfix 3.8.6, Dovecot 2.3.21 und Samba-AD: Zustellung von außen,
Anmeldung über 587, kein offenes Relay, Verteiler- und abfragebasierte Gruppen,
jede Filterart samt Sperrliste und Ausnahmen, Fixieren, Freigeben, Löschen
mit und ohne Bericht, ausgehende Mail anhalten, Grenzwerte (Warnung, Senden,
Empfangen), Weiterleitung mit und ohne Kopie, Senden im Auftrag, mit rspamd 3.8
Junk-Ordner, Ablehnen, Löschen, Archivieren und eine gültige DKIM-Signatur. Nicht geprüft: Debian 13 mit
systemd (Postfix 3.10, Dovecot 2.4) und Mailverkehr mit dem Internet.

## Outlook Web Access (HTTP)

Wie bei Exchange 2000 gehören Webzugriff und Groupware zum Server. ice2k
nimmt dafür fertige Dienste (Kern ohne Oberfläche: `owacore.h`):

| Teil | Umsetzung |
|---|---|
| Groupware | **SOGo** (Debian-Pakete `sogo`, `sogo-activesync`) im Hintergrund: Kalender und Kontakte, CalDAV/CardDAV unter `/SOGo/dav`, ActiveSync unter `/Microsoft-Server-ActiveSync`; SOGos eigene Weboberfläche ist gesperrt, solange sie nicht als Weboberfläche gewählt ist |
| Datenbank | PostgreSQL, Datenbank und Rolle `sogo`; Kennwort in `/etc/ice2k/exchange-sogo.conf` (nur root) |
| Anmeldung, Adressbuch | Active Directory über LDAPS; gesucht wird mit dem Dienstkonto `ice2k-exchange`, angemeldet mit dem eigenen Konto (`bindAsCurrentUser`) |
| Mail in SOGo | Dovecot (IMAP) und Postfix (SMTP) auf diesem Server |
| Webserver | Apache wie IIS: Sites `ice2k-exchange` (HTTP) und `ice2k-exchange-ssl` (HTTPS, Zertifikat des Mailservers), gemeinsame Regeln in `/etc/apache2/ice2k-exchange.inc`; `/` leitet auf `/exchange/` |
| Weboberfläche | unter `/exchange`, wählbar: [Outlook Web Access 2000](../owa/README.md) (Dienst `ice2k-owa`), **SOGos eigene Oberfläche** (`/exchange` und `/` leiten nach `/SOGo/`) oder Roundcube mit Skin "owa2000" (folgt) |

`/etc/sogo/sogo.conf` schreibt der Assistent; Sambas selbstsigniertes
LDAP-Zertifikat erlaubt ein Drop-in (`sogo.service.d/ice2k.conf`,
`LDAPTLS_REQCERT=never`, verbunden wird nur mit 127.0.0.1).

Der Knoten **HTTP -> Virtueller Exchange-Server** zeigt Weboberfläche,
Adresse und den Zustand von Apache, SOGo und ice2k-owa. **Eigenschaften**
wechselt die Weboberfläche; das schreibt nur
`/etc/apache2/ice2k-exchange.inc` neu und lädt Apache neu -- Mail,
Termine und Kontakte bleiben, wo sie sind.

Clients: Thunderbird/Evolution finden Kalender und Kontakte über
`https://server/.well-known/caldav` bzw. `carddav`; Handys und Outlook
richten ein Exchange-(ActiveSync-)Konto mit dem Server und dem
Windows-Konto ein.

## Instant Messaging mit Konten aus Active Directory

Auf einem Domänencontroller bietet der Assistent (Seite
"Instant Messaging-Stammserver") und die Eigenschaften die Option
**"Benutzerkonten aus Active Directory verwenden"**. Dann meldet Prosody
Benutzer mit ihrem Windows-Konto an (`mod_auth_ldap`, Bind gegen das
lokale Samba); zugelassen ist, wer in `proxyAddresses` die Adresse
`XMPP:<konto>@<domäne>` hat. Gesetzt wird sie in dsadmin, Reiter
**"Exchange-Features"** → Instant Messaging → Aktivieren (Stammserver
wählen). Für die Suche legt exadmin ein Dienstkonto `ice2k-exchange` im
AD an (Kennwort in `/etc/ice2k/exchange-service.conf`, nur root). Die
Liste des virtuellen Servers zeigt dann die freigeschalteten Benutzer.

## MSN Messenger Service (Windows 2000)

Der Messenger, der Windows 2000 beiliegt ("MSN Messenger Service" 1.x/2.x,
Protokoll MSNP2/MSNP3), meldet sich über das Prosody-Modul
[`prosody/mod_msnp.lua`](prosody/mod_msnp.lua) an. Es läuft in Prosody
selbst: Jeder MSN-Client ist dort eine gewöhnliche XMPP-Sitzung (Ressource
"MSN Messenger"). MSN- und XMPP-Benutzer (Pidgin ...) sehen sich deshalb
gegenseitig, schreiben sich und teilen dieselbe Kontaktliste.

**Einschalten**: Eigenschaften des virtuellen Servers → "Anmeldung mit dem
MSN Messenger Service (Windows 2000) zulassen". Das trägt `"msnp"` in
`modules_enabled` des VirtualHosts ein; das Modul öffnet Anschluss 1863
(einmal für alle Server). Nur für Stammserver.

**Messenger-Kennwort**: Der Client meldet sich mit
`md5(challenge + kennwort)` an. Prüfen kann das nur, wer das Kennwort im
Klartext kennt -- Prosody speichert aber nur einen SCRAM-Hash bzw. fragt
Active Directory. Darum steht das Messenger-Kennwort in
`/etc/prosody/ice2k-msnp.passwd` (`benutzer@domäne:kennwort`,
`root:prosody`, 0640). Der System-Manager pflegt die Datei:

- neues Konto bzw. "Kennwort festlegen": dasselbe Kennwort wird auch
  Messenger-Kennwort (eigene Konten),
- Rechtsklick → **Messenger-Kennwort festlegen...**: nur das
  Messenger-Kennwort (der einzige Weg bei Konten aus Active Directory),
- die Liste zeigt in der Spalte "MSN Messenger", wer eins hat,
- Konto/Server löschen entfernt die Einträge.

**Client einrichten**: MSN Messenger verbindet sich fest mit
`messenger.hotmail.com:1863`. In der [DNS-Verwaltung](../dnsmgr/README.md)
eine Forward-Lookupzone `messenger.hotmail.com` mit einem A-Eintrag (ohne
Namen) auf diesen Server anlegen -- oder auf dem Client in
`%SystemRoot%\system32\drivers\etc\hosts` eintragen. Anmelden mit der
Instant Messaging-Adresse (`name@<domäne>`) und dem Messenger-Kennwort.

Abbildung:

| MSN Messenger | XMPP |
|---|---|
| Kontaktliste (FL) | Roster, Abonnement "to"/"both" |
| Zugelassen (AL) / Gesperrt (BL) | Abonnement "from" erteilt / verweigert |
| "x hat Sie hinzugefügt" (RL) | Abonnement-Anfrage |
| Online, Beschäftigt, Bin gleich zurück, Abwesend, Telefoniere, Zum Essen | Presence mit `show` (dnd, away) und Statustext |
| Unsichtbar | abgemeldet (Kontakte sehen einen offline; deren Status kommt dann auch nicht) |
| Anzeigename | XEP-0172 (Nick) in der Presence |
| Unterhaltungsfenster (Switchboard) | `<message type="chat"/>`, "schreibt gerade" als Chat-State |

Nicht abgebildet: Dateiübertragung und Einladungen (NetMeeting ...),
Hotmail-Posteingang. Mehrere Kontakte in einem Fenster gehen, jeder
bekommt die Nachrichten einzeln. Das Protokoll ist unverschlüsselt (wie
1999) -- nur im lokalen Netz verwenden; Anschluss 1863 nicht ins Internet
freigeben.

Optionen (global in `prosody.cfg.lua`, alle optional):
`msnp_ports = { 1863 }`, `msnp_password_file = "..."`,
`msnp_switchboard_address = "192.168.1.10"` (sonst die Adresse, über die
der Client kam), `msnp_auth = "ctp"` (Klartext-Anmeldung von MSNP2 mit
dem normalen XMPP-Kennwort, auch aus AD -- nur falls der Client sie
beherrscht; ungetestet).

Test gegen ein laufendes Prosody (nachgebildeter MSN Messenger 2.2 plus
XMPP-Client): [`prosody/test_msnp.py`](prosody/test_msnp.py)
(`pip install slixmpp`).

## Abgleich mit dem Original

- Texte des Baums, der Spalten und Zustände aus der deutschen
  `exadmin.dll` (Exchange 2000); die Texte des IM-Assistenten
  (eigene Snap-In-DLL) wortgleich aus Bildschirmfotos des Originals.
- Symbole aus `exadmin.dll`; Ordner, Empfänger, Empfängerrichtlinien,
  Speichergruppe, Nachrichtenstatus und die Verzeichnisse unter HTTP
  aus dem Bildschirmfoto des Originals; Wasserzeichen und Kopfbild des
  Assistenten ebenso.
- Abweichung: "Virtuelle IIS-Website" heißt hier "Virtuelle Website",
  weil kein IIS dahintersteht.
- Die DLL selbst liegt nicht im Repository.

## Bauen und testen

```sh
make && ./exadmin    # baut auch ./exsetup
make test        # Kerne (imcore, excore, setupcore, owacore) -- als root zusätzlich gegen echtes Prosody/Samba-AD
```

Laufzeit: `prosody`, `openssl`; für Mail `postfix`, `dovecot-*`, `ldap-utils`,
`ldb-tools`; für IM mit AD-Konten `lua-ldap`. Root-Rechte über `i2ksudo`.
Das Paket `ice2k-exadmin` legt `mod_msnp.lua` (MSN Messenger Service) nach
`/usr/lib/prosody/modules`; aus dem Quellbaum:
`cp prosody/mod_msnp.lua /usr/lib/prosody/modules/`.

## Weiter geplant

- "Exchange-Aufgaben..." in dsadmin (Postfach erstellen/löschen als Assistent),
  Übermittlungsbeschränkungen und Alias in "Exchange Allgemein", Lesezugriff auf fremde Postfächer
- Roundcube mit dem Skin "owa2000" als zweite Weboberfläche, Nachrichtenverfolgungscenter
- "Chat-Communities" als Prosody-MUC, DNS-SRV-Einträge
  (`_xmpp-client._tcp`) über `dnsmgr`
