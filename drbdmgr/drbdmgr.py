"""DRBD replica desktop console."""
import argparse,locale,sys
from pathlib import Path
if not Path(__file__).with_name("gui.py").exists():sys.path.append(str(Path(__file__).resolve().parents[1]/"common/haops"))
from gui import Console
class Manager(Console):
    def __init__(self,de):
        super().__init__(de,self_title(de))
        a=self.tab("Status und Pakete","Status and packages"); b=self.tab("Replikat einrichten","Configure replica");c=self.tab("Cluster","Cluster")
        self.button(a,"Status aktualisieren","Refresh status",lambda:self.job("status"))
        self.button(a,"Debian-Werkzeuge installieren","Install Debian utilities",self.install)
        self.button(a,"DRBD-9-Kernelmodul laden","Load DRBD 9 kernel module",lambda:self.job("load",{"confirm":True}) if self.ask("Vorhandenes kompatibles Modul laden?","Load existing compatible module?") else None)
        self.button(b,"Single-Primary-Konfiguration prüfen / schreiben","Preview/write single-primary config",self.create)
        self.button(b,"Metadaten auf leerem lokalen LV anlegen","Create metadata on empty local LV",self.metadata)
        self.button(b,"Vorbereiteten lokalen Secondary starten","Start prepared local Secondary",self.up)
        self.button(b,"Lokalen Secondary herunterfahren","Stop local Secondary",self.down)
        self.button(c,"Deaktivierte Pacemaker-Ressource anlegen","Create disabled Pacemaker resource",self.cluster)
        self.after(100,lambda:self.job("status"))
    def install(self):
        def ready(r):
            if self.ask("APT-Vorschau geprüft, Wartungsfenster? Installiert keine DRBD-9-Kernelmodule.","Reviewed APT plan, maintenance window? Does not install DRBD 9 kernel modules."):
                self.job("package-apply",{"hash":r["hash"],"maintenance":True})
        self.job("package-plan",callback=ready)
    def create(self):
        d=self.fields([("name","Name","Name","data"),("minor","DRBD-Gerätenummer","DRBD minor","0"),("port","Replikationsport","Replication port","7789"),
                       ("bytes","Exakte LV-Größe (Bytes), beide/alle","Exact LV size in bytes, all data nodes",""),
                       ("nodes","3 Knoten: Host,IPv4,/dev/VG/LV bzw. none","3 nodes: host,IPv4,/dev/VG/LV or none","node1,192.168.10.11,/dev/vg/data node2,192.168.10.12,/dev/vg/data witness,192.168.10.13,none")])
        if not d:return
        def ready(r):
            if not self.ask("Vorschau geprüft? Alle LVs neu/leer, identische Größe, unabhängige lokale Datenträger, kein Shared SAN; gleicher Plan auf jedem Knoten. Nur neue .res-Datei schreiben?","Reviewed? Fresh empty LVs, same size, independent local disks, no shared SAN; identical plan on every node. Write new .res only?"):return
            confirm=self.field("Ressourcenname zur Bestätigung","Type resource name")
            if confirm is not None:self.job("create",d|{"hash":r["hash"],"independent":True,"all_nodes":True,"confirm":confirm})
        self.job("preview",d,ready)
    def metadata(self):
        name=self.field("Vorbereitete Ressource","Prepared resource")
        if name and self.ask("ACHTUNG: Metadaten werden auf den lokalen Datenträger geschrieben. Nur bei garantiert neuem, leeren LV! Kein Force.","WARNING: writes metadata to local disk. Only a verified fresh empty LV! No force."):
            confirm=self.field("Ressourcenname erneut eingeben","Type resource name again")
            if confirm is not None:self.job("metadata",{"name":name,"confirm":confirm,"empty":True})
    def up(self):
        name=self.field("Vorbereitete Ressource","Prepared resource")
        if name and self.ask("Alle Datenknoten vorbereitet, keine konkurrierende Verwaltung? Nur Secondary starten, keine erzwungene Promotion/Initial-Synchronisation.","All data nodes prepared, no competing owner? Start Secondary only, no forced promotion or initial sync."):
            confirm=self.field("Ressourcenname erneut eingeben","Type resource name again")
            if confirm is not None:self.job("up",{"name":name,"confirm":confirm,"ready":True})
    def down(self):
        name=self.field("Vorbereitete Ressource","Prepared resource")
        if name and self.ask("Kein Workload, keine Clusterverwaltung, alle Teilnehmer Secondary?","No workload or cluster ownership, all participants Secondary?"):
            confirm=self.field("Ressourcenname erneut eingeben","Type resource name again")
            if confirm is not None:self.job("down",{"name":name,"confirm":confirm,"ready":True})
    def cluster(self):
        d=self.fields([("name","DRBD-Ressourcename","DRBD resource name",""),("id","Pacemaker-ID","Pacemaker ID","drbd-data")])
        if d and self.ask("Alle drei Clusterknoten identisch vorbereitet, initiale Replikation verifiziert, DRBD-Ressource auf ALLEN Knoten heruntergefahren, exklusiver Pacemaker-Betrieb, echtes Fencing getestet? Nur deaktivierten Clone anlegen.","All three cluster nodes identically prepared, initial replication verified, DRBD down on ALL nodes, exclusive Pacemaker ownership and real fencing tested? Create disabled clone only."):
            confirm=self.field("Pacemaker-ID bestätigen","Type Pacemaker ID")
            if confirm is not None:self.job("cluster",d|{"all_nodes":True,"fencing_tested":True,"confirm":confirm})
def self_title(de):return "DRBD – Speicherreplikation" if de else "DRBD – storage replication"
if __name__=="__main__":
    p=argparse.ArgumentParser();p.add_argument("--lang",choices=("de","en"),default="de" if (locale.getlocale()[0] or "").startswith("de") else "en")
    Manager(p.parse_args().lang=="de").mainloop()
