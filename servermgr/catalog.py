"""Role/feature catalogue: functional Linux equivalents, not Windows package identities."""
from dataclasses import dataclass

VERSIONS = ("2k", "srv03", "srv03r2", "srv08", "srv08r2", "srv12", "srv12r2",
            "srv16", "srv19", "srv22", "srv25")
VERSION_NAMES = ("2000", "2003", "2003 R2", "2008", "2008 R2", "2012", "2012 R2",
                 "2016", "2019", "2022", "2025")

@dataclass(frozen=True)
class Item:
    id: str
    kind: str
    de: str
    en: str
    since: str
    backend: str
    packages: tuple = ()          # genuine backend packages to detect
    units: tuple = ()             # service indicators; never imply configuration
    tool: str = ""                # installed console; optional
    manager: str = ""             # Debian package of that console
    mode: str = "package"         # package / wizard / external / native
    parent: str = ""               # role service, selected with its parent
    until: str = ""               # exclusive upper limit
    removable: bool = False       # only isolated administration tools, never daemon/data packages
    de_note: str = ""
    en_note: str = ""

    def visible(self, version):
        v = VERSIONS.index(version)
        return VERSIONS.index(self.since) <= v and (not self.until or v < VERSIONS.index(self.until))

def row(i, kind, de, en, since, backend, packages="", units="", tool="", manager="",
        mode="package", parent="", until="", removable=False, note="", en_note=""):
    return Item(i, kind, de, en, since, backend, tuple(packages.split()), tuple(units.split()),
                tool, manager or ("ice2k-" + tool if tool else ""), mode, parent, until,
                removable, note, en_note)

def r(*args, **kw): return row(args[0], "role", *args[1:], **kw)
def s(*args, **kw): return row(args[0], "service", *args[1:], **kw)
def f(*args, **kw): return row(args[0], "feature", *args[1:], **kw)

