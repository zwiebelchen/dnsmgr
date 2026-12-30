# Verbunddienste / Federation services (Keycloak)

A standalone native desktop tool for the federation role introduced with
Server 2003 R2. It administers a **separate** Keycloak instance over its
HTTPS Admin REST API, using a service account (client credentials).
It is not a Microsoft AD FS binary/protocol replacement. SAML 2.0 and
OpenID Connect applications can use existing Samba AD or Windows AD users.
Remote administration requires no root access; only the separately authorized local deployment wizard changes the host. API credentials are
kept in the process only for the current connection.

## Install / Installation

```sh
sudo apt install python3 python3-tk ca-certificates
make
make test
python3 adfs.py
# or install into /usr/local:
sudo make install
sudo make -C ../menu install ONLY=adfs
# Debian package from the repository root:
# packaging/build-debs.sh adfs
```

The Server 2003 R2 management tools list includes the console when installed.
An installed management tool does not mean that a federation server is installed.

## Local deployment wizard / Lokaler Installationsassistent

Choose **Keycloak lokal einrichten / Deploy** in the console, or install the
federation role in Server Manager and accept its setup prompt. Existing remote
Keycloak instances remain supported. The wizard checks the local Docker CLI,
daemon and Compose V2. It offers to install missing packages through the
configured APT repositories (Debian: docker.io and docker-compose; existing
Docker CE is not replaced). Debian package installation may start services.
If Docker is installed but stopped the wizard offers to start and enable it.
No command line is required for these steps.

Select an existing dedicated IPv4 address, matching forward/reverse DNS name,
HTTPS port, pinned release tags, and a valid PEM certificate chain and matching
unencrypted private key. Optionally select the private HTTPS/LDAPS CA bundle.
DNS, certificates and firewall are prerequisites, not created automatically.
Supply a temporary administrator password. The wizard pulls the images,
pins their digests, generates a random PostgreSQL 17 password, creates a
root-private Compose deployment in /var/lib/ice2k/identity/keycloak and starts
both services. Production HTTPS only, database not published. It will not
overwrite a previous or partial deployment. Docker administrators are
root-equivalent and may inspect container environment secrets.

Use Status, Start, Stop and Open web console in the wizard. Readiness includes
a TLS-verified OIDC discovery request. In Keycloak create and test a permanent
admin and delete the temporary bootstrap administrator; then select Remove
bootstrap credentials. This removes the bootstrap environment values and
recreates Keycloak, causing a brief outage (it does not delete the account).
Back up PostgreSQL and the protected deployment files. Do not expose the admin
interface to untrusted networks. Live installation and recovery still require
testing on a Debian host.

## Alternative: existing instance / manual Compose example

Use an existing supported Keycloak server or adapt the accompanying
`compose.yaml` for Docker Compose. Review and pin supported actual Keycloak
and PostgreSQL 17 patch versions (or digests), configure DNS and TLS, and
back up the database. The example uses Keycloak's HTTPS listener directly;
no insecure HTTP, no development mode and no exposed database port.

1. Copy `.env.example` to `.env` and restrict it with `chmod 600 .env`.
   Set the hostname, specific listener address, actual pinned images, a
   strong database password and temporary bootstrap credentials. Do not
   commit this file.
2. Place the HTTPS certificate chain in `certs/tls.crt`, private key in
   `certs/tls.key`, and the issuing AD LDAPS CA certificate(s) in
   `certs/trust/`. Make the key readable by the Keycloak container user
   only (and the host administrator); mount read-only. The Keycloak trust
   directory must not contain private keys. The desktop separately trusts
   Keycloak's HTTPS certificate via its system trust store or selected CA.
3. Validate with `docker compose config --quiet`, then
   `docker compose up -d`. Restrict access to the management endpoints
   and PostgreSQL host/container network. Create permanent admin accounts,
   remove the temporary bootstrap administrator and both bootstrap
   settings from the environment, recreate the container. Store DB backups
   securely and test recovery. Docker administrators can read container
   environment variables; use a secrets manager for production where possible.
4. In Keycloak Administration Console create an application realm and a
   confidential OIDC client for the management console, e.g.
   `ice2k-admin-api`. Enable Client authentication and Service accounts
   roles, disable standard flow, direct access grants and other interactive
   flows. Grant the service account only the needed realm-management roles
   (view/manage-realm, view/manage-clients, view/manage-users); restrict further
   with fine-grained admin permissions if supported. Realm creation requires
   a separate authorized account in the master realm with create-realm
   permission; thereafter use a realm-local account. Avoid granting global
   realm-admin to a daily management service account. Rotate the secret.
