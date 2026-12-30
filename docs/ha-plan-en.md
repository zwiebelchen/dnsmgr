# High availability (HA) target architecture

Planning status 29 December 2026; first Pacemaker pilot implemented in clustermgr. Related to
[roadmap items 16, 17, 31, 32, 34, 38, 40, 41 and 57](roadmap.md).
The existing server management suite should administer proven Linux
mechanisms, not reimplement cluster decision-making.

## Principles

- **Keepalived/VRRP** provides a virtual IP (VIP); health checks must test
  the actual service. A VIP does not replicate data, synchronize sessions
  or guarantee fencing. Inventory existing configuration before modifying it.
- **HAProxy** distributes TCP/HTTP connections subject to protocol and
  session requirements; use two proxies and a VIP where appropriate.
  Do not blindly terminate TLS for Kerberos, SMB or RDP.
- **Pacemaker/Corosync** manages dependent resources, quorum, placement,
  monitoring, ordering and automatic failover with fencing (STONITH).
  For two data nodes, plan an independent QDevice/quorum witness or
  suitable quorum configuration and tested fencing. QDevice is not
  fencing. Do not start writable resources automatically when ownership
  is uncertain. During a network partition, one side must reliably lose
  write access.
- **Native service HA** is preferred where an application provides
  replication, consensus or session management. Never let multiple
  orchestrators own the same resource (e.g. Proxmox HA and Pacemaker
  for the same VM, or Keepalived and CTDB for the same VIP).
- Plan **storage** and **service** separately. FC/iSCSI/NVMe multipath
  protects against path failures, not loss of the array itself.
  DRBD/backend replication is not a backup. Never mount a non-cluster
  filesystem read/write on multiple hosts simultaneously.
- Document failure model, RTO, RPO and session continuity per resource.
  A restarted application can be reachable without retaining live
  transactions or sessions.

## Service profiles and acceptance criteria

