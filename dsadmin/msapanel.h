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
        return error(owner,"Samba meldet einen Fehler:\n\n"+condenseSambaToolError(raw));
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
    if (!state.writable) return "Nur Anzeige. Zum Ändern sind tools=srv12, die Funktionsebenen Windows Server 2012\nund eine Samba-Version mit \"samba-tool service-account\" nötig.";
    if (!state.keysReadable) return "Der KDS-Stammschlüssel lässt sich nicht lesen. Neue Konten sind deshalb gesperrt.";
    if (state.keys.empty()) return "Es gibt noch keinen KDS-Stammschlüssel. Erstellen Sie ihn mit \"KDS-Schlüssel...\".";
    if (!state.usable()) return "Der KDS-Stammschlüssel ist noch nicht verwendbar. Das dauert mindestens 10 Stunden.";
    return "Der KDS-Stammschlüssel ist verwendbar.";
}
inline bool getTrustees(FXWindow* owner,const Record& r,std::vector<std::string>& values) {
    std::string raw;
    if (!run(owner,msa::membership("show",first(r,"samaccountname")),raw)) return false;
    if (!msa::parseMembership(raw,first(r,"dn"),values))
        return error(owner,"Die Liste der Berechtigten ließ sich nicht lesen.");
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
           "\n"+(msa::usableKey(k,std::time(nullptr))?"Verwendbar":"Noch nicht verwendbar")+"\n";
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
inline bool form(FXWindow* owner,const State& s,bool create,std::string& account,std::string& hostname,int& days,const Record& old) {
    using namespace ice2kui;
    Dlg d(owner,create?FXString("Neues gruppenverwaltetes Dienstkonto"):FXString("Eigenschaften von ")+account.c_str());
    const bool change=create||(s.writable&&msa::gmsa(old)&&msa::sam(account));
    auto* m=new FXMatrix(&d,2,MATRIX_BY_COLUMNS|LAYOUT_FILL_X,0,0,0,0,0,0,0,4,8,6);
    label(m,"&Name:");              auto* n=field(m,create?"":account,38);
    if(!create) n->disable();
    label(m,"&DNS-Hostname:");      auto* h=field(m,hostname,38);
    if(!change) h->disable();
    label(m,"&Kennwort ändern alle (Tage):"); auto* i=field(m,create?std::to_string(days):first(old,"msds-managedpasswordinterval"),8);
    if(!create) {
        i->disable();
        text(&d,"Dienstprinzipalnamen:");
        auto* l=listBox(&d,90,{{"Name",400}});
        auto spn=old.equal_range("serviceprincipalname");
        for(auto it=spn.first;it!=spn.second;++it) l->appendItem(fx(it->second));
        text(&d,change?"Prüfen Sie vor einer Umbenennung, welche Dienste den alten DNS-Namen verwenden.":"Dieses Konto lässt sich hier nur ansehen.");
    } else text(&d,"Das Kennwort erzeugt und wechselt das Active Directory selbst. Fügen Sie danach die Server hinzu,\ndie es abrufen dürfen. DNS-Eintrag und Dienst richten Sie getrennt ein.");
    d.okCancel([&]{
        if(!change) return true;
        std::string entered=trimmed(n->getText()), dns=trimmed(h->getText());
        int interval=days;
        if(create&&!msa::name(entered)) return d.fail("Der Name darf 1 bis 15 Zeichen lang sein und aus Buchstaben ohne Umlaute, Ziffern und Bindestrichen bestehen.");
        if(!msa::fqdn(dns,s.realm)) return d.fail("Der DNS-Hostname muss vollständig sein und zu dieser Domäne gehören.");
        if(create&&!pso::bounded(trimmed(i->getText()),interval,1,365)) return d.fail("Geben Sie eine Zahl von 1 bis 365 Tagen ein.");
        account=create?entered+"$":entered; hostname=dns; days=interval; return true;
    });
    return d.execute(PLACEMENT_OWNER)!=0&&change;
}
enum Action { New, Edit, Grant, Revoke, Delete };
inline std::string pick(FXWindow* owner,const DomainInfo& domain) {
    std::vector<GroupEntry> c;
    for (auto& e:listMemberCandidates(domain)) if (e.icon!=resico_user) c.push_back(e);
    GroupPickerDialog p(owner,domain.realm,c,"Computer oder Gruppe auswählen",resico_server);
    if (!p.execute(PLACEMENT_OWNER) || p.getResult().empty()) return "";
    if (p.getResult().size()>1) { error(owner,"Es kann nur ein Objekt ausgewählt werden."); return ""; }
    return c[p.getResult()[0]].sam.text();
}
inline void createKey(FXWindow* owner,const DomainInfo& domain,const State& s) {
            if (!confirm(owner,"Der KDS-Stammschlüssel gilt für die gesamte Gesamtstruktur und wird nur einmal gebraucht.\n"
                "Verwenden lässt er sich erst nach mindestens 10 Stunden, wenn alle Domänencontroller ihn haben.\n\n"
                "Möchten Sie den Schlüssel erstellen?")) return;
            State fresh;
            if (!loadState(domain,fresh)||!fresh.writable||!fresh.keysReadable||!fresh.keys.empty()||fresh.config!=s.config) {
                error(owner,"Es gibt inzwischen einen KDS-Stammschlüssel, oder er lässt sich nicht lesen."); return;
            }
            std::string raw;
            if (!run(owner,{"samba-tool","domain","kds","root-key","create"},raw)) return;
            State after;
            if (!loadState(domain,after)||!after.keysReadable||after.keys.size()!=1)
                error(owner,"Samba hat den Schlüssel gemeldet, er steht aber nicht wie erwartet im Verzeichnis. Erstellen Sie keinen zweiten, bevor das geklärt ist.");
            else report(owner,"KDS-Stammschlüssel erstellt",keyInfo(after));
}
inline void perform(FXWindow* owner,const DomainInfo& domain,const State& s,const std::vector<Record>& rows,int act,int idx,const std::string& member) {
        bool create=act==New;
                if (!create && (idx<0||static_cast<size_t>(idx)>=rows.size())) return;
        Record old=create?Record{}:rows[idx];
        std::string account=create?"":first(old,"samaccountname"), dns=create?"":first(old,"dnshostname");
        if (!s.writable || (!create && (!msa::gmsa(old)||!msa::sam(account)||first(old,"msds-groupmsamembership").empty()))) {
            error(owner,"Dieses Konto lässt sich hier nur ansehen."); return;
        }
        int days=30;
        Record trustee; std::string targetName;
        std::vector<std::string> before;
        if (create||act==Edit) {
            if (create&&!s.usable()) {error(owner,"Kein verwendbarer KDS-Stammschlüssel.");return;}
            if (!form(owner,s,create,account,dns,days,old)) return;
            if (!create&&fold(dns)==fold(first(old,"dnshostname"))) return;
            if (!unique(s,account,dns,create?nullptr:&old)) {error(owner,"Der Name oder der DNS-Hostname ist schon vergeben.");return;}
            if (!confirm(owner,(create?"Neues gMSA anlegen: ":"DNS-Hostname des Dienstkontos ändern: ")+account+"\n"+dns+"\nFortfahren?")) return;
        } else if (act==Grant||act==Revoke) {
            if (!getTrustees(owner,old,before)) return;
            targetName=member.empty()?pick(owner,domain):member;
            if (targetName.empty()) return;
            if (!principal(s,targetName,trustee) || (act==Grant&&!eligible(s,trustee))) {
                error(owner,"Wählen Sie einen Computer dieser Domäne oder eine globale Sicherheitsgruppe aus, die nur Computer enthält (höchstens 256).");return;
            }
            bool already=std::find(before.begin(),before.end(),fold(first(trustee,"dn")))!=before.end();
            if (already==(act==Grant)) {error(owner,"Das Konto steht schon in der Liste.");return;}
            std::string msg=(act==Grant?"Kennwortabruf erlauben für: ":"Kennwortabruf entziehen für: ")+first(trustee,"dn")+
                "\nDienstkonto: "+account+"\nSID: "+msa::sid(first(trustee,"objectsid"))+
                "\nDas berechtigt zur Nutzung der Dienstidentität bzw. verändert den Zugriff.\n"
                "Gruppenmitgliedschaft, Replikation und bereits ausgegebene Anmeldedaten separat beachten.";
            if (!confirm(owner,msg)) return;
        } else if (act==Delete) {
            if (!confirm(owner,"Dienste, die sich mit \""+account+"\" anmelden, laufen danach nicht mehr. Möchten Sie das Dienstkonto löschen?")) return;
        } else return;
        State fresh; std::vector<Record> current;
        if (!stillCurrent(domain,s,create?nullptr:&old,account,fresh,current)) {error(owner,"Das Dienstkonto wurde inzwischen geändert. Wiederholen Sie den Vorgang.");return;}
        if (create&&(!fresh.usable()||!unique(fresh,account,dns))) {error(owner,"Der Name ist inzwischen vergeben, oder der KDS-Stammschlüssel fehlt.");return;}
        if (act==Edit&&!unique(fresh,account,dns,&old)) {error(owner,"Der DNS-Hostname ist inzwischen vergeben.");return;}
        if (act==Grant||act==Revoke) {
            Record checked; std::vector<std::string> seen;
            if (!principal(fresh,targetName,checked)||!pso::same(trustee,checked)||
                (act==Grant&&!eligible(fresh,checked))||!getTrustees(owner,old,seen)||seen!=before) {
                error(owner,"Die Berechtigungen wurden inzwischen geändert. Wiederholen Sie den Vorgang."); return;
            }
        }
        std::vector<std::string> command;
        if (create) command=msa::create(account.substr(0,account.size()-1),dns,s.realm,days);
        else if (act==Edit) command=msa::update(account,dns,s.realm);
        else if (act==Delete) command=msa::remove(account);
        else command=msa::membership(act==Grant?"add":"remove",account,msa::sid(first(trustee,"objectsid")),s.domainSid);
        std::string raw;
        if (!run(owner,command,raw)) return;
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
        if (!ok) error(owner,"Samba hat die Änderung gemeldet, sie steht aber nicht wie erwartet im Verzeichnis. Prüfen Sie das Konto, bevor Sie sie wiederholen.");
}
inline void manage(FXWindow* owner,const DomainInfo& domain) {
    using namespace ice2kui;
    State s;
    std::vector<Record> rows;
    std::vector<std::string> trustees;
    Dlg d(owner,"Verwaltete Dienstkonten");
    d.button(d.buttons(),"Schließen",[&]{d.finish(true);},BUTTON_DEFAULT|BUTTON_INITIAL);
    auto* status=text(&d," ");
    auto* upper=row(&d);
    auto* p=new FXVerticalFrame(upper,LAYOUT_FILL_X,0,0,0,0,0,0,0,0,0,0);
    auto* list=listBox(p,150,{{"Name",130},{"Typ",150},{"DNS-Hostname",230},{"Kennwortwechsel",110}});
    auto* side=new FXVerticalFrame(upper,PACK_UNIFORM_WIDTH,0,0,0,0,0,0,0,0,0,6);
    text(&d,"&Kennwort darf abgerufen werden von:");
    auto* lower=row(&d);
    p=new FXVerticalFrame(lower,LAYOUT_FILL_X,0,0,0,0,0,0,0,0,0,0);
    auto* who=listBox(p,110,{{"Name",220},{"Domänendienstordner",380}});
    auto* side2=new FXVerticalFrame(lower,PACK_UNIFORM_WIDTH,0,0,0,0,0,0,0,0,0,6);
    std::vector<FXButton*> writers;
    auto showWho=[&]{
        who->clearItems(); trustees.clear();
        const int i=list->currentRow();
        if (i<0||i>=(int)rows.size()||!s.writable||!msa::gmsa(rows[i])||!msa::sam(first(rows[i],"samaccountname"))) return;
        if (!getTrustees(&d,rows[i],trustees)) return;
        for (auto& t:trustees) who->appendItem(fx(t.compare(0,5,"<sid=")==0?t:std::string(dnLeafName(t).text())+"\t"+dnToFolder(t).text()));
    };
    auto load=[&](const std::string& keep){
        list->clearItems();
        if (!loadState(domain,s)||!inventory(s.base,rows)) { rows.clear(); s.writable=false; d.fail("Der Domänencontroller oder die Dienstkonten ließen sich nicht vollständig lesen."); }
        if (ice2kedition::tools()<ice2kedition::Srv12)
            rows.erase(std::remove_if(rows.begin(),rows.end(),[](const auto& r){return msa::gmsa(r);}),rows.end());
        int sel=0;
        for (size_t i=0;i<rows.size();++i) {
            auto& r=rows[i]; const std::string a=first(r,"samaccountname"),t=first(r,"msds-managedpasswordinterval");
            list->appendItem(fx(a+"\t"+(msa::gmsa(r)?"Gruppenverwaltet (gMSA)":"Verwaltet (MSA)")+"\t"+first(r,"dnshostname")+"\t"+(t.empty()?"":"alle "+t+" Tage")));
            if (a==keep) sel=(int)i;
        }
        if (!rows.empty()) list->selectRow(sel);
        status->setText(fx(keyStatus(s)));
        for (auto* b:writers) setOn(b,s.writable);
        showWho();
    };
    auto act=[&](int a,const std::string& member){
        const int i=list->currentRow();
        if (a!=New&&(i<0||i>=(int)rows.size())) { d.fail("Wählen Sie ein Dienstkonto aus."); return; }
        const std::string keep=a==New?"":first(rows[i],"samaccountname");
        perform(&d,domain,s,rows,a,i,member);
        load(keep);
    };
    list->setTarget(d.on(showWho,SEL_SELECTED));
    writers.push_back(d.button(side,"&Neu...",[&]{
        if (!s.usable()) { d.fail(keyStatus(s)); return; }
        act(New,"");
    }));
    d.button(side,"&Eigenschaften",[&]{
        const int i=list->currentRow();
        if (i<0||i>=(int)rows.size()) { d.fail("Wählen Sie ein Dienstkonto aus."); return; }
        if (s.writable&&msa::gmsa(rows[i])&&msa::sam(first(rows[i],"samaccountname"))) { act(Edit,""); return; }
        std::string a=first(rows[i],"samaccountname"),h=first(rows[i],"dnshostname"); int days=30;
        form(&d,s,false,a,h,days,rows[i]);
    });
    writers.push_back(d.button(side,"&Löschen",[&]{act(Delete,"");}));
    writers.push_back(d.button(side,"KDS-&Schlüssel...",[&]{
        if (!s.keysReadable||!s.keys.empty()) { report(&d,"KDS-Stammschlüssel",keyInfo(s)); return; }
        createKey(&d,domain,s);
        load("");
    }));
    writers.push_back(d.button(side2,"&Hinzufügen...",[&]{act(Grant,"");}));
    writers.push_back(d.button(side2,"En&tfernen",[&]{
        const int i=who->currentRow();
        if (i<0||i>=(int)trustees.size()) { d.fail("Wählen Sie einen Eintrag aus."); return; }
        const std::string sam=trustees[i].compare(0,5,"<sid=")==0?"":ldapiReadAttr(trustees[i],"sAMAccountName");
        if (sam.empty()) d.fail("Das Konto ließ sich nicht lesen."); else act(Revoke,sam);
    }));
    load("");
    d.execute(PLACEMENT_OWNER);
}
} // namespace msapanel