5. Enter HTTPS URL (including any server base path), auth realm, service
   client ID, secret and target application realm in the desktop console.
   A private CA file can be selected. To select a different existing realm,
   disconnect and reconnect using the appropriate account. Realm creation
   is explicit; a newly created realm may require additional permissions
   before its contents can be listed.

## AD, clients and operations

- Add AD with an explicit LDAPS URL, dedicated low-privilege bind DN and
  password, and users base DN. Read-only, importing users with
  sAMAccountName/objectGUID and excluding computer objects. No scheduled
  sync is enabled by default. The AD CA and hostname must validate from
  **Keycloak**, not just the desktop. Test LDAP connectivity and login in
  the Keycloak web console. AD passwords are validated by the LDAP
  provider; the management console does not copy AD passwords.
- Optional read-only group mapper: select the LDAP provider, enter the
  groups base DN. Maps direct AD group membership as flat Keycloak
  groups, does not remove Keycloak groups on sync. Nested group inheritance,
  role/claim mapping, LDAP mapper modification and group synchronization
  are managed in Keycloak itself. Confirm full or changed-user sync
  explicitly in the console.
- Add an OIDC application with an exact HTTPS callback, authorization code
  flow and PKCE S256 (public browser client or confidential server client);
  password/implicit flows and wildcard redirects are not enabled. For
  confidential applications, reveal the secret only when needed.
- Add SAML 2.0 with SP entity ID, precise HTTPS ACS, and the SP's **public**
  PEM signing certificate. Requires signed AuthnRequests; Keycloak signs
  responses and assertions using RSA-SHA256. Configure the relying party
  with the realm descriptor and check certificate rollover. The UI does
  not import SP metadata automatically.
- New application clients start disabled. Verify redirect, scopes, group
  claims, authentication/MFA policies and certificates before enabling.
  Existing or built-in Keycloak clients are listed, not modified. Only
  console-created clients (tagged `ice2k.managed`) may be enabled/disabled
  or have their secret viewed; no destructive delete operation.
- Copy the OIDC discovery or SAML descriptor URL; use the web console for
  advanced settings, role mappings, token policies, certificate rotation
  and auditing. The MFA tab manages the scoped pilot below. Do not use the management client secret in applications.
- All requests have TLS verification (custom CA optional), no redirects,
  no password grant, no automated write retries. An HTTP/network error
  after a write does not prove it failed: refresh before retrying.

## MFA for applications / MFA für Anwendungen

The **MFA / Zweifaktor** tab supports an explicit per-application pilot
on Keycloak with native AD federation via LDAPS. Use a supported Keycloak
26.x release with the conditional subflows and authenticators described in
its server admin guide (validate the exact release before rollout).
No global browser flow alteration, no master realm, no AD writes.

1. Create a test OIDC or SAML application using this console; keep it
   disabled (or explicitly disable an existing managed test application).
   Prepare a separate verified administrator/recovery path, backup and
   maintenance window. Restrict the target app, use least-privilege
   service-account rights for realm authentication configuration, clients
   and user credential metadata. Do not assign global realm-admin.
2. In Keycloak Admin check TOTP realm policy (not HOTP) and enabled
   Configure OTP / WebAuthn Register actions as appropriate; inspect
   WebAuthn relying party ID/origin, TLS and allowed authenticators. In
   a controlled enrollment session, verify the person's identity out of
   band; enroll and test the pilot's authenticator using Keycloak's
   account console. The MFA tab counts registered OTP and WebAuthn
   credentials for an exact existing username, not seeds or key material.
   OTP counts do not distinguish legacy HOTP from TOTP.
3. Choose TOTP, WebAuthn (second factor, not passwordless), or TOTP OR
   WebAuthn. Type the selected client ID, affirm enrollment/recovery
   and bypass/enrollment review. A dedicated native browser flow is
   installed and verified before binding to the selected client. The
   flow always asks for username/password and then a conditional factor
   subflow for a configured credential; a separate deny subflow checks
   that the factor subflow actually succeeded. A missing factor is
   intended to deny access rather than prompt enrollment on this protected
   application. There are no Cookie, Kerberos/SPNEGO or IdP redirect
   alternatives in this flow. For either mode, either enrolled factor
   can satisfy the second step. Password+WebAuthn is not smart-card logon.
