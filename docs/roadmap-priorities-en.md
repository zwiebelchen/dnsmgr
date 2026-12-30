# Current priorities through Server 2025

29 December 2026. This is the prioritized subset requested by the project
owner. Stable item numbers and the entire backlog are in the
[main roadmap](roadmap.md). Item 1 (regular additional DC demotion) is
implemented and tested with two Samba servers; Windows clients are outstanding.

| Priority | Item | Scope |
|---:|---:|---|
| 1 | 16 | RD Gateway and connection broker: extend RemoteApp/RAIL/Web Access with validated TLS, destination authorization, session directory, reconnection, farms; **pilot implemented:** rdgateway, OIDC, persistent farm affinity, drain, RAIL SSH inventory; live Windows/RAIL/Keycloak testing and native Broker redirection outstanding |
| 2 | 17 | Failover cluster management: service-specific HA; Keepalived for VIPs, Pacemaker/Corosync for resources and fencing, reuse Proxmox and native service HA. **Extended:** clustermgr (APT, 2–16 nodes, QNetd/ffsplit, IPMI fencing, VIP/selected services, order/colocation, Keepalived); live tests and further service profiles outstanding |
| 3 | 31 | Samba 4.25+ (Debian 13 backports), SMB3 encryption, multichannel and file HA with CTDB + OCFS2/O2CB on shared storage; alternative Pacemaker/DRBD single-primary; CA/persistent handles subject to backend/version. **Implemented:** Computer Management / Shared Folders, APT preview, validated SMB3 policy, experimental CA, O2CB/CTDB wizard and mount guard; live acceptance outstanding; **CTDB on O2CB blocked** (no cluster-wide fcntl locks), DLM stack open |
| 4 | 32 | Container management **implemented (base):** Admin Center engine setup, Docker/Podman inventory/create/start/stop/logs, images/volumes/networks, managed Docker Compose; no LXC/rootless/orchestration, live acceptance outstanding |
| 5 | 34 | DRBD status, synchronization, single-primary, quorum/fencing and cluster resources; no dual-primary  **Implemented:** Disk Management / Storage Replica, version/quorum checks, local LV config, metadata, Secondary and disabled Pacemaker clone; initial sync, mount/service chain and live acceptance outstanding |
| 6 | 38 | Rolling cluster upgrades **implemented (base):** clustermgr local node, persistent standby, projected quorum/drain checks, APT preview/update, explicit reboot and rejoin; no distribution upgrade, automatic continuation or live acceptance |
| 7 | 39 | JIT/PAM **local pilot implemented:** Admin Center local users, scoped sudo tasks 5–120 minutes, validation/approval/audit/revocation; AD TTL/bastion forest, central workflow and live acceptance outstanding |
| 8 | 40 | Extend the existing Cockpit-based Admin Center for clusters, RemoteApp, containers, storage and multi-server administration  **Implemented:** selected-host cluster/SMB workers with confirmation, DRBD status, Docker/Podman start/stop, Compose and gateway/broker inventory; live multi-host acceptance outstanding |
| 9 | 41 | Storage Migration Service **Linux/Samba pilot implemented:** Admin Center files/shares, read-only SSH/rrsync authorization, pinned host key, inventory/preview, private staging, ACL/xattr/IDs, comparison; no automatic cutover/native Windows SMB transfer, live acceptance outstanding |
| 10 | 57 | NVMe-oF/SAN **initiator base implemented:** diskmgmt/compmgmt TCP/RDMA discovery and single connection, FC inventory, native multipath/ANA and health, namespace protection; WAC inventory; no TLS/DH-CHAP setup, persistence, array provisioning or live acceptance |

Other packages remain in the backlog, including item 2 (enterprise CA
templates, remote enrollment and AD publication). The existing OpenSSL CA
remains useful; validated TLS is still part of item 16. Small prerequisites
may be brought forward where needed. Each implemented feature needs tests,
German and English manuals including PDFs, and its own commit.

See the [HA target architecture and service-specific acceptance criteria](ha-plan-en.md).

