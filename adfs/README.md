# Verbunddienste / Federation services (Keycloak)

A standalone native desktop tool for the federation role introduced with
Server 2003 R2. It administers a **separate** Keycloak instance over its
HTTPS Admin REST API, using a service account (client credentials).
It is not a Microsoft AD FS binary/protocol replacement. SAML 2.0 and
OpenID Connect applications can use existing Samba AD or Windows AD users.
No root access, no local server configuration changes; credentials are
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

## Deploy Keycloak separately / Keycloak separat bereitstellen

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
  advanced settings, role mappings, token policies, certificate rotation,
  auditing and MFA. Do not use the management client secret in applications.
- All requests have TLS verification (custom CA optional), no redirects,
  no password grant, no automated write retries. An HTTP/network error
  after a write does not prove it failed: refresh before retrying.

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
