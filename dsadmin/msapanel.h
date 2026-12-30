// Managed Service Accounts in the existing Users and Computers console.
#pragma once
#include "msa.h"
#include "../common/ui/dlg.h"

namespace msapanel {
using msa::Record;
using msa::first;
using msa::fold;
using psopanel::search; // existing checked local LDAPI reader
inline bool error(FXWindow* owner,const std::string& msg) {
    ice2kui::error(owner,MBOX_OK,"Verwaltete Dienstkonten","%s",msg.c_str()); return false;
}
inline bool confirm(FXWindow* owner,const std::string& msg) {
    return ice2kui::question(owner,MBOX_YES_NO,"Verwaltete Dienstkonten","%s",msg.c_str())==MBOX_CLICKED_YES;
}
inline bool run(FXWindow* owner,const std::vector<std::string>& cmd,std::string& raw) {
    if (cmd.empty()) return error(owner,"Ungültige Parameter.");
    std::vector<FXString> args;
    for (auto& s:cmd) args.push_back(s.c_str());
    raw.clear();
    if (runAsRootCaptured(args,raw)!=0)
        return error(owner,"Samba meldet einen Fehler. Zustand erneut prüfen:\n"+condenseSambaToolError(raw));
    return true;
}
inline const std::vector<std::string>& accountAttrs() {
    // Never request msDS-ManagedPassword, keys, password hashes or credential caches.
    static const std::vector<std::string> a={"objectClass","objectGUID","objectSid","sAMAccountName",
        "dNSHostName","msDS-ManagedPasswordInterval","msDS-GroupMSAMembership","servicePrincipalName","uSNChanged"};
    return a;
}
inline bool inventory(const std::string& base,std::vector<Record>& rows) {
    if (!search(base,"sub","(&(|(objectClass=msDS-GroupManagedServiceAccount)(objectClass=msDS-ManagedServiceAccount))(!(objectClass=msDS-DelegatedManagedServiceAccount)))",
                accountAttrs(),rows)) return false;
    for (auto& r:rows) {
        if (first(r,"objectguid").size()!=16 || first(r,"samaccountname").empty() ||
            first(r,"usnchanged").empty() || (!msa::gmsa(r)&&!msa::standalone(r))) return false;
    }
    std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b) {
        return fold(first(a,"samaccountname"))<fold(first(b,"samaccountname"));
    });
    return true;
}
inline const Record* find(const std::vector<Record>& rows,const std::string& account) {
    const Record* found=nullptr;
    for (auto& r:rows) if (fold(first(r,"samaccountname"))==fold(account)) {
        if (found) return nullptr;
        found=&r;
    }
    return found;
}
struct State {
    std::string base,config,realm,domainSid;
    int64_t domainLevel=-1,forestLevel=-1;
    bool writable=false;
    bool keysReadable=false;
    std::vector<Record> keys;
    bool usable() const {
        if (!keysReadable) return false;
        for (auto& k:keys) if (msa::usableKey(k,std::time(nullptr))) return true;
        return false;
    }
};
inline bool loadState(const DomainInfo& domain,State& state) {
    state=State{};
    if (!domain.isDC || domain.baseDN.empty() || !g_haveRoot) return false;
    state.base=domain.baseDN.text(); state.realm=domain.realm.text();
    std::string raw;
    if (runAsRootCaptured({"ldapsearch","-x","-LLL","-o","ldif-wrap=no","-H",SAMBA_LDAPI_URL,
            "-b","","-s","base","(objectClass=*)","defaultNamingContext","configurationNamingContext",
            "domainFunctionality","forestFunctionality","dsServiceName"},raw)!=0) return false;
    Record root=parseLdifRecord(raw); // RootDSE has an empty DN.
    state.config=first(root,"configurationnamingcontext");
    if (state.config.empty() || fold(first(root,"defaultnamingcontext"))!=fold(state.base)) return false;
    if (!pso::integer(first(root,"domainfunctionality"),state.domainLevel) ||
        !pso::integer(first(root,"forestfunctionality"),state.forestLevel)) return false;
    std::vector<Record> rows;
    if (!search(state.base,"base","(objectClass=domainDNS)",{"objectSid"},rows) || rows.size()!=1) return false;
    state.domainSid=msa::sid(first(rows[0],"objectsid"));
    if (state.domainSid.compare(0,9,"S-1-5-21-")!=0) return false;
    // The feature is gated by profile, actual domain AND forest level, and the
    // real native CLI on this host. No implicit upgrade or level raise.
    bool dcWritable=false;
    const auto ntds=first(root,"dsservicename");
    if (!ntds.empty() && search(ntds,"base","(objectClass=nTDSDSA)",{"msDS-isRODC"},rows) && rows.size()==1) {
        auto rodc=first(rows[0],"msds-isrodc");
        if (rows[0].count("msds-isrodc")<=1 &&
            search(adops::dnRest(ntds),"base","(objectClass=server)",{"serverReference"},rows) && rows.size()==1) {
            const auto computer=first(rows[0],"serverreference");
            int64_t uac;
            if (!computer.empty() && search(computer,"base","(objectClass=computer)",{"userAccountControl"},rows) &&
                rows.size()==1 && pso::integer(first(rows[0],"useraccountcontrol"),uac))
                dcWritable=msa::writableDC(rodc,uac);
        }
    }
    if (dcWritable && ice2kedition::tools()>=ice2kedition::Srv12 && msa::writeLevels(state.domainLevel,state.forestLevel)) {
        raw.clear();
        state.writable=runAsRootCaptured({"samba-tool","service-account","list"},raw)==0;
    }
    if (state.writable) {
        const std::string base="CN=Master Root Keys,CN=Group Key Distribution Service,CN=Services,"+state.config;
        state.keysReadable=search(base,"base","(objectClass=*)",{"dn"},rows) && rows.size()==1 &&
            search(base,"sub","(objectClass=msKds-ProvRootKey)",{"name","msKds-UseStartTime","msKds-CreateTime"},state.keys);
        for (auto& key:state.keys) {
            int64_t start,created;
            if (!msa::keyMetadata(key,start,created)) state.keysReadable=false;
        }
    }
    return true;
}
inline std::string keyStatus(const State& state) {
    if (!state.writable) return "Nur Lesen: gMSA benötigt Profil und AD-Funktionsebenen ab 2012 sowie einen schreibbaren DC mit nativer Samba-Unterstützung.";
    if (!state.keysReadable) return "KDS-Stammschlüssel nicht lesbar – neue gMSA gesperrt.";
    if (state.keys.empty()) return "Keine KDS-Stammschlüssel vorhanden.";
    if (!state.usable()) return "KDS-Schlüssel vorhanden, aber noch nicht verwendbar (Wartezeit mindestens 10 Stunden).";
    return "Verwendbarer KDS-Stammschlüssel am lokalen DC vorhanden.";
}
inline bool getTrustees(FXWindow* owner,const Record& r,std::vector<std::string>& values) {
    std::string raw;
    if (!run(owner,msa::membership("show",first(r,"samaccountname")),raw)) return false;
    if (!msa::parseMembership(raw,first(r,"dn"),values))
        return error(owner,"Samba konnte die Berechtigungsliste nicht eindeutig ausgeben. Änderungen gesperrt.");
    return true;
}
inline bool lookup(const std::string& base,const std::string& filter,const std::vector<std::string>& attrs,
                   std::vector<Record>& rows) {
    return search(base,"sub",filter,attrs,rows);
}
inline const std::vector<std::string>& principalAttrs() {
    static const std::vector<std::string> a={"objectClass","objectGUID","objectSid","sAMAccountName","groupType","member","uSNChanged"};
    return a;
}
inline bool principal(const State& s,const std::string& account,Record& r) {
    if (!pso::safeName(account)) return false;
    std::vector<Record> rows;
    if (!lookup(s.base,"(sAMAccountName="+ldapFilterEscape(account)+")",principalAttrs(),rows) || rows.size()!=1 ||
        fold(first(rows[0],"samaccountname"))!=fold(account) || first(rows[0],"objectguid").size()!=16 ||
        first(rows[0],"usnchanged").empty() || !msa::domainPrincipal(msa::sid(first(rows[0],"objectsid")),s.domainSid)) return false;
    r=rows[0]; return true;
}
// Restrict new grants to individual computer accounts and dedicated global
// security groups whose direct members are domain computers. No nesting,
// broad built-in groups, regular users, external SIDs or partial LDAP ranges.
inline bool eligible(const State& s,const Record& r) {
    if (!msa::safePrincipal(r,s.domainSid)) return false;
    if (msa::computer(r)) return true;
    for (auto& kv:r) if (kv.first.compare(0,7,"member;")==0) return false;
    auto range=r.equal_range("member");
    if (std::distance(range.first,range.second)>256) return false;
    std::vector<Record> rows;
    const auto sid=msa::sid(first(r,"objectsid"));
    const auto rid=sid.substr(sid.find_last_of('-')+1);
    // Primary-group membership is not listed in member.
    if (!lookup(s.base,"(primaryGroupID="+rid+")",{"objectGUID"},rows) || !rows.empty()) return false;
    for (auto it=range.first;it!=range.second;++it) {
        if (!search(it->second,"base","(objectClass=*)",{"objectClass","objectGUID","objectSid"},rows) ||
            rows.size()!=1 || !msa::computer(rows[0]) || !msa::safePrincipal(rows[0],s.domainSid)) return false;
    }
    return true;
}
inline bool unique(const State& s,const std::string& account,const std::string& dns,const Record* old=nullptr) {
    std::vector<Record> rows;
    if (!lookup(s.base,"(|(sAMAccountName="+ldapFilterEscape(account)+")(dNSHostName="+ldapFilterEscape(dns)+"))",
                {"objectGUID"},rows)) return false;
    for (auto& r:rows) if (!old || first(r,"objectguid")!=first(*old,"objectguid")) return false;
    return true;
}
inline void report(FXWindow* owner,const std::string& title,const std::string& value) {
    psopanel::report(owner,title,value);
}
inline std::string keyInfo(const State& s) {
    auto utc=[](int64_t ticks) {
        std::time_t seconds=static_cast<std::time_t>(ticks/msa::ticksPerSec-msa::ntEpoch);
        char buf[64]; auto* t=std::gmtime(&seconds);
        if (!t || !std::strftime(buf,sizeof(buf),"%Y-%m-%d %H:%M:%S UTC",t)) return std::string("Zeit nicht darstellbar");
        return std::string(buf);
    };
    std::string v=keyStatus(s)+"\n";
    if (s.keysReadable) for (auto& k:s.keys) {
        int64_t start,created;
        if (!msa::keyMetadata(k,start,created)) continue;
        v+="\n"+first(k,"name")+"\nErstellt: "+utc(created)+"\nNutzbar ab (AD): "+utc(start)+
           "\n"+(msa::usableKey(k,std::time(nullptr))?"Lokale Zeitprüfung bestanden":"Warten / Zeit und Replikation prüfen")+"\n";
    }
    return v;
}
inline bool stillCurrent(const DomainInfo& domain,const State& s,const Record* old,const std::string& account,
                         State& fresh,std::vector<Record>& rows) {
    if (!loadState(domain,fresh) || !fresh.writable || fresh.base!=s.base || fresh.config!=s.config ||
        fresh.domainSid!=s.domainSid || !inventory(s.base,rows)) return false;
    auto* r=find(rows,account);
    return old?(r && pso::same(*old,*r)):!r;
}
inline bool form(FXWindow* owner,const State& s,bool create,std::string& account,std::string& hostname,int& days) {
    ice2kui::Dlg d(owner,create?"Neues gruppenverwaltetes Dienstkonto":"DNS-Hostname ändern");
    auto row=[&](const char* title,const std::string& value) {
        auto* line=new FXHorizontalFrame(&d,LAYOUT_FILL_X);
        new FXLabel(line,title,NULL,JUSTIFY_LEFT|LAYOUT_FIX_WIDTH,0,0,185,0);
        auto* f=new FXTextField(line,36,NULL,0,FRAME_SUNKEN|FRAME_THICK|LAYOUT_FILL_X);
        f->setText(value.c_str()); return f;
    };
    auto* n=row(create?"Name (ohne $)":"Anmeldename",account); if (!create) n->disable();
    auto* h=row("DNS-Hostname (FQDN)",hostname);
    FXTextField* i=nullptr;
    if (create) i=row("Kennwortintervall (Tage)",std::to_string(days));
    new FXLabel(&d,create?"Samba erzeugt das Kennwort automatisch.\nZunächst keine zusätzlichen Hosts oder Gruppen berechtigt.\n"
                       "Nativer Standard-Administratorzugriff bleibt bestehen.\nDNS, SPNs und Dienste werden nicht eingerichtet."
                       :"Dienstabhängigkeiten und SPNs vor einer DNS-Namensänderung prüfen.\n"
                        "Das Kennwortintervall bleibt unverändert.",NULL,JUSTIFY_LEFT);
    d.okCancel([&]{
        std::string entered=n->getText().text(), dns=h->getText().text();
        int interval=days;
        if ((create && (!msa::name(entered)||!pso::bounded(i->getText().text(),interval,1,365))) ||
             !msa::fqdn(dns,s.realm)) return d.fail("Name: 1–15 ASCII-Buchstaben, Ziffern oder innere Bindestriche.\n"
                "DNS-Hostname: gültiger FQDN in dieser Domäne. Intervall: 1–365 Tage.");
        account=create?entered+"$":entered; hostname=dns; days=interval; return true;
    });
    return d.execute(PLACEMENT_OWNER)!=0;
}
inline void manage(FXWindow* owner,const DomainInfo& domain) {
    enum Action {Close,New,Details,Edit,Grant,Revoke,Delete,Keys,CreateKey,Refresh};
    std::string previous;
    for (;;) {
        State s;
        std::vector<Record> rows;
        if (!loadState(domain,s)||!inventory(s.base,rows)) {
            error(owner,"Lokaler Samba-DC, RootDSE oder Dienstkonten nicht vollständig lesbar. Keine Änderung."); return;
        }
        if (ice2kedition::tools()<ice2kedition::Srv12)
            rows.erase(std::remove_if(rows.begin(),rows.end(),[](const auto& r){return msa::gmsa(r);}),rows.end());
        ice2kui::Dlg d(owner,"Verwaltete Dienstkonten");
        new FXLabel(&d,keyStatus(s).c_str(),NULL,JUSTIFY_LEFT);
        new FXLabel(&d,"Anmeldename · Typ · DNS-Hostname · Kennwortintervall (Tage)");
        auto* list=new FXList(&d,NULL,0,LIST_BROWSESELECT|FRAME_SUNKEN|FRAME_THICK|LAYOUT_FIX_WIDTH|LAYOUT_FIX_HEIGHT,0,0,700,245);
        int selected=0;
        for (size_t j=0;j<rows.size();++j) {
            auto& r=rows[j]; const auto account=first(r,"samaccountname");
            list->appendItem((account+"    "+(msa::gmsa(r)?"gMSA":"MSA (nur Lesen)")+"    "+
                first(r,"dnshostname")+"    "+first(r,"msds-managedpasswordinterval")).c_str());
            if (account==previous) selected=static_cast<int>(j);
        }
        if (!rows.empty()) list->setCurrentItem(selected);
        else new FXLabel(&d,"Keine Dienstkonten in diesem Profil vorhanden.",NULL,JUSTIFY_LEFT);
        Action act=Close;
        auto button=[&](FXComposite* p,const char* label,Action a,bool enable) {
            auto* b=d.button(p,label,[&,a]{act=a;d.finish(true);},LAYOUT_FILL_X);
            if (!enable) b->disable();
        };
        auto* b=new FXHorizontalFrame(&d,LAYOUT_FILL_X|PACK_UNIFORM_WIDTH);
        button(b,"Neue gMSA...",New,s.writable&&s.usable());
        button(b,"Details...",Details,!rows.empty());
        button(b,"DNS-Hostname ändern...",Edit,s.writable&&!rows.empty());
        button(b,"Löschen...",Delete,s.writable&&!rows.empty());
        auto* c=new FXHorizontalFrame(&d,LAYOUT_FILL_X|PACK_UNIFORM_WIDTH);
        button(c,"Abruf erlauben...",Grant,s.writable&&!rows.empty());
        button(c,"Abruf entziehen...",Revoke,s.writable&&!rows.empty());
        button(c,"KDS-Schlüssel...",Keys,s.writable);
        button(c,"Ersten KDS-Schlüssel erstellen...",CreateKey,s.writable&&s.keysReadable&&s.keys.empty());
        auto* end=new FXHorizontalFrame(&d,LAYOUT_FILL_X);
        button(end,"Aktualisieren",Refresh,true); button(end,"Schließen",Close,true);
        if (!d.execute(PLACEMENT_OWNER)||act==Close) return;
        if (act==Refresh) continue;
        if (act==Keys) { report(owner,"KDS-Stammschlüssel – nur Metadaten",keyInfo(s)); continue; }
        if (act==CreateKey) {
            if (!confirm(owner,"Der erste KDS-Stammschlüssel gilt für die gesamte Gesamtstruktur.\n"
                "Nur einmal und koordiniert auf einem DC erstellen. Native Samba-Wartezeit, kein Rückdatieren.\n"
                "Replikation auf alle DCs und mindestens 10 Stunden Wartezeit vor Nutzung prüfen. Erstellen?")) continue;
            State fresh;
            if (!loadState(domain,fresh)||!fresh.writable||!fresh.keysReadable||!fresh.keys.empty()||fresh.config!=s.config) {
                error(owner,"KDS-Zustand hat sich geändert oder ist nicht eindeutig lesbar."); continue;
            }
            std::string raw;
            if (!run(owner,{"samba-tool","domain","kds","root-key","create"},raw)) continue;
            State after;
            if (!loadState(domain,after)||!after.keysReadable||after.keys.size()!=1)
                error(owner,"Erstellung gemeldet, aber Rückleseprüfung nicht eindeutig. Nicht wiederholen!");
            else report(owner,"KDS-Stammschlüssel erstellt – Wartestatus",keyInfo(after));
            continue;
        }
        bool create=act==New;
        int idx=list->getCurrentItem();
        if (!create && (idx<0||static_cast<size_t>(idx)>=rows.size())) continue;
        Record old=create?Record{}:rows[idx];
        std::string account=create?"":first(old,"samaccountname"), dns=create?"":first(old,"dnshostname");
        previous=account;
        if (act==Details) {
            std::string v="Anmeldename: "+account+"\nTyp: "+(msa::gmsa(old)?"gMSA":"MSA (nur Lesen)")+
              "\nDN: "+first(old,"dn")+"\nDNS-Hostname: "+dns+"\nKennwortintervall: "+first(old,"msds-managedpasswordinterval")+" Tage\n";
            auto spn=old.equal_range("serviceprincipalname");
            v+="\nService Principal Names (nur Lesen):\n";
            for (auto it=spn.first;it!=spn.second;++it) v+=it->second+"\n";
            if (msa::gmsa(old)&&msa::sam(account)) {
                std::vector<std::string> trustees;
                if (getTrustees(owner,old,trustees)) {
                    v+="\nDirekte Abrufberechtigungen (keine Kennwörter):\n";
                    for (auto& t:trustees) v+=t+"\n";
                    if (trustees.empty()) v+="Keine\n";
                } else v+="\nAbrufliste nicht lesbar.\n";
            }
            report(owner,"Dienstkonto "+account,v); continue;
        }
        if (!s.writable || (!create && (!msa::gmsa(old)||!msa::sam(account)||first(old,"msds-groupmsamembership").empty()))) {
            error(owner,"Dieses Konto kann nicht sicher über die native gMSA-Verwaltung bearbeitet werden. Nur Details."); continue;
        }
        int days=30;
        Record trustee; std::string targetName;
        std::vector<std::string> before;
        if (create||act==Edit) {
            if (create&&!s.usable()) {error(owner,"Kein verwendbarer KDS-Stammschlüssel.");continue;}
            if (!form(owner,s,create,account,dns,days)) continue;
            if (!create&&fold(dns)==fold(first(old,"dnshostname"))) continue;
            if (!unique(s,account,dns,create?nullptr:&old)) {error(owner,"Name/DNS-Hostname ist bereits vergeben oder nicht eindeutig prüfbar.");continue;}
            if (!confirm(owner,(create?"Neues gMSA anlegen: ":"DNS-Hostname des Dienstkontos ändern: ")+account+"\n"+dns+"\nFortfahren?")) continue;
        } else if (act==Grant||act==Revoke) {
            if (!getTrustees(owner,old,before)) continue;
            if (act==Revoke) {
                std::string v="Aktuell direkt berechtigt:\n";
                for (auto& t:before) v+=t+"\n";
                report(owner,"Direkte Abrufberechtigungen",v);
            }
            FXString input;
            if (!mmc::askText(owner,act==Grant?"Abruf erlauben":"Abruf entziehen",
                    "Anmeldename (sAMAccountName; Computer mit $):",input,true)) continue;
            targetName=input.text();
            if (!principal(s,targetName,trustee) || (act==Grant&&!eligible(s,trustee))) {
                error(owner,"Ziel nicht eindeutig zulässig. Neue Freigaben nur an lokale Domänencomputer oder eigens angelegte globale Sicherheitsgruppen mit ausschließlich direkten Computermitgliedern (max. 256).");continue;
            }
            bool already=std::find(before.begin(),before.end(),fold(first(trustee,"dn")))!=before.end();
            if (already==(act==Grant)) {error(owner,"Die direkte Abrufberechtigung hat bereits den gewünschten Zustand.");continue;}
            std::string msg=(act==Grant?"Kennwortabruf erlauben für: ":"Kennwortabruf entziehen für: ")+first(trustee,"dn")+
                "\nDienstkonto: "+account+"\nSID: "+msa::sid(first(trustee,"objectsid"))+
                "\nDas berechtigt zur Nutzung der Dienstidentität bzw. verändert den Zugriff.\n"
                "Gruppenmitgliedschaft, Replikation und bereits ausgegebene Anmeldedaten separat beachten.";
            if (!confirm(owner,msg)) continue;
        } else if (act==Delete) {
            FXString input;
            if (!mmc::askText(owner,"Dienstkonto löschen",
                ("Dienste können ausfallen. Zum endgültigen Löschen "+account+" eingeben:").c_str(),input,true)||
                std::string(input.text())!=account) continue;
        } else continue;
        State fresh; std::vector<Record> current;
        if (!stillCurrent(domain,s,create?nullptr:&old,account,fresh,current)) {error(owner,"Domäne oder Dienstkonto wurde verändert/ist nicht mehr lesbar.");continue;}
        if (create&&(!fresh.usable()||!unique(fresh,account,dns))) {error(owner,"KDS oder Name nicht mehr eindeutig.");continue;}
        if (act==Edit&&!unique(fresh,account,dns,&old)) {error(owner,"DNS-Hostname nicht mehr verfügbar.");continue;}
        if (act==Grant||act==Revoke) {
            Record checked; std::vector<std::string> seen;
            if (!principal(fresh,targetName,checked)||!pso::same(trustee,checked)||
                (act==Grant&&!eligible(fresh,checked))||!getTrustees(owner,old,seen)||seen!=before) {
                error(owner,"Zielkonto oder Berechtigungen wurden inzwischen verändert."); continue;
            }
        }
        std::vector<std::string> command;
        if (create) command=msa::create(account.substr(0,account.size()-1),dns,s.realm,days);
        else if (act==Edit) command=msa::update(account,dns,s.realm);
        else if (act==Delete) command=msa::remove(account);
        else command=msa::membership(act==Grant?"add":"remove",account,msa::sid(first(trustee,"objectsid")),s.domainSid);
        std::string raw;
        if (!run(owner,command,raw)) continue;
        std::vector<Record> after; bool ok=inventory(s.base,after);
        auto* saved=ok?find(after,account):nullptr;
        if (ok&&act==Delete) {
            ok=!saved && std::none_of(after.begin(),after.end(),[&](const auto& r){return first(r,"objectguid")==first(old,"objectguid");});
        } else if (ok&&saved&&msa::gmsa(*saved)) {
            ok=create||first(*saved,"objectguid")==first(old,"objectguid");
            if (create||act==Edit) {
                ok=ok&&fold(first(*saved,"dnshostname"))==fold(dns);
                if (create) {
                    int interval;
                    ok=ok&&pso::bounded(first(*saved,"msds-managedpasswordinterval"),interval,1,365)&&interval==days;
                    // Samba's default ACL grants the domain Administrator (RID 500).
                    // Confirm no extra retrieval principal has been added at creation.
                    std::vector<std::string> granted;
                    ok=ok&&getTrustees(owner,*saved,granted)&&granted.size()==1;
                    if (ok) {
                        auto expected=fold(s.domainSid+"-500");
                        if (granted[0]!="<sid="+expected+">") {
                            std::vector<Record> administrators;
                            ok=search(granted[0],"base","(objectClass=*)",{"objectSid"},administrators)&&administrators.size()==1 &&
                                fold(msa::sid(first(administrators[0],"objectsid")))==expected;
                        }
                    }
                } else ok=ok&&first(*saved,"msds-groupmsamembership")==first(old,"msds-groupmsamembership")&&
                    first(*saved,"msds-managedpasswordinterval")==first(old,"msds-managedpasswordinterval");
            } else {
                std::vector<std::string> got;
                ok=ok&&getTrustees(owner,*saved,got)&&msa::membershipChange(before,got,first(trustee,"dn"),act==Grant);
            }
        } else ok=false;
        if (!ok) error(owner,"Samba meldet Erfolg, aber lokale Rückleseprüfung nicht bestätigt. Zustand prüfen; nicht blind erneut ausführen.");
        else ice2kui::information(owner,MBOX_OK,"Verwaltete Dienstkonten","Änderung am lokalen DC verifiziert. Replikation und Dienstanmeldung separat prüfen.");
        previous=account;
    }
}
} // namespace msapanel