| Service / console | Preferred architecture | Specific prerequisites and failure/recovery tests |
|---|---|---|
| AD/Kerberos, SYSVOL | Multiple writable Samba DCs using DRS, DNS SRV/DC Locator; existing SYSVOL synchronization separately | No VIP for DC identity; unique names/IPs and time service; PDC SYSVOL source, ACLs, GPOs and FSMO transfer. Test DC loss, client authentication, DNS and replication after recovery. No automatic FSMO seizure or copying live AD databases. |
| DNS | AD-integrated: multiple DCs; BIND file zones: primary/secondary via NOTIFY and IXFR/AXFR with TSIG; redundant resolvers as needed | Multiple client DNS servers; distinguish authoritative/cache roles, SOA serials, DNSSEC/keys and split DNS. Test zone changes, replication and primary outage. Do not rsync live AD zone files. |
| DHCP (Kea) | Native Kea HA (hot standby or load balancing) | Leases, configuration, reservations, relay targets, DDNS and secrets; check DHCPv4/v6 support separately in the installed version. Test peer loss, renew/rebind, partition and resync; no duplicate address allocations. A VIP alone is insufficient. |
| Samba file server | CTDB active/active with OCFS2/O2CB on suitable shared storage; alternatively Pacemaker active/passive with fenced storage | Consistent AD membership/identity, SID/idmap, ACL/xattr, locks, shares, SPN, DNS and CTDB cluster lock. Test open files, concurrent locks, SMB3 client reconnection and network partition. CTDB does not replicate file contents. |
| SMB3 Continuous Availability | Version check and isolated SMB-only test share | Samba 4.25 has experimental persistent handles; do not promise production parity. Separate options for encryption, multichannel and CA. No local/POSIX/NFS writers on a CA share; test open files/fsync during node and path failures. |
| NFS | Pacemaker active/passive: storage, mount, NFS, export and VIP in ordered dependencies | Stable fsid, NFSv4 server identity and recovery state, locks/grace, idmap/Kerberos; test hard-mounted clients, failover and lock reclaim. Consider CTDB/Ganesha only after backend validation. |
| iSCSI target / NVMe-oF | Backend-native controller HA or coordinated active/passive target; initiator multipath | Stable LUN WWID or namespace identity/NQN, ACL/auth, SCSI PR/ANA when supported, no independent double writers. Test path/controller loss, reconnect, reservations and integrity. No automatic formatting. |
| DRBD / LVM / filesystems | DRBD single-primary, Pacemaker, quorum/fencing, independent witness as needed | Roles/UpToDate, resync, ownership, mount dependencies and safe promotion. Test partition, diskless state, primary loss and recovery. Dual-primary only with explicitly supported cluster filesystem and tested lock coordination. |
| RemoteApp / RDP | Gateway farm behind redundant TLS entry; session directory/broker and host farm | TLS certificates, destination/user authorization, AD/NSS, consistent profiles/apps and session routing. Reconnect to the original live session host; host crash loses its process state without separate migration. Test gateway and host failure separately. |
| Apache / Web Access / web services | Multiple backends behind HAProxy and optional Keepalived | Application-specific session/DB/file HA, TLS, host names, WebSockets and health checks; test active uploads/WebSockets and backend failure. |
| Keycloak / AD FS alternative | Keycloak-native cluster, redundant database and load balancer | Persistent data, cache/sessions, consistent hostname/issuer/signing key configuration, TLS and DB failover. Do not copy live DB directories. |
| RRAS / NAT / VPN | Routing/firewall HA, Keepalived or native equivalent (e.g. Bergfried/OPNsense); conntrack or VPN state independently | Routes, ARP/NDP, NAT tables, rules, conntrackd where needed, keys and IPsec/OpenVPN identity. Do not presume VPN/TCP sessions survive. Test LAN/WAN and peer loss. |
| RADIUS | Multiple FreeRADIUS servers configured on NAS/clients | Consistent policies/secrets, SQL/LDAP/AD availability and EAP-TLS keys. Test authentication, accounting, duplicates and retries. |
| Print server | CUPS active/passive and VIP where queue state can be managed consistently | Printer/driver configuration, spool and job state. Do not automatically print running/interrupted jobs twice. |
| FTP | Active/passive or separate backends with consistent storage and identities | Passive port ranges, TLS, ACL, upload temporary files and resume. Test data connections and partial uploads. |
| Mail/Exchange alternative | Multiple Postfix MX/relays; Dovecot/SOGo and database using supported native HA architecture | Per-node mail queues, mailbox storage/locking, user IDs, AD, TLS, DKIM and SOGo sessions. No independent writes to inconsistent mailbox copies; test retries and IMAP reconnect. |
| DFS/FSRM/shadow copies | Native DFS namespace/referral redundancy or backend HA; FSRM/quotas and snapshot schedules per owning node | Referrals do not replicate file contents. Consistent ACL/quotas, one designated scheduler. Test data consistency, share availability and restore. |
| Certificate authority | Deliberate active/passive recovery or suitable PKI; not two independently active OpenSSL CAs | Protect CA key and keep serial/index/CRL and backup consistent; publish CRL/AIA redundantly. No concurrent issuance against uncoordinated databases; test revocation and recovery. |
| Backup | Independent backup targets, separate failure domain and defined recovery | Application-consistent snapshots, RPO, keys, retention and restore tests. Run each HA backup job only once. |
| VM / containers | Existing Proxmox HA for VMs/LXC, orchestrator backend for distributed containers; optional Pacemaker for libvirt | Quorum, fencing, storage, VLANs, placement, volumes, secrets, health checks and drain. Restart/reschedule is not live migration. Local Compose alone is not a cluster. |
| Monitoring/events/WAC/Server Manager | Multiple independent target connections; redundant collector/proxy as needed | Central history/retention, alert deduplication, no conflicting mutations. Cluster must operate autonomously if the GUI fails. |

## Samba: concrete storage and HA profiles (item 31)

