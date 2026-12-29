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
  Installing the management package alone does not provision any server,
  enroll a host or change existing system identity settings. Use the explicit
  Setup / Trust assistant below.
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

## Setup / Trust assistant / Einrichtungs- und Trust-Assistent

Open **Einrichtung / Trust (Setup / Trust)** without an existing IPA login.
Select a dedicated fresh RPM-based IPA server (check the distribution's
current IPA server packages, e.g. RHEL-compatible supported release), and the
Samba AD **forest root** DC (4.25 test baseline). Enter distinct, non-overlapping
DNS domains, both FQDNs, an ordinary SSH account with sudo on the selected
host, and an authorized native IPA trust administrator. The terminal must be
available via x-terminal-emulator. Verify each SSH host key out of band and
add it to known_hosts before proceeding; unknown/changed keys are refused.

1. Inspect the fresh server, OS, DNS and time. Confirm dedicated VM, static
   network, DNS A/PTR records, NTP, backup/snapshot, firewall plan, no
   existing AD membership/IPA/SSSD/Samba or directory data.
2. Install: the preview shows native interactive dnf and ipa-server-install
   (integrated DNS optional); type the target FQDN to start. Enter secrets
   only at the remote terminal's hidden prompts. Review the native installer
   questions; do not install on a Samba DC or existing identity server.
3. Prepare the IPA trust controller with ipa-server-trust-ad/samba-client
   and ipa-adtrust-install. This is a separate confirmation and can change
   IPA services. Check status and the native installer's DNS instructions.
4. Configure **bidirectional DNS conditional forwarding or delegation**
   and required firewall ports separately, including Kerberos, LDAP/CLDAP,
   DNS, SMB/RPC and time. Restrict to required peers; do not expose DC/IPA
   to the Internet. Check DNS on both hosts using the two preflight steps
   (IPv4 A and SRV records); check PTR, IPv6 where used, connectivity, time,
   NetBIOS uniqueness, forest root, AD/Samba version and compatible ID ranges
   manually. The assistant does not touch either DNS server or firewall.
5. On the Samba forest-root DC, preview and confirm the one-way forest trust
   (incoming from Samba, IPA trusts AD, AD users can access IPA resources).
   Uses samba-tool domain trust create with --type=forest, --direction=incoming,
   --create-location=both and native IPA credentials prompted by Samba.
   FreeIPA 4.8 release notes document Samba-initiated trusts; actual Samba
   4.25 and target IPA versions, functional levels, credentials, ID ranges,
   SID filtering and authorization need lab qualification before production.
   No automatic retry or alternative weaker trust. If creation only partially
   succeeds, inspect both sides; do not rerun or delete blindly.
6. If needed, separately fetch IPA trusted domains using the native command.
   Verify trust/ranges on IPA, check Samba trust list/show, test id/getent for
   an AD pilot user, then restricted access to an enrolled Linux test host.
   Check denial for unauthorized users. Configure external group mapping and
   HBAC separately; no blanket access rule, no automatic POSIX ID conversion.
   IPA verify uses a temporary remote Kerberos cache removed on exit.
   End SSH session and refresh trust inventory in ipamgr.

The wizard executes reviewed steps in a visible SSH terminal with strict host
key checking, no agent/X11 forwarding or password storage. It stops on
command failure; it cannot detect all partial remote changes, validate
network policy, create/remove DNS delegations, or certify interoperability.
There is no automatic trust removal, rollback, or client enrollment: use
native tools with backup and a recovery plan. Do not copy passwords into
command arguments. The ordinary GUI is unchanged and remains unprivileged.

## Functions / Funktionen

- Native IPA users: list/search, create without initial password
  (set initial credentials separately using authorized IPA tools).
- Groups: list/search, create, add/remove native users in non-protected
  groups. No user or group deletion. Current account and built-in
  administrators are protected against selected operations; this is not
  a complete privilege analysis of arbitrary custom groups.
- Hosts, HBAC, sudo rules and existing forest trusts: inventory/search.
  These lists are read-only; trust creation uses the separate Setup / Trust
  assistant. Advanced editing, replicas, host enrollment and certificate/DNS
  administration stay in the IPA tools. Empty results may reflect RBAC; truncation is displayed.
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
For Windows sign-in without smart cards, the existing adfs console offers
a separate on-premises privacyIDEA TOTP pilot with Windows Credential Provider
configuration export and read-only AD LDAP resolver configured in its web UI.
See ../adfs/README.md; production rollout and native client tests remain open. Client-side MFA does not
change the AD KDC or protect independent LDAP/SMB/Kerberos paths. Test
provider filtering, recovery, offline and RDP behavior, and licensing.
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

- https://www.freeipa.org/page/Releases/4.8.0
- https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/10/html/installing_trust_between_idm_and_ad/setting-up-a-trust
- https://github.com/privacyidea/privacyidea-credential-provider

## Local container installation / Lokale Container-Einrichtung (DE/EN)

