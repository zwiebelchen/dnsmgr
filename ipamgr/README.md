# Linux Identity Management / Linux-Identitätsverwaltung (FreeIPA)

FreeIPA is a separate Linux identity/policy realm (LDAP/389 DS, Kerberos,
DNS, CA, HBAC, sudo and authentication methods). Samba AD remains the
Windows domain and retains its own DNS, computer accounts, GPOs and
SMB authorization. Keycloak handles web application federation.
FreeIPA is not another Samba DC and cannot add OTP to AD trust users.
See also the German/English handbook.

## Installation and deployment / Einrichtung

- Deploy a separate IPA server on a distribution with supported IPA server
  packages (e.g. Fedora / RHEL-compatible IdM distribution after checking
  its package/support matrix). Use a separate DNS domain, e.g.
  `ipa.example.org`, when AD owns `ad.example.org`; independent FQDNs,
  bidirectional DNS resolution, accurate time, TLS CA, firewall, backups.
  Do not install FreeIPA on an existing AD DC, do not overwrite BIND, SSSD,
  winbind, Kerberos, PAM, DNS or existing machine membership.
- Debian 13 provides the FreeIPA client and Python API. On a dedicated
  already-enrolled IPA administration workstation (or a desktop on an
  IPA server), install `ice2k-ipamgr` or build this directory with
  `make && make test && sudo make install`. For a new dedicated client follow
  the distribution's FreeIPA client-enrollment documentation first.
  This program and its package do not install the IPA server, enroll
  the host, create a trust or modify existing system identity settings.
- Replace the example principal in `kinit ipaoperator@IPA.EXAMPLE.ORG`
  with an authorized native IPA administration account. Use `klist`
  to check the ticket and run `ipamgr --lang de` or `ipamgr --lang en`
  as the ordinary user in that ticket's context, **not root**.
  The native IPA Python client uses the configured IPA CA and RPC over
  HTTPS with Kerberos. No password dialog, OTP seed storage or custom URL.
  End the management session and follow local Kerberos credential-cache
  policy when done. Do not share administrator ccaches.
- Select Connect, inspect configured server/realm and authenticated
  native user. The server enforces RBAC. The tool rejects an identity
  change between requests and does not retry failed writes automatically.
  In the server manager, Linux identity management is an extension
  available independently of Windows version; the menu entry installs
  only the console. Use the existing IPA web console for advanced work.

## Functions / Funktionen

- Native IPA users: list/search, create without initial password
  (set initial credentials separately using authorized IPA tools).
- Groups: list/search, create, add/remove native users in non-protected
  groups. No user or group deletion. Current account and built-in
  administrators are protected against selected operations; this is not
  a complete privilege analysis of arbitrary custom groups.
- Hosts, HBAC, sudo rules and existing forest trusts: inventory/search.
  These lists are read-only; advanced editing, trust establishment,
  replicas, host enrollment and certificate/DNS administration stay in
  the IPA tools. Empty results may reflect RBAC; truncation is displayed.
  Verify actual trust compatibility with Samba AD and Windows AD in a lab.
- OTP inventory by native username: metadata and effective configured
  authentication types; never shows raw OTP secrets, keys or provisioning
  URIs. Enroll tokens through the official IPA web console.

## Controlled native IPA OTP pilot / Kontrollierter OTP-Pilot

Do not use a production administrator as the first pilot. A second,
independent tested recovery administrator and current backups are required.

1. Choose a native test user in the OTP tab; inspect the configured
   authentication types. Use **OTP vorbereiten / Prepare OTP** to permit
   password and native OTP together. Password-only authentication remains
   possible at this stage. Existing methods other than password/OTP are
   not overwritten; OTP-only users are not downgraded.
2. As the affected user, use the IPA web console to register a token
   (TOTP/HOTP); test with an OTP-capable client (e.g. interactive
   `kinit` using the test user's ticket context and both factors).
   Do not copy enrollment URIs, seeds or codes to the manager or logs.
   Test password and token recovery and the independent admin access.
3. Refresh the OTP inventory. **OTP verpflichtend / Require OTP** is
   permitted only for a native pilot with password+OTP policy, an active
   token visible to the administrator, typed user confirmation and
   attestation of successful OTP login and separate recovery access.
   The current administrator, the built-in admin and known privileged
   group members are excluded. The tool sets only the user authentication
   type and verifies the returned policy; no realm-wide changes.
4. Test a new Kerberos ticket with both factors, then test that password
   alone fails, including relevant enrolled client/PAM services. Test LDAP
   simple binds separately: deployment-wide EnforceLDAPOTP and token
   availability affect LDAP enforcement; this tool does not change it.
   Existing tickets/sessions may remain valid. Manage recovery through
   the independently authorized IPA administrator; do not blindly
   repeat a failed or timed-out change. Advanced recovery and policy
   changes remain in the native management tools.

## AD MFA scope / AD-MFA

An IPA/AD forest trust is useful for Linux access by AD users, not
native OTP enforcement for AD trust users. Keep Windows workstations,
GPOs and SMB member servers in Samba AD. Applications using Keycloak
with a read-only LDAPS provider can require OTP or WebAuthn in their
browser authentication flow; enforce the flow, pre-enroll factors
securely, test bypasses, recovery and direct backend access. Keycloak
does not enforce MFA on unrelated Kerberos, LDAP, SMB or Windows logon.
For native Windows sign-in, smart card/PKINIT with validated certificate
mapping and trusted CA/DC certificates is the separate candidate
(require smartcard for pilot users only after recovery tests).
Samba 4.25 is the intended stable test series. Do not claim Windows
Hello for Business or Entra ID protocol parity. VPN/RADIUS and SSH
require their corresponding MFA mechanism at their own entry points.
No MFA integration changes in AD, Keycloak, OpenSSH or PAM are made here.

## Tests and limitations / Tests und Grenzen

`make test` exercises the allowlisted API, identity guard, projection
of safe metadata, group operations and OTP preconditions with a mocked
FreeIPA server. `make` checks Python syntax. Real IPA API, RBAC, native OTP
Kerberos login, mixed policy behavior and trust integration require lab
validation before production use.

References:
- https://freeipa.readthedocs.io/en/latest/api/basic_usage.html
- https://freeipa.readthedocs.io/en/ipa-4-12/api/user_management.html
- https://packages.debian.org/trixie/freeipa-client
- https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/10/html/accessing_identity_management_services/logging-in-to-the-identity-management-web-ui-using-one-time-passwords
- https://www.freeipa.org/page/Active_Directory_trust_setup.html
- https://wiki.samba.org/index.php/Samba_AD_Smart_Card_Login
- https://www.keycloak.org/docs/latest/server_admin/
- https://learn.microsoft.com/en-us/troubleshoot/windows-server/windows-security/enabling-smart-card-logon-third-party-certification-authorities