4. Verify policy, activate only the reviewed test client using the
   Applications tab. Enable revalidates the tagged flow shape, conditional
   denial, browser binding, and grant restrictions. A partially created
   flow is never bound and will require inspection in the native console.
   No automatic deletion or downgrade. For a method change disable the
   app first; previously configured managed flows are retained.
5. Test a valid password and factor, wrong password/OTP, missing factor,
   WebAuthn wrong origin/credential, an already existing SSO session,
   recovery, alternative login routes and actual application authorization.
   Test OIDC password, implicit, device, CIBA and client credentials denial,
   SAML ECP denial, and external token exchange and audience checks
   across *all* applicable clients. Test the Keycloak account portal and
   reset/enrollment pathways separately: this pilot does NOT prevent
   password-only enrollment in other clients/portals if those are left
   accessible. Restrict those paths before production use. Disable the
   app and revoke existing Keycloak and application sessions/tokens as
   appropriate; older refresh/offline tokens or SP sessions can persist.
   Audit enrollment/recovery and make sure no direct backend route avoids
   MFA. Use a separate realm if required to isolate application access.
6. In case of failure leave the application disabled, inspect Keycloak
   Admin and restore only from reviewed backup/configuration. No automatic
   reconfiguration of realm default flows, admin console, required actions,
   MFA reset, or user credential deletion. The API tests mock Keycloak
   Admin REST; actual TOTP/WebAuthn login, denial and backend enforcement
   are outstanding integration tests.

This is MFA for browser federation only. Native Windows interactive login
without smart cards is a separate privacyIDEA Windows Credential
Provider pilot (see below); this work does not change Samba AD Kerberos, SMB or LDAP.
A client credential provider can protect local/RDP interactive logon, but
not every possible AD authentication path. See the roadmap.

## Scope / Grenzen

This provides modern application federation, not AD forest trust
(`domadmin`), Microsoft WS-Federation/WS-Trust, an AD FS migration utility,
Windows Integrated Authentication, or domain-controller replication. The
backend is separately maintained Keycloak; the package does not deploy it.
The Python unit tests use mocked responses. Real LDAPS, SAML/OIDC login,
permissions and interoperability must be tested on a lab Keycloak and AD
before enabling this role in production.

Official references:
- https://www.keycloak.org/docs/latest/server_admin/
- https://www.keycloak.org/docs-api/latest/rest-api/
- https://www.keycloak.org/server/containers
- https://www.keycloak.org/server/configuration-production
- https://www.keycloak.org/server/keycloak-truststore

- https://www.keycloak.org/docs/latest/server_admin/#_authentication
- https://www.keycloak.org/securing-apps/token-exchange


## Windows-Anmeldung / Windows logon (privacyIDEA-Pilot, ohne Smartcards)

FreeIPA bleibt die primäre Verwaltung für IPA-eigene OTP-Konten. Eine
Vertrauensstellung macht diese OTP-Pflicht jedoch nicht für Samba-AD/Kerberos,
NTLM oder Windows-Domänenanmeldungen wirksam. Die direkte Windows-Kerberos-
Anbindung an FreeIPA ist upstream ausdrücklich nicht unterstützt; sie ersetzt
keinen AD-Domänencontroller.

Für native **interaktive** Windows-Anmeldungen gibt es in `adfs` das Register
**Windows-Anmeldung / Logon**. Der Linux-Server nutzt einen vorhandenen oder per integriertem Assistenten
bereitgestellten privacyIDEA-Dienst; der Windows-Client braucht den privacyIDEA Credential
Provider mit Filter (Konfigurationsschema v3.8.0.0). Das ist keine neue
Domänen-Authentifizierungsmethode: Der Provider prüft den separaten TOTP-Faktor,
Windows prüft weiterhin das AD-Kennwort. Smartcards werden nicht benötigt.

### Lokale Server-Einrichtung / Local server setup

**privacyIDEA lokal einrichten / Deploy** im selben Register bietet:
- Erkennung der Docker-Engine und Compose v2; nach Zustimmung APT-Installation
  der fehlenden Pakete (auch Git/OpenSSL), danach ggf. Docker starten/aktivieren.
  Docker 24+ und Compose 2.24+ erforderlich.