**DE:** Im Server-Manager nach Rolleninstallation oder in ipamgr **Lokalen
IPA-Server einrichten** öffnen. Der Assistent fragt mit i2ksudo nach
Administratorberechtigung. **Laufzeit prüfen / installieren** prüft rootful
Podman und fragt bei fehlendem Paket ausdrücklich vor APT-Installation aus
den konfigurierten Debian-Quellen. Der FreeIPA-Server stammt aus dem
offiziellen FreeIPA-Container (AlmaLinux 9 als Vorgabe; Basisimage wählbar).
Podman ist daemonlos; das systemd-basierte Image benötigt so keine globale
Docker-Userns-/Cgroup-Umstellung. Debian 13 stellt keinen FreeIPA-Server als
natives Paket bereit.

Im Netzwerk-/DNS-Manager zuerst eine dedizierte vorhandene IPv4-Adresse
und passenden FQDN mit A/PTR konfigurieren; IPA- und AD-Domänen müssen
getrennt sein. Host-Zeit synchronisieren. Der Assistent prüft die lokale
IP, Vorwärts-/Rückwärts-Auflösung, Portkonflikte und NTP. Admin- und
Directory-Manager-Kennwort verdeckt eingeben; optional integriertes DNS
mit separatem Forwarder, keine automatisch erzeugte Reverse-Zone. Nach
Bestätigung Image laden (Digest festhalten), privaten persistenten
Datenordner unter /var/lib/ice2k/identity/freeipa erzeugen und
systemd-Quadlet-Dienst starten. Status wiederholt prüfen bis ipactl bereit
ist; dann wird die Bootstrap-Optionsdatei gelöscht. Keine Kennwörter in
Compose-Variablen oder im GUI-Protokoll. Die CA exportieren und im Browser
bzw. auf Client vertrauen; Webverwaltung öffnen und native OTP-Testkonten
einrichten. Stop/Start nur nach Bestätigung; Dienst ist für Systemstart
vorgesehen. Sichere Offline-Sicherung des Datenordners bei gestopptem
Container; kein automatisches Löschen/Upgrade. Bei Teilfehlern keine
Neuinstallation über bestehenden Daten.

Firewall-Regeln/IP/DNS-Weiterleitung selbst mit vorhandenen GUIs prüfen,
nur internes Netz. Der Container veröffentlicht IPA-Basisports, nicht
zusätzlich die für AD-Trust notwendigen breiten RPC-/SMB-Ports. Der
bisherige dedizierte RPM-/SSH-Trust-Assistent bleibt verfügbar;
Container-Trust ist gesondert zu qualifizieren. Kein automatischer
IPA-Client-Beitritt auf dem bisherigen Samba-Host. Kein Nachweis einer
Windows-Domänen-MFA: Kennwort plus OTP funktioniert bei OTP-fähigen
IPA-Anmeldeverfahren; Windows über natives IPA-Kerberos ist ein
gesonderter, upstream nicht unterstützter Integrationspfad. Native
Samba-AD-Trust-Konten bekommen dadurch kein OTP. Für Windows im isolierten
Test mit nativen IPA-Konten Kennwort+OTP, Ablehnung ohne/falsches OTP,
Replay und Offline-Anmeldung prüfen. Kein RC4-/Passwort-Fallback aktivieren.

**EN:** From Server Manager after role installation or in ipamgr open
**Deploy local IPA server**. The GUI checks rootful Podman and prompts
before installing missing packages from configured Debian APT sources
using i2ksudo. The official FreeIPA AlmaLinux 9 container is the default;
no native Debian IPA server package and no global Docker daemon changes.
Prepare an existing dedicated IPv4 address, matching forward/reverse DNS,
separate IPA and AD domains and synchronized host time using the existing
administration tools. The wizard checks those prerequisites and port
conflicts. Enter hidden admin/Directory Manager passwords and optionally
integrated DNS with an explicit forwarder. Confirm image pull, digest pin,
private persistent directory, and systemd Quadlet start. Refresh status
until ipactl is ready; bootstrap options are then deleted. Export the
public CA and use the IPA web console for native OTP enrollment. Stop/start
are explicit; boot start is configured. Back up the stopped data directory;
no automatic deletion, upgrade or overwrite of partial setups.
Keep the service on an internal network; explicitly review DNS/firewall.
AD-trust RPC/SMB ports are not published by this base deployment; the existing
dedicated RPM/SSH trust wizard remains separate. No automatic host enrollment.
Password+OTP is valid for OTP-capable IPA logins but not proof that Windows
or Samba AD trust logons require MFA. The upstream direct Windows Kerberos
integration is unsupported; test actual native IPA Windows logon including
wrong/missing OTP, reuse and offline behavior, without weak fallback.
See [official container](https://github.com/freeipa/freeipa-container) and
[Windows authentication](https://www.freeipa.org/page/Windows_authentication_against_FreeIPA).
