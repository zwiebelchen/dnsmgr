# exadmin -- Exchange System-Manager

Nachbau des Exchange System-Managers aus Exchange 2000 Server. Optik,
Baum und Beschriftungen wie im deutschen Original; dahinter stehen freie
Dienste statt Exchange:

| Exchange 2000 | hier | Stand |
|---|---|---|
| Instant Messaging (RVP) | **Prosody** (XMPP) | **umgesetzt**: virtuelle Server anlegen, starten/beenden, Eigenschaften, löschen; Benutzerkonten |
| SMTP | Postfix | Status des Dienstes; Verwaltung folgt |
| POP3, IMAP4 | Dovecot | Status des Dienstes; Verwaltung folgt |
| HTTP (Outlook Web Access) | SOGo | Status des Dienstes; Verwaltung folgt |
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
   wenn eine eingerichtet ist, sonst selbstsigniert (Name und `*.<domäne>`
   im SAN, Server- und Clientauthentifizierung für Server-zu-Server),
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
make && ./exadmin
make test        # Kern (imcore) -- als root mit Prosody zusätzlich gegen ein echtes Prosody
```

Laufzeit: `prosody`, `openssl`; Root-Rechte über `i2ksudo`.

## Weiter geplant

- SMTP (Postfix), POP3/IMAP4 (Dovecot) mit LDAP gegen Samba AD,
  Empfängerrichtlinien und Empfängeraktualisierungsdienst
  (`proxyAddresses`), Warteschlangen, Nachrichtenverfolgung
- Reiter "Exchange-Features" (Instant Messaging aktivieren) in `dsadmin`,
  Anmeldung am IM-Server mit dem AD-Konto
- "Chat-Communities" als Prosody-MUC, DNS-SRV-Einträge
  (`_xmpp-client._tcp`) über `dnsmgr`
