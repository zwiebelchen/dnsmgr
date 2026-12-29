# Failover cluster management / Failover-Clusterverwaltung

First native desktop pilot for Server 2008 and newer. Package
`ice2k-clustermgr`; choose the feature in Server Manager or open the management
menu. The GUI is not a cluster engine: Debian 13 Pacemaker 3, Corosync and
PCS 0.12 handle membership and placement independently of the GUI.

## Setup / Einrichtung

1. On three to sixteen fresh, dedicated hosts install the console. Check
   status and choose Install prerequisites. APT installs only missing
   Pacemaker, Corosync, PCS, CLI and resource-agent packages after explicit
   approval. Packages may start services. The pilot refuses existing Corosync
   configuration or non-inactive cluster services, including a distro-created
   configuration; no automatic removal or overwrite.
2. Ensure unique DNS names, IPv4, time synchronization, isolated trusted
   cluster and administrator networks and firewall rules (including PCS on
   TCP 2224). On each node use Prepare node to set the same strong hacluster
   password and start/enable pcsd. Do not expose pcsd publicly. No password in
   command arguments or displayed output. PCS peer authentication uses its
   native mechanism; this is not independently verified node identity.
3. On one node choose Create cluster, enter name and all prepared node DNS
   names (including the local machine). Confirm and enter the shared
   hacluster password. PCS authenticates nodes, creates the cluster and
   starts/enables it. No --force, no resource creation or policy bypass.
   Errors require checking actual status before retrying.
4. Inspect the nodes, resources, quorum, STONITH and registered fence agents.
   Fencing setup and real fencing tests must be performed separately.
   Standby/unstandby and creation of a **disabled** IPaddr2 IPv4 VIP require
   quorum, safe quorum policy, visible healthy active fence device and the
   operator explicitly confirming that actual fencing was tested. Verify
   the VIP is free on all nodes and in the network. The pilot neither enables
   resources nor forces fences nor modifies storage. No automatic quorum or
   STONITH disabling, no forced node removal or cluster destruction.

Existing clusters can be inspected without initializing them. State is not
inferred from installed packages. CIB XML is parsed inside the privileged
worker; password-bearing configuration is not shown in the GUI.

## Service-specific HA / Dienstspezifische HA

See [DE](../docs/ha-plan-de.md) and [EN](../docs/ha-plan-en.md) for the full
architecture and acceptance criteria. Prefer Keepalived only for VIP-level
redundancy and native replication (AD, DNS, Kea, PostgreSQL, Keycloak).
Proxmox continues managing VM HA. SMB/CTDB/OCFS2 and DRBD are separate
roadmap items; no shared filesystem is initialized here.

## Status / Grenzen

Unit tests exercise parsing, validation, safety gates and command planning.
No live PCS cluster, network partition, fencing or failover has been tested
yet. This is a **pilot**, not production HA. Two-node clusters with QDevice,
fencing configuration/test UI, resource activation, ordering/colocation,
Keepalived configuration, detailed event/storage/network inventory, verified
remote identities, service profiles and rolling upgrades still need work.