ITEMS = (
    r("ad", "Active Directory-Domänendienste", "Active Directory domain services", "2k", "Samba AD DC",
      "samba-ad-dc samba", "samba-ad-dc.service", "dcpromo", mode="wizard",
      note="DC über den Assistenten einrichten oder herabstufen. Kein automatischer Domänenbeitritt.",
      en_note="Promote or demote through the wizard; no automatic domain join."),
    r("dns", "DNS-Server", "DNS server", "2k", "BIND / Samba AD DNS", "bind9", "named.service bind9.service", "dnsmgr",
      mode="wizard", note="Die DNS-Konsole wählt den bestehenden BIND-/AD-DNS-Unterbau.", en_note="DNS console selects the existing BIND or AD DNS backend."),
    r("dhcp", "DHCP-Server", "DHCP server", "2k", "Kea DHCPv4", "kea-dhcp4-server", "kea-dhcp4-server.service", "dhcpmgr", mode="wizard",
      note="Pakete und Bereiche über die DHCP-Konsole einrichten; kein automatisch gestarteter DHCP-Dienst.", en_note="Configure packages and scopes in the DHCP console; no automatic DHCP start."),
    r("files", "Dateidienste", "File services", "2k", "Samba SMB", "samba", "smbd.service samba-ad-dc.service", "compmgmt", mode="wizard"),
    s("dfs", "DFS-Namespaces", "DFS namespaces", "2k", "Samba msdfs / AD", "samba", "", "dfs", mode="wizard", parent="files"),
    s("dfsr", "Dateireplikation", "File replication", "srv03r2", "Syncthing", "syncthing", "", "dfs", mode="wizard", parent="files",
      note="Funktionaler Ersatz, kein Microsoft-DFSR-Protokoll.", en_note="Functional alternative, not the Microsoft DFS-R protocol."),
    s("fsrm", "Ressourcen-Manager für Dateiserver", "File server resource manager", "srv03r2", "ice2k-fsrm / Quotas", "", "", "fsrm", mode="wizard", parent="files"),
    s("nfs", "Dienste für UNIX / NFS", "Services for UNIX / NFS", "srv03r2", "Linux NFS", "nfs-kernel-server", "nfs-server.service", "compmgmt", parent="files"),
    s("shadow", "Schattenkopien", "Shadow copies", "srv03", "Btrfs / LVM-Thin", "", "", "diskmgmt", mode="wizard", parent="files"),
    s("smb3", "SMB3 / Dateiserver-HA", "SMB3 / file server HA", "srv12", "Samba 4.25 / CTDB / OCFS2", "samba ctdb", "ctdb.service", "compmgmt", mode="wizard", parent="files",
      note="Samba 4.25-Backports-Assistent, CA experimentell; keine automatische LUN-Formatierung.", en_note="Samba 4.25 backports wizard, CA experimental; no automatic LUN formatting."),
    s("iscsiTarget", "iSCSI-Zielserver", "iSCSI target server", "srv12", "Linux LIO / targetcli", "targetcli-fb", "", mode="package", parent="files",
      note="Installiert nur die Verwaltungswerkzeuge, keine LUNs oder Ziel-ACLs.", en_note="Installs tools only; no LUNs or target ACLs."),
    s("dedup", "Datendeduplizierung", "Data deduplication", "srv12", "ZFS / Btrfs", mode="external", parent="files"),
    s("workfolders", "Arbeitsordner", "Work folders", "srv12r2", "Nextcloud / Seafile", mode="external", parent="files"),
    s("replica", "Speicherreplikat", "Storage Replica", "srv16", "DRBD 9", "drbd-utils", "drbd.service", "diskmgmt", mode="wizard", parent="files",
      note="Single-Primary, Quorum und deaktivierter Pacemaker-Clone; Kernelmodul separat prüfen.", en_note="Single-primary, quorum and disabled Pacemaker clone; verify kernel module separately."),
    r("print", "Druck- und Dokumentdienste", "Print and document services", "2k", "CUPS / Samba", "cups", "cups.service", "printmgr"),
    r("web", "Webserver", "Web server", "2k", "Apache / .NET optional", "apache2", "apache2.service", "inetmgr"),
    s("ftp", "FTP-Dienst", "FTP service", "2k", "ProFTPD", "proftpd-core", "proftpd.service", "inetmgr", parent="web"),
    r("app", "Anwendungsserver", "Application server", "srv03", "Apache / Anwendungsruntime", mode="external", until="srv16"),
    r("terminal", "Terminal- / Remotedesktopdienste", "Terminal / Remote Desktop Services", "2k", "xrdp", "xrdp", "xrdp.service", "termsvc"),
    s("remoteapp", "RemoteApp und Webzugriff", "RemoteApp and web access", "srv08", "weston-rail", "", "weston-rail-broker.service", "remoteapp", mode="wizard", parent="terminal"),
    s("rdgateway", "Remotedesktop-Gateway / Verbindungsbroker", "Remote Desktop gateway / connection broker", "srv08", "rdpgw / OIDC / SQLite", "", "", "rdgateway", mode="wizard", parent="terminal",
      note="Konsole erstellt einen separaten Compose-Dienst; kein automatischer Start.", en_note="Console creates a separate Compose service; no automatic start."),
    r("routing", "Routing und Remotezugriff", "Routing and remote access", "2k", "nftables / VPN", "nftables", "ice2k-rras.service", "rras", mode="wizard"),
    s("radius", "RADIUS / Netzwerkrichtlinien", "RADIUS / network policy", "2k", "FreeRADIUS", "freeradius", "freeradius.service", "ias", parent="routing"),
    s("wap", "Web Application Proxy", "Web Application Proxy", "srv12r2", "Reverse proxy / Keycloak", mode="external", parent="routing"),
    r("ca", "Zertifikatdienste", "Certificate services", "2k", "OpenSSL CA", "openssl", "", "certsrv", mode="wizard",
      note="PKI-Erstellung im Assistenten; OpenSSL allein ist keine eingerichtete CA.", en_note="Create the PKI in the console; OpenSSL alone is not a CA."),
    r("adfs", "Verbunddienste", "Federation services", "srv03r2", "Keycloak (Docker Compose / separater Server)", "", "", "adfs", mode="wizard",
      note="Lokaler Setup-Assistent prüft Docker und Compose; Installation und Dienststart nach Bestätigung.", en_note="Local setup checks Docker and Compose; installation and daemon start require confirmation."),
    r("freeipa", "Linux-Identitätsverwaltung (Zusatz)", "Linux identity management (extension)", "2k", "FreeIPA (lokaler Podman-Container / separater Server)", "", "", "ipamgr", mode="wizard",
      note="Lokaler Container-Assistent prüft Podman und fragt Installation ab. Separate Linux-Domäne; kein automatischer Beitritt oder AD-MFA.", en_note="Local container wizard checks Podman and prompts for installation. Separate Linux realm; no automatic join or AD MFA."),
    r("adam", "ADAM / AD Lightweight Directory Services", "ADAM / AD Lightweight Directory Services", "srv03", "OpenLDAP / 389 DS", mode="external"),
    r("adrms", "Active Directory-Rechteverwaltung", "Active Directory Rights Management", "srv08", "Kein integrierter AD-RMS-Ersatz / no integrated replacement", mode="external"),
    r("mail", "Mail und Messaging (Zusatz)", "Mail and messaging (extension)", "2k", "Postfix / Dovecot", "postfix dovecot-core", "postfix.service dovecot.service", "exsetup", "ice2k-exadmin", mode="wizard"),
    r("hypervisor", "Virtualisierung", "Virtualization", "srv08", "KVM / Proxmox", "libvirt-daemon-system", "libvirtd.service", "hvmgr", mode="wizard"),
    r("deploy", "Bereitstellungsdienste (RIS / WDS)", "Deployment services (RIS / WDS)", "2k", "PXE / iPXE", mode="external"),
    r("updates", "Updateverwaltung (WSUS)", "Update management (WSUS)", "srv03", "Uyuni / APT-Repository", mode="external"),
    r("fax", "Faxserver", "Fax server", "srv03", "Nicht integriert / not integrated", mode="external"),
    r("media", "Streaming-Mediendienste", "Streaming media services", "2k", "Nicht integriert / not integrated", mode="external", until="srv12"),
    r("sharepoint", "SharePoint Services", "SharePoint Services", "srv03", "Nicht Teil des Projekts / out of scope", mode="external", until="srv08"),
    r("wins", "WINS-Server", "WINS server", "2k", "Absichtlich nicht umgesetzt / intentionally omitted", mode="external", until="srv25"),
    r("activation", "Volumenaktivierungsdienste", "Volume activation services", "srv12", "Nicht geplant / not planned", mode="external"),
    r("controller", "Netzwerkcontroller", "Network Controller", "srv16", "Proxmox SDN / Open vSwitch", mode="external"),
    r("guardian", "Host Guardian Service", "Host Guardian Service", "srv16", "TPM / Attestation", mode="external"),
    f("gpmc", "Gruppenrichtlinienverwaltung", "Group policy management", "srv03", "ice2k-gpmc", "", "", "gpmc", removable=True),
    f("backup", "Serversicherung", "Server backup", "2k", "Restic / ReaR", "restic rear", "", "ntbackup", mode="wizard"),
    f("perf", "Leistungsüberwachung", "Performance monitoring", "2k", "ice2k-perfmon", "", "", "perfmon", removable=True),
    f("remoteadmin", "Remoteserver-Verwaltung", "Remote server administration", "2k", "SSH / ice2k", "openssh-client", "", "services", mode="native"),
    f("task", "Aufgabenplanung", "Task scheduling", "2k", "systemd timers", "systemd", mode="native"),
    f("multipath", "Multipath-E/A", "Multipath I/O", "srv03r2", "multipath-tools", "multipath-tools", "multipathd.service", "diskmgmt", mode="wizard"),
    f("iscsi", "iSCSI-Initiator", "iSCSI initiator", "srv03r2", "Open-iSCSI", "open-iscsi", "iscsid.service", "diskmgmt", mode="wizard"),
    f("luks", "Laufwerksverschlüsselung", "Drive encryption", "srv08", "LUKS2 / cryptsetup", "cryptsetup", mode="package",
      note="Nur Werkzeuginstallation, keine Verschlüsselung vorhandener Datenträger.", en_note="Installs tools only; no encryption of existing disks."),
    f("desktop", "Desktopdarstellung", "Desktop experience", "srv08", "ice2k", mode="native"),
    f("clustering", "Failover-Clustering", "Failover clustering", "srv08", "Pacemaker / Corosync",
      "pacemaker corosync pcs", "pacemaker.service", "clustermgr", mode="wizard",
      note="Pilot: Clusterassistent und Status; Fencing und Ressourcenaktivierung separat.", en_note="Pilot: cluster setup and status; fencing and resource activation are separate."),
    f("nlb", "Netzwerklastenausgleich", "Network load balancing", "srv08", "HAProxy / Keepalived", mode="external"),
    f("snmp", "SNMP-Dienst", "SNMP service", "2k", "Net-SNMP (Client)", "snmp", mode="package"),
    f("nettools", "Netzwerkdiagnose (Zusatz)", "Network diagnostics (extension)", "2k", "iproute2 / traceroute / dnsutils", "iproute2 traceroute bind9-dnsutils"),
    f("smtp", "SMTP-Dienst (separat)", "SMTP service (standalone)", "2k", "Postfix / Mail-Assistent", "postfix", "postfix.service", "exsetup", "ice2k-exadmin", mode="wizard"),
    f("simpletcp", "Einfache TCP/IP-Dienste", "Simple TCP/IP services", "2k", "Veraltet / obsolete", mode="external"),
    f("wid", "Interne Windows-Datenbank", "Windows Internal Database", "srv08", "PostgreSQL / SQLite nach Anwendung", mode="external"),
    f("isns", "Internet Storage Name Server (iSNS)", "Internet Storage Name Server (iSNS)", "srv08", "Nicht integriert / not integrated", mode="external"),
    f("lpr", "LPR-Portmonitor / IPP-Client", "LPR port monitor / IPP client", "2k", "CUPS client", "cups-client"),
    f("rdc", "Remotedifferenzialkomprimierung", "Remote differential compression", "srv08", "rsync / Syncthing (kein RDC-Protokoll)", mode="external"),
    f("pnrp", "Peer Name Resolution Protocol", "Peer Name Resolution Protocol", "srv08", "Nicht geplant / not planned", mode="external", until="srv19"),
    f("ink", "Freihand- und Handschriftdienste", "Ink and handwriting services", "srv08", "Desktop-Komponente / desktop component", mode="external"),
    f("bits", "Intelligente Hintergrundübertragung", "Background transfers", "srv08", "Kein BITS-Protokoll-Ersatz / no BITS protocol replacement", mode="external"),
    f("msmq", "Message Queuing", "Message Queuing", "2k", "Nicht geplant / not planned", mode="external", until="srv25"),
    f("netframework", ".NET Framework", ".NET Framework", "srv03", "Modernes .NET separat / modern .NET separately", mode="external"),
    f("branchcache", "BranchCache", "BranchCache", "srv08r2", "Nicht geplant / not planned", mode="external"),
    f("directaccess", "DirectAccess", "DirectAccess", "srv08r2", "WireGuard / strongSwan", "", "", "rras", mode="wizard",
      note="VPN-Alternative, kein DirectAccess-Protokoll.", en_note="VPN alternative, not the DirectAccess protocol."),
    f("ipam", "IP-Adressverwaltung (IPAM)", "IP address management (IPAM)", "srv12", "Kea / DNS / SQLite", "", "", "servermgr", mode="wizard",
      note="IPv4/IPv6-Inventar, DHCP- und DNS-Beobachtungen sowie dokumentierte Adressen; keine automatische Adressfreigabe.",
      en_note="IPv4/IPv6 inventory, DHCP and DNS observations and documented addresses; no automatic address availability."),
    f("storage", "Speicherpools", "Storage pools", "srv12", "LVM / Btrfs", "lvm2", "", "diskmgmt", mode="wizard"),
    f("dhcp6", "DHCPv6", "DHCPv6", "srv08", "Kea DHCPv6", "kea-dhcp6-server", "kea-dhcp6-server.service", "dhcpmgr", mode="wizard",
      note="IPv6-Zweig der DHCP-Konsole: Paketinstallation und Einrichtung nach Bestätigung.", en_note="IPv6 branch of the DHCP console: confirmed package installation and setup."),
    f("containers", "Container", "Containers", "srv16", "Docker / Podman / Compose", "docker.io podman", "", "ice2k-wac-setup", "ice2k-wac", mode="wizard",
      note="Admin Center: Engine wählen, APT-Vorschau und Dienststart separat bestätigen.", en_note="Admin Center: choose engine and approve APT preview and service start separately."),
    f("jit", "Befristete Administration (lokal)", "Time-limited administration (local)", "srv16", "sudoers / feste Aufgaben", "sudo", "", "ice2k-wac-setup", "ice2k-wac", mode="wizard",
      note="Lokale JIT-Aufgaben im Admin Center, kein AD-PAM oder Domain-Admin.", en_note="Local JIT tasks in Admin Center, not AD PAM or Domain Admin."),
    f("s2d", "Storage Spaces Direct", "Storage Spaces Direct", "srv16", "Ceph", mode="external"),
    f("ssh", "OpenSSH-Server", "OpenSSH server", "srv19", "openssh-server", "openssh-server", "ssh.service", mode="package",
      note="APT kann den SSH-Dienst starten. Vorher Firewall und Zugang prüfen.", en_note="APT may start SSH. Check firewall and access first."),
    f("wac", "Admin Center", "Admin Center", "srv19", "Cockpit / ice2k", "", "", "ice2k-wac-setup", "ice2k-wac", mode="wizard",
      note="Cockpit-Aktivierung nach ausdrücklicher Bestätigung.", en_note="Explicit confirmation required to activate Cockpit."),
    f("insights", "System Insights", "System Insights", "srv19", "Prometheus / Grafana", mode="external"),
    f("migration", "Speichermigrationsdienst", "Storage Migration Service", "srv19", "rsync / ACL-Migration", "rsync", "", "ice2k-wac-setup", "ice2k-wac", mode="wizard",
      note="Dateien/Freigaben im Admin Center: Inventar, lesende Übertragung in Staging und Vergleich; kein automatischer Cutover.", en_note="Files/shares in Admin Center: inventory, read-only staging transfer and compare; no automatic cutover."),
    f("quic", "SMB over QUIC", "SMB over QUIC", "srv22", "Samba 4.23+ / geeigneter Kernel", mode="external",
      note="Ab 2022 Azure Edition, ab 2025 allgemein; Voraussetzungen separat prüfen.", en_note="2022 Azure Edition, generally available in 2025; check prerequisites separately."),
    f("hotpatch", "Hotpatching", "Hotpatching", "srv22", "Linux Livepatch (distributionsabhängig)", mode="external"),
    f("dmsa", "Delegierte verwaltete Dienstkonten", "Delegated managed service accounts", "srv25", "Samba-Upstream / AD", mode="external"),
)
BY_ID = {i.id: i for i in ITEMS}

def visible(version):
    return [i for i in ITEMS if i.visible(version)]