- Vorhandene dedizierte IPv4-Adresse, FQDN mit passendem A/PTR, synchronisierte
  Hostzeit, HTTPS-Port, PEM-Zertifikat mit Kette und privater Schlüssel,
  optionales CA-Bündel, Bootstrap-Admin und Kennwort.
- Bau des offiziellen privacyIDEA-Release 3.14 aus dem festgelegten Commit
  `31db0ecd87bbbb00b7ca43bd70d4a7f4fb846842` (kein inoffizielles fertiges Image).
  Internetzugang zu GitHub, Image-Registries und Build-Abhängigkeiten, Zeit und
  ausreichend Speicher erforderlich. Build-Abhängigkeiten/Base-Images werden
  upstream bestimmt; der Build ist nicht bitreproduzierbar.
- MariaDB 10.11 und Caddy 2 per Digest, separate Init/Web/Cron-Rollen.
  Nur die gewählte HTTPS-Adresse wird veröffentlicht; kein DB-/HTTP-Port.
  Keine Firewall-Änderung; Docker-Portfreigaben explizit im Netz begrenzen.
- Status (verifiziertes HTTPS-Health-Endpunkt), Start, Stopp, Webportal.
  Dauerhaften Administrator separat anlegen und testen, Bootstrap-Konto in
  Webverwaltung löschen und erst dann Bootstrap-Daten im Assistenten entfernen.
- LDAP/LDAPS-Resolver, Realm, TOTP-Enrollment und Policies im Webportal
  konfigurieren. Optionales CA-Bündel wird als /certs/ca.crt für den Resolver
  bereitgestellt; nie Zertifikatsprüfung abschalten.
- Datenbank (konsistenter MariaDB-Dump) und alle Dateien/Schlüssel unter
  /var/lib/ice2k/identity/privacyidea gemeinsam sicher aufbewahren. Ohne
  Schlüssel sind Token nicht wiederherstellbar. Kein automatisches Backup,
  Upgrade, Entfernen oder Überschreiben bereits existierender Teilinstallation.
  Realer Docker-Build, Start, LDAPS und Windows-Logon noch nicht getestet.

English: use the **Deploy** button in the Windows logon tab. The wizard asks
before installing missing packages from configured APT repositories or enabling
Docker. Requires Docker 24+, Compose 2.24+, Git, OpenSSL, synchronized host
time, matching forward/reverse DNS, an existing dedicated IPv4 and a trusted
PEM certificate/key. Builds official privacyIDEA 3.14 from the pinned commit
above, requiring internet, disk space and time; upstream build dependencies
are not fully reproducible. MariaDB 10.11 and Caddy 2 are pinned by digest.
Only TLS is published, no database or cleartext HTTP port. Restrict the
published port in your network. Check HTTPS status, create/test a permanent
admin and delete the bootstrap account via the web UI before removing
bootstrap credentials. Configure LDAPS/TOTP/realm/policies in that UI
(optional CA at /certs/ca.crt). Back up a consistent MariaDB dump together
with all files/keys in the deployment directory above; no automatic backups,
upgrades or partial-deployment overwrite. Live container/AD/Windows tests pending.

### Pilot-Client

1. Einen getrennten privacyIDEA-Testdienst mit gültigem HTTPS und LDAPS zu Samba
   AD konfigurieren. Die Schaltfläche **privacyIDEA-Verwaltung** öffnet dessen
   Web-GUI. Resolver, zugeordneten dedizierten Pilot-Realm und TOTP-Enrollment
   dort einrichten. Nur in diesem isolierten Windows-Pilot-Realm `otppin=none`
   (OTP allein; AD-Kennwort bleibt Sache des Windows Providers) konfigurieren.
   Keine passOnNoToken/passOnNoUser-Ausnahmen, keine Einbindung dieses Realms
   als alleinige Authentifizierung für andere Anwendungen. Zugriff auf den
   Validierungsdienst auf Pilot-Clients beschränken. Erforderliche
   CA-Zertifikate auch im Windows-Computerspeicher vertrauen.
2. In adfs HTTPS-URL, Realm, AD-NetBIOS-Namen, ggf. CA-Datei angeben.
   **TOTP-Pilot prüfen** mit drei verschiedenen Testidentitäten: AD-Konto
   mit TOTP, AD-Konto ohne Token, nicht existierendes Konto und frischer TOTP.
   Falscher/fehlender Faktor, unregistriertes und unbekanntes Konto müssen
   abgewiesen werden; gültiges TOTP muss als TOTP-Token erkannt werden.
   Fehlversuche werden möglicherweise gezählt; keine Produktivkonten.
   Keine AD-Kennwörter, OTP- oder Token-Geheimnisse werden gespeichert.
