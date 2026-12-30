// Included after existing dsadmin LDAP, credentials and MSA helpers.
#pragma once
#include "rodc.h"
#include "../common/ui/dlg.h"
#include <fstream>
#include <memory>
namespace rodcpanel {
using rodc::Record; using rodc::first; using rodc::fold; using psopanel::search;
inline bool fail(FXWindow* owner,const std::string& msg) {
    ice2kui::error(owner,MBOX_OK,"Active Directory","%s",msg.c_str()); return false;
}
inline const std::vector<std::string>& attrs() {
    static const std::vector<std::string> a={"objectClass","objectGUID","sAMAccountName","dNSHostName",
        "userAccountControl","msDS-KrbTgtLink","uSNChanged",rodc::allow,rodc::deny};
    return a;
}
inline bool state(const DomainInfo& domain,std::string& sid) {
    if (!domain.isDC || !g_haveRoot || localAdRole()!=ice2kdc::Writable || domain.baseDN.empty()) return false;
    std::vector<Record> rows;
    int64_t level;
    if (!search(domain.baseDN.text(),"base","(objectClass=domainDNS)",{"objectSid","msDS-Behavior-Version"},rows) ||
        rows.size()!=1 || !pso::integer(first(rows[0],"msds-behavior-version"),level) || level<3) return false;
    sid=msa::sid(first(rows[0],"objectsid"));
    return sid.compare(0,9,"S-1-5-21-")==0;
}
inline bool denySids(const Record& r,std::set<std::string>& values) {
    values.clear();
    auto range=r.equal_range(fold(rodc::deny));
    for (auto i=range.first;i!=range.second;++i) {
        std::vector<Record> rows;
        if (!search(i->second,"base","(objectClass=*)",{"objectSid"},rows) || rows.size()!=1) return false;
        auto sid=msa::sid(first(rows[0],"objectsid"));
        if (sid.empty()) return false;
        values.insert(sid);
    }
    return true;
}
inline bool principal(const std::string& base,const std::string& account,Record& row) {
    if (!pso::safeName(account)) return false;
    std::vector<Record> rows;
    // tokenGroups is calculated on BASE reads, never treat missing as empty.
    if (!search(base,"sub","(sAMAccountName="+ldapFilterEscape(account)+")",{"objectGUID","sAMAccountName"},rows) ||
        rows.size()!=1 || first(rows[0],"objectguid").size()!=16 || fold(first(rows[0],"samaccountname"))!=fold(account)) return false;
    auto guid=first(rows[0],"objectguid"),dn=first(rows[0],"dn");
    if (!search(dn,"base","(objectClass=*)",{"objectClass","objectGUID","objectSid","sAMAccountName","uSNChanged",
        "userAccountControl","adminCount","primaryGroupID","tokenGroups","sIDHistory","groupType"},rows) ||
        rows.size()!=1 || first(rows[0],"objectguid")!=guid || fold(first(rows[0],"samaccountname"))!=fold(account) ||
        first(rows[0],"usnchanged").empty()) return false;
    row=rows[0]; return true;
}
inline bool denyPrincipal(const Record& r,const std::string& domainSid) {
    return msa::domainPrincipal(msa::sid(first(r,"objectsid")),domainSid) &&
        (msa::hasClass(r,"user") || msa::hasClass(r,"group") || msa::computer(r));
}
inline bool permitted(int act,const Record& r,const Record& target,const std::string& sid) {
    auto targetDn=fold(first(target,"dn"));
    auto allows=rodc::values(r,rodc::allow),denies=rodc::values(r,rodc::deny);
    auto targetSid=msa::sid(first(target,"objectsid"));
    std::set<std::string> protectedSids;
    if (!denySids(r,protectedSids) || !rodc::protectedDefaults(protectedSids,sid)) return false;
    // 2 add allow, 3 delete allow, 4 add deny, 5 delete deny.
    if(act==2) return !allows.count(targetDn) && rodc::ordinary(target,sid,protectedSids);
    if(act==3) return allows.count(targetDn) && rodc::mayRemoveDeny(targetSid,sid);
    if(act==4) return !denies.count(targetDn) && denyPrincipal(target,sid);
    if(act==5) return denies.count(targetDn) && rodc::mayRemoveDeny(targetSid,sid);
    return false;
}
// Lesename eines Kontos zu einem DN
struct Entry { std::string dn, attr; };
inline std::vector<Entry> entries(const Record& r) {
    std::vector<Entry> out;
    for (const char* attr:{rodc::allow,rodc::deny}) {
        auto range=r.equal_range(fold(attr));
        for(auto i=range.first;i!=range.second;++i) out.push_back({i->second,attr});
    }
    std::sort(out.begin(),out.end(),[](const Entry& a,const Entry& b){return germanLess(dnLeafName(a.dn).text(),dnLeafName(b.dn).text());});
    return out;
}
inline bool one(const std::string& dn,Record& r) {
    std::vector<Record> rows;
    if(!search(dn,"base","(objectClass=computer)",attrs(),rows)||rows.size()!=1||!rodc::isRodc(rows[0])||
       !rodc::complete(rows[0],rodc::allow)||!rodc::complete(rows[0],rodc::deny)) return false;
    r=rows[0]; return true;
}
// Einen Eintrag hinzufügen oder entfernen. Genau ein DN, kein Ersetzen der Liste.
// act: 2 zulassen, 3 Zulassung entfernen, 4 verweigern, 5 Verweigerung entfernen
inline bool change(FXWindow* owner,const DomainInfo& domain,const Record& old,int act,const std::string& account) {
    std::string sid;
    Record target;
    if(!state(domain,sid)) return fail(owner,"Benötigt einen lokalen schreibbaren Domänencontroller und die Domänenfunktionsebene Windows Server 2008.");
    if(!principal(domain.baseDN.text(),account,target)) return fail(owner,"Das Konto \""+account+"\" ließ sich nicht eindeutig lesen.");
    if(!permitted(act,old,target,sid)) return fail(owner,act==2?
        "Dieses Konto kann nicht zugelassen werden. Möglich sind einzelne Benutzer und Computer, die keiner geschützten oder verweigerten Gruppe angehören.":
        act==4?"Dieses Konto kann nicht eingetragen werden, oder es steht schon in der Liste.":"Vordefinierte Einträge schützen Administratorkonten und lassen sich hier nicht entfernen.");
    const char* attr=act<=3?rodc::allow:rodc::deny;
    const bool add=act==2||act==4;
    if(ensureAdminCreds(owner).empty()) return false;
    std::string sidNow;
    Record fresh,checked;
    if(!state(domain,sidNow)||sidNow!=sid||!one(first(old,"dn"),fresh)||!pso::same(old,fresh)||
        !principal(domain.baseDN.text(),account,checked)||!pso::same(target,checked)||!permitted(act,fresh,checked,sid))
        return fail(owner,"Die Richtlinie oder das Konto wurde inzwischen geändert. Wiederholen Sie den Vorgang.");
    std::string ldif=ldifAttrLine("dn",first(old,"dn"))+"changetype: modify\n"+(add?"add: ":"delete: ")+attr+"\n"+ldifAttrLine(attr,first(checked,"dn"))+"-\n";
    std::string log; FXString errorMsg;
    if(!runLdapChange(owner,domain.realm,ldif,false,log,errorMsg,true)) return fail(owner,errorMsg.text());
    const char* other=act<=3?rodc::deny:rodc::allow;
    auto expected=rodc::values(fresh,attr);
    if(add) expected.insert(fold(first(checked,"dn"))); else expected.erase(fold(first(checked,"dn")));
    Record after;
    if(!one(first(old,"dn"),after)||rodc::values(after,attr)!=expected||rodc::values(after,other)!=rodc::values(fresh,other))
        return fail(owner,"Die Änderung wurde gemeldet, steht aber nicht wie erwartet im Verzeichnis. Prüfen Sie die Liste, bevor Sie sie wiederholen.");
    return true;
}
inline std::string stamp(const std::string& ticks) {
    int64_t t;
    if(!pso::integer(ticks,t)||t<=0) return "Nie";
    std::time_t s=static_cast<std::time_t>(t/10000000-11644473600LL);
    char b[40]; auto* tm=std::localtime(&s);
    return tm&&std::strftime(b,sizeof b,"%d.%m.%Y %H:%M:%S",tm)?b:"";
}
inline std::string kind(const Record& r) { return msa::hasClass(r,"group")?"Gruppe":msa::hasClass(r,"computer")?"Computer":msa::hasClass(r,"user")?"Benutzer":""; }
// Zulassen, Verweigern (explizit) oder Verweigern (implizit); nach den berechneten Gruppen des Kontos
inline std::string result(const Record& policy,const Record& account) {
    std::set<std::string> token={msa::sid(first(account,"objectsid"))};
    auto t=account.equal_range("tokengroups");
    if(t.first==t.second) return "Nicht feststellbar";
    for(auto i=t.first;i!=t.second;++i) token.insert(msa::sid(i->second));
    auto hit=[&](const char* attr,bool& ok) {
        bool found=false;
        auto range=policy.equal_range(fold(attr));
        for(auto i=range.first;i!=range.second;++i) {
            std::vector<Record> rows;
            if(!search(i->second,"base","(objectClass=*)",{"objectSid"},rows)||rows.size()!=1) {ok=false;continue;}
            if(token.count(msa::sid(first(rows[0],"objectsid")))) found=true;
        }
        return found;
    };
    bool ok=true;
    if(hit(rodc::deny,ok)) return "Verweigern (explizit)";
    if(!ok) return "Nicht feststellbar";
    return hit(rodc::allow,ok)?"Zulassen":ok?"Verweigern (implizit)":"Nicht feststellbar";
}

// "Richtlinie für erweiterte Kennwortreplikation für ..." (Dialoge 337, 8948, 8949)
inline void advanced(FXWindow* owner,const DomainInfo& domain,const Record& policy,const std::vector<GroupEntry>& candidates) {
    using namespace ice2kui;
    const std::string rdn=first(policy,"dn");
    std::string computer=first(policy,"samaccountname"); if(!computer.empty()&&computer.back()=='$') computer.pop_back();
    Dlg d(owner,fx("Richtlinie für erweiterte Kennwortreplikation für "+computer));
    d.button(d.buttons(),"&Schließen",[&]{d.finish(true);},BUTTON_DEFAULT|BUTTON_INITIAL);
    auto* tabs=new FXTabBook(&d,NULL,0,TABBOOK_NORMAL|LAYOUT_FILL_X|LAYOUT_FILL_Y,0,0,0,0,0,0,0,0);
    auto page=[&](const char* title){new FXTabItem(tabs,title,NULL,TAB_TOP_NORMAL,0,0,0,0,8,8,2,2);return new FXVerticalFrame(tabs,FRAME_RAISED|FRAME_THICK|LAYOUT_FILL_X|LAYOUT_FILL_Y,0,0,0,0,10,10,10,10,0,6);};

    auto* use=page("Richtlinienverwendung");
    text(use,"Benut&zer und Computer, die den folgenden Kriterien entsprechen, anzeigen:");
    auto* which=new FXListBox(use,NULL,0,FIELD|LISTBOX_NORMAL|LAYOUT_FILL_X);
    which->appendItem("Konten, deren Kennwörter auf diesem schreibgeschützten Domänencontroller gespeichert sind");
    which->appendItem("Von diesem schreibgeschützten Domänencontroller authentifizierte Konten");
    which->setNumVisible(2);
    auto* head=row(use);
    text(head,"B&enutzer oder Computer:");
    auto* count=new FXLabel(head,"Abgerufene Objekte: 0",NULL,JUSTIFY_RIGHT|LAYOUT_RIGHT);
    auto* list=listBox(use,250,{{"Name",150},{"Domänendienstordner",220},{"Typ",80},{"Letzte Kennwortänderung",150},{"Kennwort ist abgelaufen",150}});
    std::vector<std::string> lines;
    auto load=[&]{
        list->clearItems(); lines.clear();
        const std::string attr=which->getCurrentItem()?"msDS-AuthenticatedToAccountlist":"msDS-RevealedUsers";
        std::vector<Record> rows;
        d.getApp()->beginWaitCursor();
        std::set<std::string> dns;
        bool ok=search(rdn,"base","(objectClass=computer)",{attr},rows)&&rows.size()==1&&rodc::complete(rows[0],attr);
        if(ok) { auto range=rows[0].equal_range(fold(attr)); for(auto i=range.first;i!=range.second;++i) dns.insert(rodc::plainDn(i->second)); }
        for(auto& dn:dns) {
            if(!search(dn,"base","(objectClass=*)",{"objectClass","pwdLastSet","msDS-UserPasswordExpiryTimeComputed"},rows)||rows.size()!=1) continue;
            int64_t end; const std::string e=first(rows[0],"msds-userpasswordexpirytimecomputed");
            const bool expired=pso::integer(e,end)&&end/10000000-11644473600LL<std::time(nullptr);
            lines.push_back(std::string(dnLeafName(dn).text())+"\t"+dnToFolder(dn).text()+"\t"+kind(rows[0])+"\t"+stamp(first(rows[0],"pwdlastset"))+"\t"+(e.empty()?"":expired?"Ja":"Nein"));
            list->appendItem(fx(lines.back()));
        }
        d.getApp()->endWaitCursor();
        count->setText(fx("Abgerufene Objekte: "+std::to_string(lines.size())));
        if(!ok) d.fail("Die Konten ließen sich nicht lesen.");
    };
    which->setTarget(d.on(load));
    d.button(use,"E&xportieren...",[&]{
        FXString f=FXFileDialog::getSaveFilename(&d,"Liste exportieren",fx("rodc-konten.txt"),"Textdateien (*.txt)");
        if(f.empty()) return;
        std::ofstream o(f.text());
        o<<"Name\tDomänendienstordner\tTyp\tLetzte Kennwortänderung\tKennwort ist abgelaufen\n";
        for(auto& l:lines) o<<l<<"\n";
        if(!o.flush()) d.fail("Die Datei ließ sich nicht schreiben.");
    });

    auto* res=page("Richtlinienergebnis");
    text(res,"Fügen Sie der Ansicht unten die Benutzer und Computer hinzu, für die Sie überprüfen möchten, ob sie durch die\nRichtlinie zur Kennwortreplikation auf diesem schreibgeschützten Domänencontroller zugelassen sind oder nicht.");
    auto* results=listBox(res,265,{{"Name",150},{"Domänendienstordner",240},{"Typ",80},{"Einstellung",170}});
    std::vector<std::string> chosen;
    auto show=[&]{
        results->clearItems();
        d.getApp()->beginWaitCursor();
        Record now;
        const bool ok=one(rdn,now);
        for(auto& dn:chosen) {
            std::vector<Record> rows;
            const bool read=search(dn,"base","(objectClass=*)",{"objectClass","objectSid","tokenGroups"},rows)&&rows.size()==1;
            results->appendItem(dnLeafName(dn)+"\t"+dnToFolder(dn)+"\t"+fx(read?kind(rows[0]):"")+"\t"+fx(ok&&read?result(now,rows[0]):"Nicht feststellbar"));
        }
        d.getApp()->endWaitCursor();
    };
    auto* b=row(res);
    d.button(b,"Hinzu&fügen...",[&]{
        std::vector<GroupEntry> c;
        for(auto& x:candidates) if(x.icon!=resico_users) c.push_back(x);
        GroupPickerDialog p(&d,domain.realm,c,"Benutzer oder Computer auswählen",resico_user);
        if(!p.execute(PLACEMENT_OWNER)) return;
        for(int i:p.getResult()) if(std::find(chosen.begin(),chosen.end(),c[i].dn)==chosen.end()) chosen.push_back(c[i].dn);
        show();
    });
    d.button(b,"&Aktualisieren",show);
    d.button(b,"&Löschen",[&]{int i=results->currentRow();if(i>=0&&i<(int)chosen.size()){chosen.erase(chosen.begin()+i);show();}});
    load();
    d.execute(PLACEMENT_OWNER);
}

// Registerkarte "Kennwortreplikationsrichtlinie" am Computerkonto des RODC
inline void page(ice2kui::Dlg& d,FXTabBook* tabs,const DomainInfo& domain,const std::string& dn,const std::vector<GroupEntry>& candidates) {
    using namespace ice2kui;
    new FXTabItem(tabs,"Kennwortreplikationsrichtlinie",NULL,TAB_TOP_NORMAL,0,0,0,0,8,8,2,2);
    auto* p=new FXVerticalFrame(tabs,FRAME_RAISED|FRAME_THICK|LAYOUT_FILL_X|LAYOUT_FILL_Y,0,0,0,0,10,10,10,10,0,6);
    text(p,"Dies ist ein schreibgeschützter Domänencontroller (RODC). Er speichert die Kennwörter von\nBenutzern und Computern nur, wenn die Richtlinie unten es zulässt. Verweigern hat Vorrang.");
    text(p,"&Gruppen, Benutzer und Computer:");
    auto* list=listBox(p,230,{{"Name",190},{"Domänendienstordner",190},{"Einstellung",90}},LAYOUT_FILL_Y);
    auto policy=std::make_shared<Record>();
    auto shown=std::make_shared<std::vector<Entry>>();
    auto load=[=]{
        list->clearItems();
        if(!one(dn,*policy)) {list->appendItem("Die Richtlinie ließ sich nicht vollständig lesen.\t\t");shown->clear();return;}
        *shown=entries(*policy);
        for(auto& e:*shown) {
            const unsigned char* icon=resico_users;
            for(auto& c:candidates) if(fold(c.dn)==fold(e.dn)) icon=c.icon;
            FXIcon* ic=sharedPngIcon(icon);
            list->appendItem(dnLeafName(e.dn)+"\t"+dnToFolder(e.dn)+"\t"+(e.attr==rodc::allow?"Zulassen":"Verweigern"),ic,ic);
        }
    };
    auto* b=row(p);
    d.button(b,"E&rweitert...",[=,&d]{if(!shown->empty()) advanced(&d,domain,*policy,candidates);});
    new FXFrame(b,LAYOUT_FILL_X);
    d.button(b,"Hin&zufügen...",[=,&d]{
        if(shown->empty()) return;
        Dlg q(&d,"Gruppen, Benutzer und Computer hinzufügen");
        text(&q,"Wählen Sie die Einstellung für das Konto aus, das Sie der Richtlinie hinzufügen:");
        static FXint allow=1;
        FXDataTarget t(allow);
        new FXRadioButton(&q,"&Zulassen: Die Kennwörter werden auf diesen RODC repliziert.",&t,FXDataTarget::ID_OPTION+1);
        new FXRadioButton(&q,"&Verweigern: Die Kennwörter werden nie auf diesen RODC repliziert.",&t,FXDataTarget::ID_OPTION+0);
        q.okCancel([]{return true;});
        if(!q.execute(PLACEMENT_OWNER)) return;
        std::vector<GroupEntry> c;
        for(auto& x:candidates) if(!allow||x.icon!=resico_users) c.push_back(x);
        GroupPickerDialog pick(&d,domain.realm,c,allow?"Benutzer oder Computer auswählen":"Benutzer, Computer oder Gruppen auswählen",resico_user);
        if(!pick.execute(PLACEMENT_OWNER)) return;
        for(int i:pick.getResult()) { if(!change(&d,domain,*policy,allow?2:4,c[i].sam.text())) break; load(); }
    });
    d.button(b,"En&tfernen",[=,&d]{
        const int i=list->currentRow();
        if(i<0||i>=(int)shown->size()) return;
        const Entry e=(*shown)[i];
        if(ice2kui::question(&d,MBOX_YES_NO,"Active Directory","Möchten Sie \"%s\" aus der Richtlinie entfernen?\n\nKennwörter, die schon auf dem RODC gespeichert sind, werden dadurch nicht gelöscht.",dnLeafName(e.dn).text())!=MBOX_CLICKED_YES) return;
        if(change(&d,domain,*policy,e.attr==rodc::allow?3:5,ldapiReadAttr(e.dn,"sAMAccountName"))) load();
    });
    load();
}
}
