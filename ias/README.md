# ias -- Internetauthentifizierungsdienst

RADIUS-Server im Stil von Windows 2000 (IAS); die Arbeit macht
**FreeRADIUS** 3. Netzwerkgeräte fragen ihn, ob sich jemand anmelden darf: am
WLAN und an Switchports (802.1X), am VPN oder an der Verwaltung des Geräts.

Die Dateien des Originals (`iassnap.dll`, `rasuser.dll`) lagen nicht vor.
Aufbau und Texte sind nachempfunden, die Symbole stammen aus Routing und RAS.

## Funktionen

- **Clients** (ab 2003 "RADIUS-Clients"): Geräte mit Adresse oder Netz,
  geheimem Schlüssel (auf Wunsch erzeugt) und Signaturattribut
- **RAS-Richtlinien** mit Assistent. Sie gelten der Reihe nach, die erste
  zutreffende entscheidet; trifft keine zu, wird abgelehnt. Bedingungen:
  Gruppen (Domäne und lokal), Tageszeiten, Client, NAS-Attribute,
  Anschlussart, Rufnummern bzw. MAC-Adressen, Dienstart
- **Profil**: Leerlauf- und Sitzungsgrenze, VLAN, Authentifizierungsmethoden
  (PEAP und EAP-TTLS, MS-CHAP v2, PAP), beliebige weitere Attribute
- **RAS-Protokollierung**: Anmeldungen und Kontoführung, je Tag, Monat oder
  unbegrenzt
- **Letzte Anmeldungen** (Zusatz): Auszug aus dem Protokoll mit dem Grund der
  Ablehnung
- Dienst starten und beenden, Anschlüsse, Serverzertifikat

## Dateien

| Datei | Inhalt |
|---|---|
| `/etc/ice2k/ias.conf` | alle Einstellungen, nur für root lesbar (geheime Schlüssel) |
| `/etc/freeradius/3.0/{mods,sites}-available/ice2k-ias`, `policy.d/ice2k-ias` | daraus erzeugt, **nicht von Hand ändern** |
| `/etc/freeradius/3.0/ice2k/` | Serverzertifikat und Schlüssel |
| `/etc/pam.d/ice2k-ias` | Kennwortprüfung für PAP |
| `/usr/lib/ice2k/ias-ingroup` | Gruppenprüfung, von FreeRADIUS aufgerufen |
| `/var/log/ice2k-ias/` | Protokolle |

Beim ersten Speichern wird nach Rückfrage die mitgelieferte Site `default`
abgeschaltet, weil sie dieselben Anschlüsse belegt. Jede Änderung prüft
`freeradius -Cx`; lehnt FreeRADIUS sie ab, gilt wieder der vorherige Stand.

## Domänenkonten

- MS-CHAP v2 und PEAP prüft `ntlm_auth` über winbind. Lokale Linux-Konten
  gehen nur mit PAP und EAP-TTLS/PAP, weil ihr Kennwort nicht als NT-Hash
  vorliegt.
- Samba lässt MS-CHAP v2 in der Vorgabe nicht zu. Auf einem Domänencontroller
  bietet das Programm an, `ntlm auth = mschapv2-and-ntlmv2-only` zu setzen.
  Auf einem Mitgliedsserver muss das am Domänencontroller geschehen.
- Bei PEAP zählt der Name im Tunnel. Ein anderer Name außen ändert nichts an
  der geprüften Gruppe.

## Was fehlt

- Texte und Symbole des Originals
- EAP-TLS (Smartcard oder Zertifikat), MS-CHAP v1, CHAP und EAP-MD5 (absichtlich,
  gelten als gebrochen oder brauchen Kennwörter im Klartext)
- "Einwählen" in den Eigenschaften eines Benutzers (`dsadmin`)
- RADIUS-Proxy (2003: Verbindungsanforderungsrichtlinien), Protokoll in SQL

Geprüft mit FreeRADIUS 3.2.5 und Samba-AD 4.19 über die Oberfläche, die
Anmeldungen mit `eapol_test` und `radtest`: PEAP, PAP, Gruppen, falsches
Kennwort, falscher Schlüssel, abweichender äußerer Name, VLAN, Sitzungsdauer,
Kontoführung. Nicht geprüft: echte Zugangspunkte und Switches, Windows-Clients,
Mitgliedsserver, Debian 13 mit systemd.