Additional early item: [ipamgr](../ipamgr/README.md) manages an existing
separate FreeIPA realm with Kerberos/RPC, native users/groups, host/HBAC/
sudo/trust inventory, guarded OTP pilot, SSH setup wizard for dedicated IPA
servers and Samba-initiated one-way forest trusts. Real IPA testing pending.
Keycloak application MFA (TOTP, WebAuthn or either, per-client verified flow)
is implemented; real login tests pending. A separate privacyIDEA TOTP Windows
Credential Provider pilot in adfs now verifies the API and exports profiles;
local privacyIDEA 3.14 container setup wizard implemented; optional signed/hash-verified MSI pilot through
existing GPMC startup scripts implemented; live container and Windows tests remain open.
No automatic linking or GPO filter enforcement. Smart cards deferred; no claim that an IPA trust or web MFA secures native AD logon.
The agreed numbered sequence is unchanged.

Next round: item 22 begins with native IPv4 ping-check in DHCP Management (Kea 3.x; live acceptance pending), and native DHCPv4 HA pilot (hot-standby/load-balancing, mutual TLS, per-host staged setup and maintenance), both live acceptance pending. DHCPv6 base scopes, prefix delegation, DUID reservations, options and guarded service setup are implemented in dhcpmgr; real client validation remains open. AD recovery wizard in ntbackup restores native Samba domain archives to an isolated directory; live cutover and recovery lab test pending.


Item 21: integrated Server Manager IPAM (2012+ profile) implemented:
IPv4/IPv6 address spaces, local/SSH Kea snapshots including paged live
leases or explicitly approximate file history, authorized DNS AXFR or
targeted PTR/forward queries, documented static/planned/excluded addresses,
per-source pool usage, review flags and CSV. No changes to DNS/DHCP, no
automatic allocation, private per-operator database rather than shared
multi-user/VRF IPAM. Live Kea/DNS/SSH and desktop tests pending.

Item 11: native Samba AD fine-grained password policies (PSOs) implemented
in existing dsadmin (2008+ profile and actual domain functional level).
Explicit settings, user/global security group assignment and removal,
Samba resultant policy, guarded deletion and local readback. C++ model
tests passed; FOX GUI build and live AD/Windows tests outstanding.

Items 14/29: managed service accounts in existing dsadmin. Standalone
MSAs (2008 R2) are inventory-only; the verified Samba 4.25 native
service-account CLI creates group MSAs, not standalone MSAs. From the
2012 profile and actual domain/forest level 2012 on a verified writable DC, native gMSA creation,
DNS hostname modification, restricted password-retrieval trustee
management, verified deletion and first KDS root-key creation (no
backdating, minimum ten-hour wait and separate replication check).
No credential material, automatic service enrollment, SPN writing or
dMSA. Model tests passed; FOX build and real Windows/Linux service
acceptance outstanding.


Item 10: native Samba RODC join in existing dcpromo, 2008+ profile
and conservative 2008+ forest/domain/lowest DC levels, verified writable
source, Kerberos authentication, optional existing site, local role
verification, read-only SYSVOL/NETLOGON and receiver setup. Direct PRP
allow/deny management on a writable DC in dsadmin, protected default
denies, single-value authenticated LDAP writes and readback. No password
preload, cache/usage inspection, staged RODC or RODC demotion. Model
tests passed; FOX build and real Samba/Windows replication and offline
logon acceptance pending.


Items 3/54: AD schema inventory and functional-level management in
existing domadmin. Native Samba 4.25 capabilities: schema search and
upgrades through 2019, separate local DC capability (smb.conf validation,
backup and local service restart), forest/domain preparation, DFL/FFL
through 2016. Root, profile gate, single-domain forest (up to 32 writable
DCs), Kerberos machine-account peer inventory, DRS partition health,
local dbcheck without fix, FSMO gates, explicit verified-backup/hostname
confirmation, fresh preflight, single native action and local readback.
Pending marker on failure; no rollback, arbitrary schema changes,
RODC/multi-domain writes, automatic peer restart or 2025 level. Model and
helper packaging tests passed; FOX build and Samba live acceptance open.