3. Über den Download-Knopf die passende digitale Provider-Version prüfen
   und auf **einem isolierten Windows-Testclient** mit Filter installieren.
   Quellcode Apache-2.0, verteilte MSI-Version und Subscription-Bedingungen
   separat prüfen. **Recovery (.reg)** vorab exportieren und offline
   Wiederherstellung (VM-Snapshot/Registry-Rettung) praktisch testen.
   **Pilot-Profil (.reg)** exportieren und im Windows-Registry-Editor
   importieren. Es lässt alternative Credential Provider bewusst zu.
4. Lokal, Lock/Unlock, RDP mit NLA, gültige und falsche AD-Kennwörter, gültige,
   fehlende/falsche OTP, Ausfall der MFA-Verbindung, keine Token und
   offline/alternative Anmeldewege testen. Erst dann nach ausdrücklicher
   Bestätigung **Erzwingung (.reg)** für genau diesen Pilot-PC exportieren:
   Filter für lokale/Remote-Logon und Unlock, andere Provider bei CredUI
   ausdrücklich sichtbar. Nur frische Pilot-Installation, keine bestehende
   Mehrdomänen-Konfiguration. Der Recovery-Export schaltet den Filter aus;
   nicht auf produktive Clients verteilen.

**Grenze:** Der API-Pilot allein beweist weder echte Windows-MFA noch
vollständige Erzwingung; automatisches GPO-Verknüpfen, MFA-Erzwingung per GPO,
Offline-Token-Regeln und native Ende-zu-Ende-Tests fehlen. Kein Schutz von
direktem Kerberos, NTLM, SMB, LDAP, Dienstkonten oder anderen nicht vom
Credential Provider erfassten Wegen. Nicht auf DCs oder produktiven Rechnern
anwenden. Serverinstallation: siehe lokalen Assistenten oben. Keine automatischen
Modifikationen am Samba-AD oder FreeIPA.

English: FreeIPA remains the primary manager for OTP-capable IPA accounts;
its trust does not enforce OTP on native Samba-AD logons. The existing
`adfs` console offers an independent **Windows-Anmeldung / Logon** pilot
for a wizard-deployed or existing HTTPS privacyIDEA service and Windows Credential Provider
configuration schema 3.8.0.0. Configure a separate LDAPS-backed pilot realm
in the privacyIDEA web UI (button), TOTP enrollment and OTP-only policy
`otppin=none` only for this dedicated client realm, with no bypass for
unregistered or unknown users; Windows independently checks the AD password.
Use three distinct test identities, including one enrolled, one unenrolled
and one nonexistent, and a fresh OTP. The API test must reject missing/wrong
OTP and both unenrolled/unknown identities, and accept a real TOTP. It can
count failed attempts; use no production accounts. Verify the provider MSI
and its distribution/subscription terms and install it with its filter on a
single isolated test PC. Trust the CA on Windows separately. Export and test
offline recovery before importing the optional pilot .reg. Test local and
remote logon/unlock, RDP/NLA, wrong AD password, missing/wrong OTP, network
failure and recovery. Only then attest and export the enforcement .reg
for that single test PC. The filter excludes alternatives for logon/unlock;
CredUI deliberately retains alternatives. Recovery .reg disables the filter.
Optional MSI pilot deployment uses the startup-script export below. No automatic
GPO linking/enforcement, offline token management or real client test yet. Direct Kerberos/NTLM/SMB/LDAP and service accounts
are not protected by a Windows credential provider. No smartcards; no changes
to Samba AD or FreeIPA.

### GPO-MSI-Pilot (optional, kein Filterzwang / no enforced filtering)

