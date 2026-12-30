# AD FS (Active Directory-Verbunddienste)

Konsole für Verbunddienste im Aufbau von `adfs.msc`, in C++/FOX. Symbole und
Titel stammen aus der deutschen `adfs.msc`, die übrigen Texte sind nachempfunden.
Der Verbundserver ist [Keycloak](https://www.keycloak.org/), kein AD FS von
Microsoft: Es gibt SAML 2.0 und OpenID Connect, aber kein WS-Federation/WS-Trust,
keine Übernahme vorhandener AD FS-Farmen und keine Windows-integrierte Anmeldung.

    make && sudo make install
    adfs                                 # ohne root; Root-Rechte braucht nur die Einrichtung
    adfs --setup                         # gleich mit dem Einrichtungsassistenten
    adfs --computer=benutzer@srv2

| Zweig | Inhalt |
|---|---|
| Dienst, Endpunkte | Adressen für Anwendungen, Kontoverwaltung, Webverwaltung |
| Dienst, Server | Keycloak auf diesem Computer einrichten, starten, beenden |
| Anspruchsanbieter-Vertrauensstellungen | Active Directory über LDAPS, Gruppen, Synchronisation |
| Vertrauensstellungen der vertrauenden Seite | Anwendungen mit OpenID Connect oder SAML 2.0 |
| Mehrstufige Authentifizierung | zweiter Faktor je Anwendung (TOTP, WebAuthn) |
| Windows-Anmeldung | zweiter Faktor am Computer mit privacyIDEA, Testbetrieb |

`adfs.cpp` ist die Oberfläche, `worker.py` nimmt Anfragen als JSON entgegen,
`kcapi.py` spricht mit Keycloak, `pimfa.py` mit privacyIDEA. Das Geheimnis des
Verwaltungsclients bleibt im Arbeitsspeicher. HTTPS-Zertifikate werden immer
geprüft, Weiterleitungen abgelehnt. Die Einrichtung der Server liegt in
`../common/identitydeploy` und läuft über `deployworker.py` als root.

## Verbundserver einrichten

`Dienst > Server > Keycloak einrichten...` oder die Rolle im Server-Manager.
Fehlende Pakete (Debian: `docker.io`, `docker-compose`) installiert der Assistent
nach Rückfrage; ein vorhandenes Docker CE bleibt. Nötig sind eine eigene
IP-Adresse des Servers, ein DNS-Name mit passendem A- und PTR-Eintrag und ein
Zertifikat (PEM) mit Schlüssel ohne Kennwort. Firewall und DNS ändert er nicht.

Er legt unter `/var/lib/ice2k/identity/keycloak` eine Compose-Einrichtung mit
Keycloak und PostgreSQL 17 an, beide auf die Prüfsumme des Abbilds festgelegt, die
Datenbank ohne Anschluss nach außen. Vorhandenes überschreibt er nie. Legen Sie
danach in der Webverwaltung einen dauerhaften Administrator an, löschen Sie den
vorläufigen und wählen Sie `Vorläufige Anmeldedaten entfernen...` (Keycloak
startet dabei neu). Sichern Sie Datenbank und Ordner. Wer Docker verwalten darf,
kann die Geheimnisse lesen. Für einen eigenen Aufbau liegen `compose.yaml` und
`.env.example` bei.

## Verwaltungsclient

Die Konsole braucht im Anwendungsbereich einen vertraulichen OpenID-Connect-Client,
z.B. `ice2k-admin-api`: Client authentication und Service accounts roles ein,
alle anderen Abläufe aus. Geben Sie dem Dienstkonto nur die nötigen Rollen aus
`realm-management` (view/manage für realm, clients, users). Einen neuen Bereich
anlegen darf nur ein Konto in `master` mit `create-realm`. Den Bereich `master`
selbst ändert die Konsole nicht.

## Active Directory und Anwendungen

- Active Directory wird nur gelesen (`sAMAccountName`, `objectGUID`, ohne
  Computerkonten). Keycloak muss dem LDAPS-Zertifikat vertrauen; Kennwörter
  bleiben im Active Directory. Synchronisiert wird nur auf Befehl.
- Gruppen: direkte Mitgliedschaften, verschachtelte werden nicht aufgelöst.
- OpenID Connect: Authorization Code Flow mit PKCE S256 und genau einer
  HTTPS-Rückadresse. SAML: signierte Anfragen, signierte Antworten
  (RSA-SHA256); Metadaten der Anwendung liest die Konsole nicht ein.
- Neue Vertrauensstellungen sind deaktiviert. Ändern lassen sich nur solche, die
  diese Konsole angelegt hat; andere zeigt sie nur an. Löschen, Rollen, Mapper
  und Zertifikatswechsel gehören in die Webverwaltung.
- Bricht die Verbindung nach einer Änderung ab, kann diese trotzdem gelten:
  erst aktualisieren, dann wiederholen.

## Mehrstufige Authentifizierung

Die Konsole legt für die Anwendung einen eigenen Anmeldeablauf an: Kennwort,
danach ein registrierter Faktor, sonst Ablehnung. Den Ablauf des Bereichs
verändert sie nicht. Vor dem Aktivieren prüft sie, ob alles unverändert ist.

1. In der Webverwaltung die OTP-Richtlinie auf TOTP prüfen und die
   Registrierung (Configure OTP, WebAuthn Register) freigeben.
2. Testbenutzer ihren Faktor unter Aufsicht registrieren lassen.
   `Registrierte Faktoren eines Benutzers...` zeigt die Anzahl.
3. Vertrauensstellung deaktivieren, `Methoden bearbeiten...`, wieder aktivieren.
4. Testen: richtiger, falscher und fehlender Faktor, bestehende Sitzungen,
   Wiederherstellung.

Der Schutz gilt nur für diesen Client. Wer sich an einer anderen Anwendung oder
der Kontoverwaltung nur mit Kennwort anmelden kann, kann dort womöglich einen
eigenen Faktor registrieren. Alte Sitzungen und Token laufen weiter. Direct
Grants, Device Flow, CIBA, Token Exchange und SAML ECP lehnt die Konsole bei
geschützten Anwendungen ab; bei anderen Clients müssen Sie selbst prüfen.

## Windows-Anmeldung mit privacyIDEA (Testbetrieb)

Ein Einmalkennwort aus FreeIPA gilt über eine Vertrauensstellung nicht für die
Windows-Anmeldung an der Domäne. Diesen Weg deckt privacyIDEA mit seinem
[Anmeldeanbieter für Windows](https://github.com/privacyidea/privacyidea-credential-provider)
(Version 3.8) ab: privacyIDEA prüft den Code, Windows weiter das Kennwort.

**Server:** `Windows-Anmeldung > privacyIDEA-Server > privacyIDEA einrichten...` baut
Version 3.14 aus dem festgelegten Commit
`31db0ecd87bbbb00b7ca43bd70d4a7f4fb846842` und startet sie mit MariaDB 10.11 und
Caddy 2. Nötig sind Docker 24, Compose 2.24, Internetzugang und eine abgeglichene
Uhr. Datenbank und `/var/lib/ice2k/identity/privacyidea` gehören zusammen in die
Sicherung; ohne die Schlüssel sind die Token verloren.

**In der Weboberfläche:** LDAPS-Resolver (eigene CA: `/certs/ca.crt`), einen
eigenen Bereich nur für diesen Test, TOTP-Token. `otppin=none` nur dort, keine
Ausnahmen `passOnNoToken` oder `passOnNoUser`.

**Testcomputer:**

1. `privacyIDEA-Server angeben...` und `privacyIDEA prüfen...` mit drei Testkonten.
   Das Ergebnis gilt 15 Minuten; nur so lange gibt es die übrigen Dateien.
2. `Profil zur Wiederherstellung speichern...` und ohne Netz ausprobieren.
3. Anmeldeanbieter installieren und das Testprofil einspielen; andere
   Anmeldewege bleiben sichtbar. Dem Zertifikat muss der Computer vertrauen.
4. Anmelden, Sperren, Remotedesktop mit NLA, falsches Kennwort, falscher Code und
   Ausfall des Servers testen. Erst dann das Profil zum Erzwingen.

**Startskript statt Handarbeit:** `Startskript erstellen...` erzeugt eine `.cmd` für
genau einen Computer (Windows 10/11, AMD64). Sie prüft Computername, Domäne,
Prüfsumme und Signatur des MSI-Pakets, installiert nur neu und erzwingt nichts.
In `gpmc` ein neues Gruppenrichtlinienobjekt anlegen, unter Computerkonfiguration,
Windows-Einstellungen, Skripts, Starten einfügen und nur mit einer Test-OU
verknüpfen. Protokoll: `C:\Windows\Logs\ice2k-privacyidea-pilot.log`.

Nicht geschützt sind Kerberos, NTLM, SMB, LDAP und Dienstkonten. Nicht auf
Domänencontrollern oder im Produktivbetrieb einsetzen.

## Tests

`make test` prüft API-Aufrufe, Anmeldeabläufe, Profile und die Einrichtung mit
nachgebildeten Antworten; die Oberfläche ist mit einem nachgebildeten Keycloak
durchgespielt. Offen: echtes Keycloak, LDAPS, Anmeldung mit SAML/OIDC, zweiter
Faktor, privacyIDEA und Windows.

## English

Console for federation services laid out like `adfs.msc`; the interface is
German. The federation server is Keycloak: SAML 2.0 and OpenID Connect, no
WS-Federation. The console connects with a confidential service-account client
(minimal `realm-management` roles), whose secret is never stored. Setup wizards
deploy Keycloak or privacyIDEA with Docker Compose on this server. New relying
party trusts start disabled, and only trusts created here can be changed. The
Windows logon part is a pilot for a single test computer; it does not protect
Kerberos, NTLM, SMB or LDAP. See `docs/handbuch/manual-en.pdf`. Not yet tested
against a live Keycloak, privacyIDEA or Windows client.
