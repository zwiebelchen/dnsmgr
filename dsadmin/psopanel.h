// Included after dsadmin's existing local LDAPI / root / UI helpers.
#pragma once
#include "pso.h"
#include "../common/ui/dlg.h"

namespace psopanel {
inline bool search(const std::string& base, const char* scope, const std::string& filter,
                   const std::vector<std::string>& attrs, std::vector<pso::Record>& rows) {
    std::vector<FXString> args = {"ldapsearch","-x","-LLL","-o","ldif-wrap=no",
        "-H",SAMBA_LDAPI_URL,"-b",base.c_str(),"-s",scope,filter.c_str()};
    for (auto& attr : attrs) args.push_back(attr.c_str());
    std::string raw;
    rows.clear();
    if (runAsRootCaptured(args,raw)!=0) return false;
    std::string block;
    auto flush=[&]() {
        auto r=parseLdifRecord(block);
        if (!pso::first(r,"dn").empty()) rows.push_back(r);
        block.clear();
    };
    for (auto& l : splitLines(raw)) {
        if (l.empty()) flush();
        else if (l[0]!='#') block+=l+"\n";
    }
    flush();
    return true;
}
inline std::string container(const std::string& base) {
    return "CN=Password Settings Container,CN=System,"+base;
}
inline bool available(const std::string& base) {
    std::vector<pso::Record> rows;
    int64_t level;
    return search(base,"base","(objectClass=domainDNS)",{"msDS-Behavior-Version"},rows) &&
        rows.size()==1 && pso::integer(pso::first(rows[0],"msds-behavior-version"),level) && level>=3 &&
        search(container(base),"base","(objectClass=msDS-PasswordSettingsContainer)",{"dn"},rows) && rows.size()==1;
}
inline bool inventory(const std::string& base, std::vector<pso::Record>& rows) {
    if (!search(container(base),"one","(objectClass=msDS-PasswordSettings)",pso::attrs(),rows)) return false;
    for (auto& r : rows) {
        if (pso::first(r,"objectguid").size()!=16) return false;
        // A missing required attribute is not a usable (possibly permission-filtered) record.
        for (auto& attr:pso::attrs())
            if (pso::fold(attr)!="msds-psoappliesto" && pso::first(r,pso::fold(attr)).empty()) return false;
    }
    std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b) {
        int x=pso::maxPrecedence,y=pso::maxPrecedence;
        pso::bounded(pso::first(a,"msds-passwordsettingsprecedence"),x,1,pso::maxPrecedence);
        pso::bounded(pso::first(b,"msds-passwordsettingsprecedence"),y,1,pso::maxPrecedence);
        if (x!=y) return x<y;
        return pso::fold(pso::first(a,"name"))<pso::fold(pso::first(b,"name"));
    });
    return true;
}
inline const pso::Record* find(const std::vector<pso::Record>& rows,const std::string& name) {
    for (auto& r:rows) if (pso::fold(pso::first(r,"name"))==pso::fold(name)) return &r;
    return nullptr;
}
inline bool fail(FXWindow* owner,const char* msg) {
    ice2kui::error(owner,MBOX_OK,"Kennworteinstellungen","%s",msg); return false;
}
inline bool confirm(FXWindow* owner,const char* msg) {
    return ice2kui::question(owner,MBOX_YES_NO,"Kennworteinstellungen","%s",msg)==MBOX_CLICKED_YES;
}
inline bool run(FXWindow* owner,const std::vector<std::string>& cmd,std::string& raw) {
    if (cmd.empty()) return fail(owner,"Ungültige Einstellungen.");
    std::vector<FXString> args;
    for (auto& a : cmd) args.push_back(a.c_str());
    raw.clear();
    if (runAsRootCaptured(args,raw)!=0) {
        auto msg=condenseSambaToolError(raw);
        return fail(owner,("Samba meldet einen Fehler:\n\n"+msg).c_str());
    }
    return true;
}
inline void report(FXWindow* owner,const std::string& title,const std::string& value) {
    FXDialogBox dlg(owner,title.c_str(),DECOR_TITLE|DECOR_BORDER|DECOR_CLOSE|DECOR_RESIZE,0,0,680,440);
    auto* text=new FXText(&dlg,NULL,0,TEXT_READONLY|FRAME_SUNKEN|FRAME_THICK|LAYOUT_FILL_X|LAYOUT_FILL_Y);
    text->setText(value.c_str());
    new FXButton(&dlg,"Schließen",NULL,&dlg,FXDialogBox::ID_ACCEPT,BUTTON_NORMAL|LAYOUT_RIGHT);
    dlg.execute(PLACEMENT_OWNER);
}
// Aufbau nach "Kennworteinstellungen erstellen" im Active Directory-Verwaltungscenter
inline bool edit(FXWindow* owner,std::string& name,pso::Settings& s,bool create) {
    using namespace ice2kui;
    Dlg d(owner,create?FXString("Kennworteinstellungen erstellen"):FXString("Kennworteinstellungen: ")+name.c_str());
    auto* top=new FXMatrix(&d,2,MATRIX_BY_COLUMNS|LAYOUT_FILL_X,0,0,0,0,0,0,0,4,8,6);
    label(top,"&Name:");
    auto* n=field(top,name,40); if(!create) n->disable();
    label(top,"&Rangfolge:");
    auto* pr=field(top,std::to_string(s.precedence),8);
    auto* two=new FXHorizontalFrame(&d,LAYOUT_FILL_X,0,0,0,0,0,0,0,0,10,0);
    struct Num { FXCheckButton* on; FXTextField* f; int pso::Settings::* val; int lo,hi; const char* what; };
    std::vector<Num> nums;
    // Kontrollkästchen mit Zahl darunter; aus bedeutet 0
    auto num=[&](FXComposite* p,const char* check,const char* what,int pso::Settings::* val,int lo,int hi,int fallback) {
        auto* c=new FXCheckButton(p,check);
        c->setCheck(s.*val!=0);
        auto* r=row(p); r->setPadLeft(20);
        label(r,what);
        auto* f=field(r,std::to_string(s.*val?s.*val:fallback),7);
        nums.push_back({c,f,val,lo,hi,what});
        auto upd=[c,f]{if(c->getCheck()) f->enable(); else f->disable();};
        c->setTarget(d.on(upd)); upd();
    };
    auto* left=new FXVerticalFrame(two,0,0,0,0,0,0,0,0,0,0,6);
    auto* g=group(left,"Kennwort");
    num(g,"&Minimale Kennwortlänge erzwingen","Minimale Kennwortlänge (Zeichen):",&pso::Settings::length,1,255,7);
    num(g,"Kennwort&chronik erzwingen","Anzahl der gespeicherten Kennwörter:",&pso::Settings::history,1,1024,24);
    auto* complexity=new FXCheckButton(g,"Kennwort muss &Komplexitätsvoraussetzungen entsprechen");
    auto* reversible=new FXCheckButton(g,"Kennwort mit &umkehrbarer Verschlüsselung speichern");
    complexity->setCheck(s.complexity); reversible->setCheck(s.reversible);
    auto* right=new FXVerticalFrame(two,LAYOUT_FILL_X,0,0,0,0,0,0,0,0,0,6);
    g=group(right,"Kennwortalteroptionen");
    num(g,"M&inimales Kennwortalter erzwingen","Benutzer kann das Kennwort nicht ändern innerhalb von (Tagen):",&pso::Settings::minAge,1,pso::maxDays,1);
    num(g,"M&aximales Kennwortalter erzwingen","Benutzer muss das Kennwort ändern nach (Tagen):",&pso::Settings::maxAge,1,pso::maxDays,42);
    g=group(right,"Kontosperrung");
    auto* lock=new FXCheckButton(g,"Kontosperrungsrichtlinie &erzwingen");
    lock->setCheck(s.threshold!=0);
    auto* m=new FXMatrix(g,2,MATRIX_BY_COLUMNS,0,0,0,0,20,0,0,0,8,4);
    label(m,"Zulässige fehlgeschlagene Anmeldeversuche:"); auto* th=field(m,std::to_string(s.threshold?s.threshold:5),7);
    label(m,"Zähler zurücksetzen nach (Minuten):");           auto* wi=field(m,std::to_string(s.window?s.window:30),7);
    text(g,"Konto wird gesperrt:")->setPadLeft(20);
    auto* r=row(g); r->setPadLeft(20);
    auto* forTime=new FXRadioButton(r,"Für eine Dauer &von (Minuten):",NULL,0,RADIOBUTTON_NORMAL|LAYOUT_CENTER_Y);
    auto* du=field(r,std::to_string(s.duration?s.duration:30),7);
    r=row(g); r->setPadLeft(20);
    auto* manual=new FXRadioButton(r,"&Bis ein Administrator das Konto manuell entsperrt");
    forTime->setCheck(s.duration!=0); manual->setCheck(s.duration==0);
    auto locks=[=]{
        const bool on=lock->getCheck();
        for(FXWindow* w:{(FXWindow*)th,(FXWindow*)wi,(FXWindow*)forTime,(FXWindow*)manual}) setOn(w,on);
        setOn(du,on&&forTime->getCheck());
    };
    d.radios({forTime,manual},locks);
    lock->setTarget(d.on(locks)); locks();
    if(!create) text(&d,"Änderungen wirken sofort auf alle Konten, für die diese Einstellungen gelten.");
    d.okCancel([&]{
        std::string entered=n->getText().text();
        if(!pso::safeName(entered)) return d.fail("Der Name darf aus Buchstaben ohne Umlaute, Ziffern, Leerzeichen und . _ - $ bestehen.");
        pso::Settings now=s;
        auto take=[&](FXTextField* f,int& val,int lo,int hi,const std::string& what){
            if(pso::bounded(trimmed(f->getText()),val,lo,hi)) return true;
            return d.fail(what+"\n\nGeben Sie eine Zahl von "+std::to_string(lo)+" bis "+std::to_string(hi)+" ein.");
        };
        if(!take(pr,now.precedence,1,pso::maxPrecedence,"Rangfolge:")) return false;
        for(auto& x:nums) {
            int v=0;
            if(x.on->getCheck()&&!take(x.f,v,x.lo,x.hi,x.what)) return false;
            now.*x.val=v;
        }
        now.threshold=0;
        if(lock->getCheck()) {
            if(!take(th,now.threshold,1,65535,"Zulässige fehlgeschlagene Anmeldeversuche:")||!take(wi,now.window,1,pso::maxMins,"Zähler zurücksetzen nach:")) return false;
            now.duration=0;
            if(forTime->getCheck()&&!take(du,now.duration,1,pso::maxMins,"Dauer der Sperre:")) return false;
        }
        now.complexity=complexity->getCheck(); now.reversible=reversible->getCheck();
        if(!pso::valid(now)) return d.fail("Das minimale Kennwortalter muss kleiner sein als das maximale.\nDer Zähler darf nicht später zurückgesetzt werden, als die Sperre dauert.");
        if(now.reversible&&!s.reversible&&!confirm(&d,"Umkehrbar verschlüsselte Kennwörter sind fast so unsicher wie Klartext. Möchten Sie die Einstellung verwenden?")) return false;
        name=entered; s=now; return true;
    });
    return d.execute(PLACEMENT_OWNER)!=0;
}