Der Knopf **GPO-MSI-Pilot (.cmd)** ist nach einem frischen, bestandenen
HTTPS-API-Pilot verfügbar. Vorher Recovery-Datei exportieren und tatsächlich
Offline-Recovery testen, CA im Computerkontospeicher des Test-PCs vertrauen.
Nur originale, signierte privacyIDEA-Provider-Version 3.8 x64 mit geeigneter
Lizenz verwenden. MSI lokal auswählen, identische Datei auf einer
schreibgeschützten SMB-Freigabe für das Test-Computerkonto bereitstellen
(z.B. per bestehender Dateifreigabe-Verwaltung). In den Windows-Dateieigenschaften
digitale Signatur und Herausgeber prüfen; Zertifikatdetails → Fingerabdruck.
Rechnername (ein einzelner AMD64-Windows-10/11-AD-Mitgliedsclient),
AD-DNS-Domäne, UNC-MSI-Pfad, Fingerabdruck (40 Hex-Zeichen) im Assistenten
angeben. SHA-256 wird aus der ausgewählten MSI berechnet; keine Speicherung
von Anmeldedaten, kein automatischer MSI-Download oder Lizenzumgang.

1. In vorhandener Gruppenrichtlinienverwaltung `gpmc` **Gruppenrichtlinienobjekte**
   ein neues, unverknüpftes GPO anlegen.
2. Bearbeiten → Computerkonfiguration → Windows-Einstellungen →
   Skripts (Starten/Herunterfahren) → Starten → Hinzufügen → Durchsuchen.
   Exportierte CMD wählen und Kopieren nach SYSVOL bestätigen; keine Parameter.
3. Nur mit isolierter Test-OU verknüpfen; keine Domänenstamm-Verknüpfung,
   keine DCs. Neustart mit erreichbarem DC und Freigabe. Skript läuft als SYSTEM,
   prüft exakten Namen, AD-Domäne, Mitglieds-/Clientrolle und AMD64.
   Es kopiert die MSI in ein zufällig benanntes Verzeichnis unter System32,
   prüft SHA-256 und gültige Authenticode-Signatur samt festem Fingerabdruck.
   Vor und nach Installation wird ausschließlich das optionale Pilotprofil
   (Filter aus) geschrieben. Kein Neustart erzwungen, keine Änderung bestehender
   Provider-Konfiguration und keine Upgrade/Repair-Versuche.
4. Ergebnis: `C:\Windows\Logs\ice2k-privacyidea-pilot.log` (bei nicht zutreffendem
   Ziel/Bestandsinstallation keine Installationsaktion). Fehlende Freigabe,
   falscher Hash/Signatur, Installation-/Importfehler verhindern Erfolg.
   Teilinstallation am Pilot-PC kontrolliert prüfen/reparieren, nicht per GPO
   erneut überschreiben. GPO nach erfolgreichem Test entkoppeln; Entkoppeln
   deinstalliert die MSI nicht. Nur nach den vollständigen Client-Tests
   das separate Ein-Rechner-Erzwingungsprofil erwägen. Kein GPO-Filterzwang.

English: select **GPO-MSI-Pilot (.cmd)** after the API pilot. Approve the signed
vendor 3.8 x64 MSI and license, select the local file, publish the identical MSI
on a read-only SMB share available to the isolated computer account, enter one
AMD64 Windows 10/11 AD member's name and AD DNS domain, MSI UNC path and the
verified Authenticode signer thumbprint (40 hexadecimal digits, Windows file
properties). The assistant calculates the file hash. Trust the CA and test
offline recovery before starting. In existing GPMC create an unlinked GPO,
edit Computer Configuration → Windows Settings → Scripts (Startup/Shutdown)
→ Startup → Add → Browse, accept copying the CMD into SYSVOL, no parameters.
Link only to the isolated pilot OU. Startup script checks exact client/domain,
SYSTEM, workstation role, architecture, approved hash and valid signed MSI.
It installs only on a fresh machine, applies the optional profile with filter
off, never forces a restart or repairs/upgrades an existing provider. Review
C:/Windows/Logs/ice2k-privacyidea-pilot.log. Unlink the GPO after the test;
unlinking does not uninstall. Recover/uninstall incomplete installations
locally. No automatic GPO link or filter enforcement, no actual Windows run
yet. The script generator has automated tests; PowerShell and MSI behavior
must still be validated on the target Windows pilot.

References:
- https://privacyidea-credential-provider.readthedocs.io/en/v3.8.0.0/installation.html
- https://github.com/privacyidea/privacyidea-credential-provider/blob/v3.8.0.0/WiXSetup/Product.wxs
- https://www.freeipa.org/page/Windows_authentication_against_FreeIPA
- https://privacyidea.readthedocs.io/en/stable/installation/index.html
- https://privacyidea-credential-provider.readthedocs.io/en/v3.8.0.0/configuration.html
- https://github.com/privacyidea/privacyidea-credential-provider
