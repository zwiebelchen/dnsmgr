"""SMB3 and CTDB desktop management."""
import argparse,locale,os,sys
from pathlib import Path
sys.path.insert(0,str(Path(__file__).resolve().parent))
from gui import Console
from tkinter import ttk,messagebox
class Manager(Console):
    def __init__(self,de,share=""):
        super().__init__(de,"Freigegebene Ordner – SMB3" if de else "Shared folders – SMB3","smb")
        self.share=share
        a=self.tab("SMB3 / Status","SMB3 / status");b=self.tab("CTDB / OCFS2","CTDB / OCFS2")
        self.button(a,"Status aktualisieren","Refresh status",lambda:self.job("status"))
        self.button(a,"Samba 4.25 aus trixie-backports","Samba 4.25 from trixie-backports",lambda:self.install("samba"))
        self.button(a,"Globale SMB3-Einstellungen","Global SMB3 settings",self.global_policy)
        self.button(a,"Verschlüsselung je Freigabe","Per-share encryption",self.share_policy)
        self.button(a,"Experimentelle Continuous Availability","Experimental continuous availability",self.ca)
        self.button(a,"CA pro Freigabe deaktivieren","Disable per-share CA",self.ca_off)
        self.button(b,"OCFS2-Werkzeuge installieren","Install OCFS2 tools",lambda:self.install("ocfs2"))
        self.button(b,"O2CB-/CTDB-Konfiguration als Vorschau","Preview O2CB/CTDB configuration",lambda:self.cluster("cluster-plan"))
        self.button(b,"Neue O2CB-Mitgliedschaft schreiben","Write new O2CB membership",lambda:self.cluster("o2cb"))
        self.button(b,"O2CB-Mitgliedschaft registrieren","Register O2CB cluster",self.register)
        self.button(b,"CTDB auf vorhandenem OCFS2 konfigurieren","Configure CTDB on existing OCFS2",lambda:self.cluster("ctdb"))
        self.button(b,"CTDB starten","Start CTDB",lambda:self.lifecycle("start"))
        self.button(b,"CTDB Samba-Event aktivieren","Enable CTDB Samba event",lambda:self.lifecycle("samba"))
        self.button(b,"Lokales Samba und CTDB stoppen","Stop local Samba and CTDB",lambda:self.lifecycle("stop"))
        self.after(100,lambda:self.job("status"))
    def install(self,group):
        def ready(r):
            if self.ask("APT-Vorschau geprüft? Paketinstallation kann Dienste starten. Wartungsfenster, kein DC-Upgrade.","Reviewed APT plan? Packages may start services. Maintenance window, no DC upgrade."):
                self.job("package-apply",{"group":group,"hash":r["hash"],"maintenance":True})
        self.job("package-plan",{"group":group},ready)
    def config(self,d):
        def ready(r):
            if self.ask("Testparm-Vorschau geprüft? Samba/CTDB auf den betroffenen Knoten gestoppt; identische Einstellungen im Cluster. Datei sichern und atomar schreiben (kein Neustart)?",
                        "Reviewed validated settings? Samba/CTDB stopped on affected nodes, consistent cluster settings. Back up and atomically save (no restart)?"):
                self.job("apply",d|{"hash":r["hash"],"maintenance":True})
        self.job("preview",d,ready)
    def global_policy(self):
        d=self.fields([("multichannel","Multichannel (yes/no/leer)","Multichannel (yes/no/blank)","yes"),
                       ("encryption","Verschlüsselung (required/desired/if_required/leer)","Encryption (required/desired/if_required/blank)",""),
                       ("min_protocol","Nur SMB3_00 (leer belässt bisheriges Minimum)","SMB3_00 only (blank retains existing minimum)","")])
        if d is not None:self.config(d)
    def share_policy(self):
        d=self.fields([("share","Freigabename (aus Status)","Share name (from status)",self.share),
                       ("encryption","required/desired/if_required","required/desired/if_required","required")])
        if d and d["share"]:self.config(d)
    def ca(self):
        d=self.fields([("share","Dedizierte SMB-exklusive Freigabe","Dedicated SMB-only share",self.share),
                       ("mount","OCFS2-Mountpoint","OCFS2 mountpoint","/srv/cluster"),
                       ("uuid","OCFS2-Dateisystem-UUID","OCFS2 filesystem UUID","")])
        if d and self.ask("EXPERIMENTELL: keine NFS-/lokalen POSIX-Schreiber, exklusiver Unterordner, alle Knoten gleich, Locking und Failover geprüft? Mehr Latenz, keine produktive Garantie.",
                          "EXPERIMENTAL: no NFS/local POSIX writers, dedicated subdirectory, all nodes identical, lock/failover tested? Higher latency, no production guarantee."):
            self.config(d|{"ca":True,"exclusive":True,"all_nodes":True})
    def ca_off(self):
        share=self.field("Freigabename","Share name")
        if share and self.ask("CA deaktivieren? Locking-Optionen bleiben unverändert; ursprüngliche Einstellungen aus Sicherung separat prüfen.","Disable CA? Locking settings remain unchanged; review original settings from backup separately."):
            self.config({"share":share,"ca_disable":True})
    def register(self):
        cluster=self.field("Vorbereiteter O2CB-Clustername","Prepared O2CB cluster name")
        if cluster and self.ask("Identische Mitgliedschaft auf allen Knoten, Netzwerk und vorbereiteter Kernel/ConfigFS geprüft? Nur registrieren, kein Mount/Format.",
                                "Identical membership on all nodes, network and prepared kernel/configfs verified? Register only, no mount/format."):
            self.job("o2cb-register",{"cluster":cluster,"confirm":True})
    def cluster(self,action):
        d=self.fields([("cluster","O2CB-Clustername","O2CB cluster name","filesha"),
                       ("nodes","Knotenname,privateIP je Knoten (Leerzeichen)","hostname,privateIP pairs (space separated)","files1,192.168.10.11 files2,192.168.10.12"),
                       ("public","Freie Public-IP/Präfixe (Leerzeichen)","Unused public IP/prefixes (spaces)","192.168.20.21/24 192.168.20.22/24"),
                       ("interface","Lokales Client-Interface","Local client interface","eth1"),
                       ("mount","Vorhandener OCFS2-Mountpoint","Existing OCFS2 mountpoint","/srv/cluster"),
                       ("uuid","OCFS2-UUID (auf allen Knoten identisch)","OCFS2 UUID (same on every node)","")])
        if not d:return
        def ready(r):
            if action=="cluster-plan":return
            if action=="o2cb":
                if self.ask("Neue Mitgliedschaft schreiben? Kein Formatieren, Registrieren oder Mounten; vorhandene Konfiguration nicht überschrieben.",
                            "Write new membership? No format/register/mount; existing config not overwritten."):
                    self.job("o2cb",d|{"confirm":True})
            elif self.ask("Identische O2CB-Mitgliedschaft/UUID, OCFS2 gemountet, Lock-Kohärenz und Self-Fencing real getestet, AD/SID/idmap gleich, VIP frei, alle Samba/CTDB-Dienste aus? Konfiguration und Mount-Guard anlegen, kein Start.",
                          "Identical O2CB membership/UUID, mounted OCFS2, real lock coherence and self-fencing tests, identical AD/SID/idmap, free VIPs, all Samba/CTDB stopped? Write config and mount guard, no start."):
                self.job("ctdb",d|{"all_nodes":True,"lock_tested":True})
        self.job("cluster-plan",d,ready)
    def lifecycle(self,action):
        if self.ask("Lokalen CTDB-/Samba-Zustand ändern? Alle Knoten, Mount, VIP-Eigentum und Clusterstatus geprüft. Clientverbindungen können ausfallen.",
                    "Change local CTDB/Samba state? Verified all nodes, mount, VIP ownership and cluster status. Connections may be interrupted."):
            self.job(action,{"confirm":True,"cluster_verified":True})
if __name__=="__main__":
    p=argparse.ArgumentParser();p.add_argument("--lang",choices=("de","en"),default="de" if (locale.getlocale()[0] or "").startswith("de") else "en")
    # Remote compmgmt must never silently perform a local action.
    p.add_argument("--share",default="")
    a=p.parse_args();Manager(a.lang=="de",a.share).mainloop()