enum { New, Edit, Assign, Unassign, Delete };

inline bool target(const std::string& base,const std::string& account,pso::Record& r) {
    if (!pso::safeName(account)) return false;
    std::vector<pso::Record> rows;
    if (!search(base,"sub","(sAMAccountName="+account+")",{"sAMAccountName","objectClass","groupType","objectGUID"},rows) ||
        rows.size()!=1 || pso::fold(pso::first(rows[0],"samaccountname"))!=pso::fold(account) ||
        pso::first(rows[0],"objectguid").size()!=16) return false;
    r=rows[0]; return true;
}
inline bool hasClass(const pso::Record& r,const char* name) {
    auto range=r.equal_range("objectclass");
    for (auto it=range.first;it!=range.second;++it) if (pso::fold(it->second)==name) return true;
    return false;
}
inline bool user(const pso::Record& r) {
    return hasClass(r,"user") && !hasClass(r,"computer") && !hasClass(r,"msds-managedserviceaccount") &&
        !hasClass(r,"msds-groupmanagedserviceaccount");
}
inline bool eligible(const pso::Record& r) {
    return user(r) || (hasClass(r,"group") && pso::globalSecurityGroup(pso::first(r,"grouptype")));
}
// Anmeldename eines Benutzers oder einer globalen Sicherheitsgruppe
inline std::string pick(FXWindow* owner,const FXString& realm,const std::string& base,bool usersOnly) {
    DomainInfo dom; dom.baseDN=base.c_str();
    std::vector<GroupEntry> c;
    for (auto& e:listMemberCandidates(dom)) if (e.icon==resico_user || (!usersOnly && e.icon==resico_users)) c.push_back(e);
    GroupPickerDialog p(owner,realm,c,usersOnly?"Benutzer auswählen":"Benutzer oder Gruppe auswählen",resico_user);
    if (!p.execute(PLACEMENT_OWNER) || p.getResult().empty()) return "";
    if (p.getResult().size()>1) { fail(owner,"Es kann nur ein Objekt ausgewählt werden."); return ""; }
    return c[p.getResult()[0]].sam.text();
}
inline void effective(FXWindow* owner,const FXString& realm,const std::string& base) {
    std::string account=pick(owner,realm,base,true), raw;
    if (account.empty()) return;
    pso::Record r;
    if (!target(base,account,r) || !user(r)) { fail(owner,"Das Benutzerkonto ließ sich nicht lesen."); return; }
    // Ask Samba itself: direct-user precedence, inherited groups, AD tie-breaking.
    if (!run(owner,{"samba-tool","domain","passwordsettings","pso","show-user",account},raw)) return;
    if (raw.find("Password information for PSO '")!=std::string::npos) {
        report(owner,"Resultierende Kennworteinstellungen: "+account,raw);
    } else if (raw.find("The default domain settings apply.")!=std::string::npos) {
        std::string defaults;
        if (run(owner,{"samba-tool","domain","passwordsettings","show"},defaults))
            report(owner,"Resultierende Kennworteinstellungen: "+account,raw+"\n"+defaults);
    } else fail(owner,"Die resultierende Richtlinie ließ sich nicht feststellen.");
}
// Eine Änderung ausführen und zurücklesen
inline bool perform(FXWindow* owner,const DomainInfo& domain,const std::vector<pso::Record>& rows,int action,int index,const std::string& member) {
        const std::string base=domain.baseDN.text();
        bool create=action==New;
        if (!create && (index<0 || static_cast<size_t>(index)>=rows.size())) return false;
        pso::Record old=create?pso::Record{}:rows[index];
        std::string name=create?"":pso::first(old,"name"), raw, account;
        if (!create && !pso::safeName(name)) {
            fail(owner,"Der Name enthält Zeichen, mit denen samba-tool nicht umgehen kann. Benennen Sie das Objekt in einem LDAP-Editor um."); return false;
        }
        pso::Settings settings, original;
        pso::Record accountRecord;
        bool change=action==Edit || create;
        if (change) {
            if (!create && !pso::decode(old,settings)) { fail(owner,"Die Werte stammen aus einem anderen Programm und lassen sich hier nicht genau darstellen. Bearbeiten ist deshalb gesperrt."); return false; }
            original=settings;
            if (!edit(owner,name,settings,create)) return false;
            if (!create && settings==original) return false;
        } else if (action==Assign || action==Unassign) {
            if (action==Assign && !pso::decode(old,settings)) {
                fail(owner,"Die Werte stammen aus einem anderen Programm und lassen sich hier nicht genau darstellen. Neue Zuweisungen sind deshalb gesperrt."); return false;
            }
            account=member.empty()?pick(owner,domain.realm,base,false):member;
            if (account.empty()) return false;
            if (!target(base,account,accountRecord) || (action==Assign && !eligible(accountRecord))) {
                fail(owner,"Wählen Sie einen Benutzer oder eine globale Sicherheitsgruppe aus."); return false;
            }
            bool already=pso::linked(old,pso::first(accountRecord,"dn"));
            if (already==(action==Assign)) { fail(owner,"Das Konto steht schon in der Liste."); return false; }
            if (action==Unassign && !confirm(owner,("Für \""+std::string(dnLeafName(pso::first(accountRecord,"dn")).text())+"\" gelten danach andere Kennwortregeln. Möchten Sie das Konto entfernen?").c_str())) return false;
        } else if (action==Delete) {
            if (!pso::links(old).empty()) { fail(owner,"Entfernen Sie zuerst alle Konten unter \"Gilt direkt für\"."); return false; }
            if (!confirm(owner,("Möchten Sie die Kennworteinstellungen \""+name+"\" löschen?").c_str())) return false;
        } else return false;

        // Re-read after the dialogs, before any write. Compare object GUID and
        // all settings/links, not just the display name. No distributed lock.
        std::vector<pso::Record> fresh;
        if (!available(base) || !inventory(base,fresh)) { fail(owner,"Die Kennworteinstellungen ließen sich nicht mehr lesen. Es wurde nichts geändert."); return false; }
        auto* current=find(fresh,name);
        if ((create && current) || (!create && (!current || !pso::same(*current,old)))) {
            fail(owner,"Die Kennworteinstellungen wurden inzwischen geändert. Wiederholen Sie den Vorgang."); return false;
        }
        if (change && (create || settings.precedence!=original.precedence)) {
            bool duplicate=false;
            for (auto& r:fresh) if (&r!=current && pso::first(r,"msds-passwordsettingsprecedence")==std::to_string(settings.precedence)) duplicate=true;
            if (duplicate) { fail(owner,"Diese Rangfolge ist schon vergeben. Geben Sie eine andere ein."); return false; }
        }
        if (!account.empty()) {
            pso::Record checked;
            if (!target(base,account,checked) || !pso::same(checked,accountRecord)) {
                fail(owner,"Das Konto wurde inzwischen geändert. Wiederholen Sie den Vorgang."); return false;
            }
        }
        std::vector<std::string> command;
        if (change) command=pso::command(create?"create":"set",name,settings);
        else {
            command={"samba-tool","domain","passwordsettings","pso",
                action==Assign?"apply":action==Unassign?"unapply":"delete",name};
            if (!account.empty()) command.push_back(account);
        }
        if (!run(owner,command,raw)) return false;
        // A successful CLI exit is not enough. Verify local readback.
        std::vector<pso::Record> after;
        bool ok=inventory(base,after);
        auto* saved=ok?find(after,name):nullptr;
        if (ok && action==Delete) ok=!saved;
        else if (ok && saved) {
            ok=create || pso::first(*saved,"objectguid")==pso::first(old,"objectguid");
            if (change) {
                pso::Settings check;
                ok=ok && pso::decode(*saved,check) && check==settings && pso::links(*saved)==pso::links(old);
            } else {
                auto expected=pso::links(old);
                auto dn=pso::first(accountRecord,"dn");
                if (action==Assign) expected.push_back(dn);
                else expected.erase(std::remove_if(expected.begin(),expected.end(),
                    [&](auto& v){return pso::fold(v)==pso::fold(dn);}),expected.end());
                for (auto& v:expected) v=pso::fold(v);
                auto actual=pso::links(*saved); for (auto& v:actual) v=pso::fold(v);
                std::sort(expected.begin(),expected.end()); std::sort(actual.begin(),actual.end());
                ok=ok && expected==actual;
            }
        } else ok=false;
        if (!ok) fail(owner,"Samba hat die Änderung gemeldet, sie steht aber nicht wie erwartet im Verzeichnis. Prüfen Sie die Einstellungen, bevor Sie sie wiederholen.");
        return ok;
}
inline void manage(FXWindow* owner,const DomainInfo& domain) {
    using namespace ice2kui;
    const std::string base=domain.baseDN.text();
    if (!domain.isDC || base.empty() || !available(base)) {
        fail(owner,"Kennworteinstellungsobjekte benötigen die Domänenfunktionsebene Windows Server 2008 und einen erreichbaren lokalen Domänencontroller."); return;
    }
    Dlg d(owner,"Kennworteinstellungen");
    d.button(d.buttons(),"Schließen",[&]{d.finish(true);},BUTTON_DEFAULT|BUTTON_INITIAL);
    text(&d,"Kennworteinstellungen gelten für einzelne Benutzer und globale Sicherheitsgruppen und haben Vorrang vor der\nDomänenrichtlinie. Treffen mehrere zu, gewinnt die kleinste Rangfolge.");
    auto* upper=row(&d);
    auto* lp=new FXVerticalFrame(upper,LAYOUT_FILL_X,0,0,0,0,0,0,0,0,0,0);
    auto* list=listBox(lp,150,{{"Name",220},{"Rangfolge",80},{"Minimale Länge",110},{"Kontosperrung",130}});
    auto* side=new FXVerticalFrame(upper,PACK_UNIFORM_WIDTH,0,0,0,0,0,0,0,0,0,6);
    text(&d,"&Gilt direkt für:");
    auto* lower=row(&d);
    lp=new FXVerticalFrame(lower,LAYOUT_FILL_X,0,0,0,0,0,0,0,0,0,0);
    auto* members=listBox(lp,120,{{"Name",220},{"Domänendienstordner",320}});
    auto* side2=new FXVerticalFrame(lower,PACK_UNIFORM_WIDTH,0,0,0,0,0,0,0,0,0,6);
    std::vector<pso::Record> rows;
    std::vector<std::string> links;
    auto showMembers=[&]{
        members->clearItems(); links.clear();
        const int i=list->currentRow();
        if (i<0||i>=(int)rows.size()) return;
        links=pso::links(rows[i]);
        for (auto& dn:links) members->appendItem(dnLeafName(dn)+"\t"+dnToFolder(dn));
    };
    auto load=[&](const std::string& keep){
        list->clearItems();
        if (!inventory(base,rows)) { rows.clear(); d.fail("Die Kennworteinstellungen ließen sich nicht vollständig lesen."); }
        int sel=0;
        for (size_t i=0;i<rows.size();++i) {
            pso::Settings v; const bool ok=pso::decode(rows[i],v);
            const std::string n=pso::first(rows[i],"name");
            list->appendItem(fx(n+"\t"+pso::first(rows[i],"msds-passwordsettingsprecedence")+"\t"+(ok?std::to_string(v.length):"")+"\t"+(ok?v.threshold?"nach "+std::to_string(v.threshold)+" Versuchen":"Nein":"")));
            if (n==keep) sel=(int)i;
        }
        if (!rows.empty()) list->selectRow(sel);
        showMembers();
    };
    auto act=[&](int action,const std::string& member){
        const int i=list->currentRow();
        if (action!=New&&(i<0||i>=(int)rows.size())) { d.fail("Wählen Sie Kennworteinstellungen aus."); return; }
        const std::string keep=action==New?"":pso::first(rows[i],"name");
        perform(&d,domain,rows,action,i,member);
        load(keep);
    };
    list->setTarget(d.on(showMembers,SEL_SELECTED));
    d.button(side,"&Neu...",[&]{act(New,"");});
    d.button(side,"&Eigenschaften...",[&]{act(Edit,"");});
    d.button(side,"&Löschen",[&]{act(Delete,"");});
    d.button(side,"&Resultierende...",[&]{effective(&d,domain.realm,base);});
    d.button(side2,"&Hinzufügen...",[&]{act(Assign,"");});
    d.button(side2,"En&tfernen",[&]{
        const int i=members->currentRow();
        if (i<0||i>=(int)links.size()) { d.fail("Wählen Sie ein Konto aus."); return; }
        const std::string sam=ldapiReadAttr(links[i],"sAMAccountName");
        if (sam.empty()) d.fail("Das Konto ließ sich nicht lesen."); else act(Unassign,sam);
    });
    load("");
    d.execute(PLACEMENT_OWNER);
}
} // namespace psopanel