> **CTDB on OCFS2/O2CB is blocked.** CTDB holds its cluster lock with POSIX
> locks (`fcntl`). With the O2CB stack, OCFS2 honours them on the local node
> only; just `flock` is cluster-wide. Two partitioned nodes could hold the
> lock at once (split brain). Wizard, worker and Admin Center therefore do not
> configure O2CB, CTDB or dependent continuous availability and do not start
> CTDB. Status, preview and stop still work. Only the `pcmk` stack
> (Pacemaker/DLM) in `/sys/fs/ocfs2/cluster_stack` lifts the block; ice2k does
> not set it up yet. Sources:
> [ocfs2-users 2011](https://oss.oracle.com/pipermail/ocfs2-users/2011-January/004911.html),
> [ocfs2-devel 2013](https://oss.oracle.com/pipermail/ocfs2-devel/2013-August/009270.html).

CTDB + OCFS2 (with a DLM stack, not O2CB) is a preferred active/active profile when redundant
shared SAN storage already exists; the project owner has used it before.
These are alternative profiles, not competing mechanisms on one resource.

### Samba version and package baseline

Samba 4.25 is a stable release series, starting with 4.25.0 on
24 September 2026. Debian 13 already offers Samba 4.25.4 in
`trixie-backports` (29 December 2026; check package version and
architecture before installation). The preferred target and test baseline
for item 31 is the current patched Samba 4.25 series or a later validated
stable release from official distribution packages, including matching
CTDB, Winbind and VFS packages. No custom Samba build is required.
Backports installation requires an explicit administrator decision and
package/update preview; no silent upgrade of existing DCs or file servers.
Cluster nodes should use compatible, consistent package versions.
Continue to inventory and manage ordinary features on older supported
installations; disable unavailable features.

A stable release series does not imply that every new feature is mature:
Persistent Handles/Continuous Availability are still documented as
experimental in 4.25. Integrate them as an explicit opt-in, tested option
for dedicated SMB-only shares, with actual `testparm`/version capability
checks (not version number alone). Ordinary shares retain their locking
and interoperability settings. Do not enable CA automatically.

| Profile | Use and limits |
|---|---|
| CTDB + OCFS2/O2CB | Two or more Samba file servers on the same dedicated SAN LUN. OCFS2 coordinates file access via O2CB; CTDB coordinates SMB state and public IPs. No built-in file replication or array HA. Debian 13 supplies ocfs2-tools; check kernel module, tools, version and support on each target platform. |
| Pacemaker + DRBD single-primary | Preferred first solution for two VMs each with its own disk and no shared SAN. Synchronous DRBD mirror, exclusive storage activation/mount, Samba and VIP in ordered dependencies. Quorum with independent witness and tested fencing. Not active/active Samba; no guarantee of open SMB handle survival. |
| CTDB + DRBD dual-primary + cluster FS | Advanced active/active profile to be validated separately. Only after vendor/version checks and tested fencing, quorum and locking; not the default for two VMs. Do not mount ext4/XFS/Btrfs read/write on both primaries simultaneously. |
| CephFS + Ceph SMB/CTDB | Later option for an existing redundant Ceph cluster; use its SMB manager. Do not impose Ceph as a requirement for a simple two-server solution. |

### Active/active with shared SAN

- Separate cluster and client networks, redundant SAN paths, stable WWID/UUID
  and demonstrably the same dedicated block device on all hosts. In VMs,
  verify hypervisor shared-disk/cache semantics. Do not reformat or mount
  an in-use Proxmox VM LUN as a filesystem. Shared LVM needs suitable locking.
- O2CB membership, consistent `cluster.conf`, local/global heartbeat
  according to storage topology, DLM and actual self-fencing tests. Do not arbitrarily change
  heartbeat timeouts. An independent Pacemaker witness does not replace
  OCFS2 heartbeat/fencing rules.
- CTDB cluster mutex on lock-coherent shared storage, with stable mountpoint
  and dedicated lock file. Start CTDB and smbd only when the shared filesystem
  is demonstrably present; never continue on the underlying local directory.
  Test lock/I/O coherence using `ping_pong` on an isolated test file from
  both hosts.
- CTDB owns the public IPs; do not use Keepalived to own those same IPs.
  Keep cluster name/DNS, AD membership, SPNs, idmap, SID, ACL/xattr and share
  configuration consistent using the supported cluster model; do not
  arbitrarily copy live Samba TDBs. Member/file servers only, not CTDB AD DCs.
- Inventory existing installations first: `ctdb status`, nodes, public
  IPs, mutex configuration, disks, mounts, O2CB/DLM state, versions and
  service status. Add wizards for validated new installations and controlled
  changes only. Do not automatically migrate or modify existing clusters.

### Acceptance for each profile

In isolated test environments verify concurrent file/byte-range locks,
ACL/xattr and AD identity consistency, data integrity after hard node loss,
client reconnect, loss of client network/heartbeat/storage path, full
network partition (including with storage paths still available), return of
an old node and planned restart. Measure outage and RPO. VIP failover
alone does not prove transparent SMB failover: also test an active read/write
operation with an open handle. Samba 4.25 persistent handles/Continuous
Availability are experimental and only suitable for SMB-exclusive shares;
do not claim CA support on older versions by setting a capability bit.
Test SMB3 encryption, multichannel, ordinary CTDB failover and CA
separately. Do not enable experimental CA by default in production.

## Cluster management (item 17)

The extended implementation includes two-node QNetd/ffsplit, IPMI fencing, controlled tests, simple VIP/web resources, constraints and a separate Keepalived unicast wizard. Live acceptance remains outstanding; see [clustermgr](../clustermgr/README.md).

The new subproject `clustermgr` includes the first Pacemaker pilot (see [README](../clustermgr/README.md)). Further work should inventory existing
hosts and show the unambiguous owner of each HA resource: nodes,
quorum/witness, fencing, resources/resource groups, networks, VIPs,
storage, events and actual health checks. Start with read-only diagnosis
of existing Keepalived, Pacemaker/Corosync, Proxmox and native service HA
installations. Add mutating wizards per validated service profile; do not
automatically take over an existing installation.

Configuration preview, mutual host identity checks, SSH host keys,
permissions, configuration versions, recovery/rollback plan and explicit
confirmation are mandatory. Never fence a host unless its identity is
unambiguous. Never automatically disable quorum or STONITH or take over
a potentially active disk. Rolling upgrades (38) require a validated HA
foundation first: compatibility checks, drain, maintain one node,
rejoin/resync, check quorum/service/data integrity, then move to the next.

## Technical references

- [Keepalived: VRRP/health checks](https://keepalived.org/documentation/user-guide/configuration-synopsis/)
- [ClusterLabs: Pacemaker Explained](https://clusterlabs.org/projects/pacemaker/doc/3.0/Pacemaker_Explained/html/)
- [Kea: HA hook](https://kea.readthedocs.io/en/stable/arm/hooks.html)
- [CTDB](https://ctdb.samba.org/), [Samba 4.25 release](https://www.samba.org/samba/history/samba-4.25.0.html), [Samba in trixie-backports](https://packages.debian.org/trixie-backports/samba), [CTDB in trixie-backports](https://packages.debian.org/trixie-backports/ctdb), [smb.conf](https://www.samba.org/samba/docs/current/man-html/smb.conf.5.html), [Debian Backports](https://backports.debian.org/Instructions/)
- [OCFS2 planning](https://docs.oracle.com/en/operating-systems/oracle-linux/8/ocfs2/planning-ocfs2-cluster_concept.html), [O2CB self-fencing](https://docs.oracle.com/en/operating-systems/oracle-linux/8/ocfs2/configure-fenced-node-behavior_task.html), [Debian ocfs2-tools](https://packages.debian.org/trixie/admin/ocfs2-tools)
- [CTDB lock-coherence test](https://ctdb.samba.org/manpages/ping_pong.1.html), [CTDB cluster mutex](https://ctdb.samba.org/manpages/ctdb.7.html)
- [Ceph SMB](https://docs.ceph.com/en/tentacle/mgr/smb/)
- [DRBD 9](https://linbit.com/drbd-user-guide/drbd-guide-9_0-en/)
- [NFS active/passive](https://docs.redhat.com/en/documentation/red_hat_enterprise_linux/8/html/system_design_guide/assembly_configuring-active-passive-nfs-server-in-a-cluster-system-design-guide)
- [Linux NVMe multipath](https://docs.kernel.org/admin-guide/nvme-multipath.html)
- [RDS roles](https://learn.microsoft.com/en-us/windows-server/remote/remote-desktop-services/rds-roles), [rdpgw candidate](https://github.com/bolkedebruin/rdpgw)
- [Keycloak HA](https://www.keycloak.org/high-availability/)
