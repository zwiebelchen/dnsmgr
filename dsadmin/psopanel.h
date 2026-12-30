// Included after dsadmin's existing local LDAPI / root / UI helpers.
#pragma once
#include "pso.h"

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
    ice2kui::error(owner,MBOX_OK,"Kennwortrichtlinien (PSO)","%s",msg); return false;
}
inline bool confirm(FXWindow* owner,const char* msg) {
    return ice2kui::question(owner,MBOX_YES_NO,"Kennwortrichtlinien (PSO)","%s",msg)==MBOX_CLICKED_YES;
}
inline bool run(FXWindow* owner,const std::vector<std::string>& cmd,std::string& raw) {
    if (cmd.empty()) return fail(owner,"Ungültige Einstellungen.");
    std::vector<FXString> args;
    for (auto& a : cmd) args.push_back(a.c_str());
    raw.clear();
    if (runAsRootCaptured(args,raw)!=0) {
        auto msg=condenseSambaToolError(raw);
        return fail(owner,("Samba meldet einen Fehler. Zustand erneut prüfen:\n"+msg).c_str());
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
inline bool edit(FXWindow* owner,std::string& name,pso::Settings& s,bool create) {
    FXDialogBox dlg(owner,create?"Neue Kennwortrichtlinie":"Kennwortrichtlinie bearbeiten",
        DECOR_TITLE|DECOR_BORDER|DECOR_CLOSE,0,0,520,0);
    auto* body=new FXVerticalFrame(&dlg,LAYOUT_FILL_X|LAYOUT_FILL_Y,0,0,0,0,12,12,12,12);
    auto row=[&](const char* title,const std::string& value) {
        auto* line=new FXHorizontalFrame(body,LAYOUT_FILL_X);
        new FXLabel(line,title,NULL,JUSTIFY_LEFT|LAYOUT_FIX_WIDTH,0,0,290,0);
        auto* f=new FXTextField(line,20,NULL,0,FRAME_SUNKEN|FRAME_THICK|LAYOUT_FILL_X);
        f->setText(value.c_str()); return f;
    };
    auto* n=row("Name",name); if (!create) n->disable();
    struct Field { int* val; int lo,hi; FXTextField* edit; };
    std::vector<Field> fields;
    auto number=[&](const char* title,int& val,int lo,int hi) {
        fields.push_back({&val,lo,hi,row(title,std::to_string(val))});
    };
    number("Rangfolge (kleiner = vorrangig)",s.precedence,1,pso::maxPrecedence);
    number("Kennwortchronik",s.history,0,1024);
    number("Mindestlänge",s.length,0,255);
    number("Mindestalter (Tage)",s.minAge,0,pso::maxDays);
    number("Höchstalter (Tage, 0 = unbegrenzt)",s.maxAge,0,pso::maxDays);
    number("Sperrschwelle (0 = aus)",s.threshold,0,65535);
    number("Sperrdauer (Min., 0 = manuell)",s.duration,0,pso::maxMins);
    number("Fehlversuche zurücksetzen (Min.)",s.window,0,pso::maxMins);
    auto* complexity=new FXCheckButton(body,"Kennwortkomplexität erforderlich");
    auto* reversible=new FXCheckButton(body,"Umkehrbare Kennwortverschlüsselung (unsicher)");
    complexity->setCheck(s.complexity); reversible->setCheck(s.reversible);
    new FXLabel(body,create?"Explizite Vorschlagswerte; die neue Richtlinie bleibt unzugewiesen.\n"
                           "Die Werte vor dem Speichern an die eigene Domäne anpassen."
                           :"Änderungen an bereits zugewiesenen Richtlinien wirken auf Konten.",NULL,JUSTIFY_LEFT);
    auto* buttons=new FXHorizontalFrame(body,LAYOUT_FILL_X|PACK_UNIFORM_WIDTH);
    new FXButton(buttons,"Speichern",NULL,&dlg,FXDialogBox::ID_ACCEPT,BUTTON_NORMAL|LAYOUT_RIGHT);
    new FXButton(buttons,"Abbrechen",NULL,&dlg,FXDialogBox::ID_CANCEL,BUTTON_NORMAL|LAYOUT_RIGHT);
    while (dlg.execute(PLACEMENT_OWNER)) {
        std::string entered=n->getText().text();
        bool ok=pso::safeName(entered);
        for (auto& f:fields) {
            if (!pso::bounded(f.edit->getText().text(),*f.val,f.lo,f.hi)) ok=false;
        }
        s.complexity=complexity->getCheck(); s.reversible=reversible->getCheck();
        if (!ok || !pso::valid(s)) {
            fail(&dlg,"Name oder Werte ungültig. Erlaubt: ASCII-Buchstaben, Ziffern, Leerzeichen, . _ - $\n"
                "Mindestalter muss kleiner als Höchstalter sein (außer 0).\n"
                "Bei aktiver Sperre muss das Rücksetzintervall positiv sein und darf die Sperrdauer\n"
                "(außer bei manueller Entsperrung) nicht überschreiten.");
            continue;
        }
        if (s.reversible && !confirm(&dlg,"Umkehrbare Verschlüsselung ist praktisch Klartextspeicherung.\n"
                    "Möchten Sie diese Einstellung ausdrücklich speichern?")) continue;
        name=entered; return true;
    }
    return false;
}

// Modal list with explicit commands; refresh after each command.
class Chooser : public FXDialogBox {
    FXDECLARE(Chooser)
    FXList* list=nullptr;
    int action=0;
protected:
    Chooser() {}
public:
    enum { New=FXDialogBox::ID_LAST, Edit, Details, Assign, Unassign, Delete, Effective, Refresh };
    Chooser(FXWindow* owner,const std::vector<pso::Record>& rows,const std::string& previous)
      : FXDialogBox(owner,"Fein abgestufte Kennwortrichtlinien (PSO)",
          DECOR_TITLE|DECOR_BORDER|DECOR_CLOSE|DECOR_RESIZE,0,0,760,410) {
        auto* main=new FXVerticalFrame(this,LAYOUT_FILL_X|LAYOUT_FILL_Y,0,0,0,0,12,12,12,12);
        new FXLabel(main,"Kennwortrichtlinien der lokalen AD-Domäne",NULL,JUSTIFY_LEFT);
        new FXLabel(main,"Rangfolge · Name · direkte Zuweisungen (Benutzer/globale Sicherheitsgruppen)",NULL,JUSTIFY_LEFT);
        list=new FXList(main,NULL,0,LIST_BROWSESELECT|FRAME_SUNKEN|FRAME_THICK|LAYOUT_FILL_X|LAYOUT_FILL_Y);
        int selected=0;
        for (size_t i=0;i<rows.size();++i) {
            auto& r=rows[i];
            auto name=pso::first(r,"name");
            std::string line=pso::first(r,"msds-passwordsettingsprecedence")+"    "+name+
                "    ("+std::to_string(pso::links(r).size())+")";
            list->appendItem(line.c_str());
            if (name==previous) selected=static_cast<int>(i);
        }
        if (!rows.empty()) list->setCurrentItem(selected);
        else new FXLabel(main,"Keine Kennwortrichtlinien vorhanden.",NULL,JUSTIFY_LEFT);
        auto* b=new FXHorizontalFrame(main,LAYOUT_FILL_X|PACK_UNIFORM_WIDTH);
        auto button=[&](FXComposite* p,const char* label,int id,bool needsSelection) {
            auto* w=new FXButton(p,label,NULL,this,id,BUTTON_NORMAL|LAYOUT_FILL_X);
            if (needsSelection && rows.empty()) w->disable();
        };
        button(b,"Neu...",New,false); button(b,"Bearbeiten...",Edit,true);
        button(b,"Details...",Details,true); button(b,"Löschen...",Delete,true);
        auto* c=new FXHorizontalFrame(main,LAYOUT_FILL_X|PACK_UNIFORM_WIDTH);
        button(c,"Zuweisen...",Assign,true); button(c,"Zuweisung entfernen...",Unassign,true);
        button(c,"Wirksam für Benutzer...",Effective,false); button(c,"Aktualisieren",Refresh,false);
        new FXButton(main,"Schließen",NULL,this,FXDialogBox::ID_CANCEL,BUTTON_NORMAL|LAYOUT_RIGHT);
    }
    long onAction(FXObject*,FXSelector sel,void*) {
        action=FXSELID(sel);
        return handle(this,FXSEL(SEL_COMMAND,FXDialogBox::ID_ACCEPT),nullptr);
    }
    int selected() const { return list->getCurrentItem(); }
    int choice() const { return action; }
};
FXDEFMAP(Chooser) ChooserMap[]={
    FXMAPFUNCS(SEL_COMMAND,Chooser::New,Chooser::Refresh,Chooser::onAction)
};
FXIMPLEMENT(Chooser,FXDialogBox,ChooserMap,ARRAYNUMBER(ChooserMap))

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
inline void effective(FXWindow* owner,const std::string& base) {
    FXString input;
    if (!mmc::askText(owner,"Wirksame Kennwortrichtlinie","Anmeldename (sAMAccountName) eines Benutzers:",input,true)) return;
    std::string account=input.text(), raw;
    pso::Record r;
    if (!target(base,account,r) || !user(r)) { fail(owner,"Kein eindeutig lesbares Benutzerkonto mit diesem Anmeldenamen."); return; }
    // Ask Samba itself: direct-user precedence, inherited groups, AD tie-breaking.
    if (!run(owner,{"samba-tool","domain","passwordsettings","pso","show-user",account},raw)) return;
    if (raw.find("Password information for PSO '")!=std::string::npos) {
        report(owner,"Wirksame Kennwortrichtlinie – "+account,raw);
    } else if (raw.find("The default domain settings apply.")!=std::string::npos) {
        std::string defaults;
        if (run(owner,{"samba-tool","domain","passwordsettings","show"},defaults))
            report(owner,"Wirksame Kennwortrichtlinie – "+account,raw+"\n"+defaults);
    } else fail(owner,"Samba hat keine eindeutige wirksame Richtlinie zurückgegeben.");
}
inline void manage(FXWindow* owner,const DomainInfo& domain) {
    std::string base=domain.baseDN.text(), previous;
    if (!domain.isDC || base.empty() || !available(base)) {
        fail(owner,"PSO benötigen einen erreichbaren lokalen Samba-AD-DC mit Domänenfunktionsebene ab 2008 und lesbarem PSO-Container."); return;
    }
    for (;;) {
        std::vector<pso::Record> rows;
        if (!inventory(base,rows)) { fail(owner,"PSO-Inventar nicht vollständig lesbar. Keine Änderung durchgeführt."); return; }
        Chooser dlg(owner,rows,previous);
        if (!dlg.execute(PLACEMENT_OWNER)) return;
        int action=dlg.choice(), index=dlg.selected();
        if (action==Chooser::Refresh) continue;
        if (action==Chooser::Effective) { effective(owner,base); continue; }
        bool create=action==Chooser::New;
        if (!create && (index<0 || static_cast<size_t>(index)>=rows.size())) continue;
        pso::Record old=create?pso::Record{}:rows[index];
        std::string name=create?"":pso::first(old,"name"), raw, account;
        previous=name;
        if (action==Chooser::Details) {
            std::string detail="Name: "+name+"\n";
            for (auto& attr:pso::attrs()) {
                auto k=pso::fold(attr);
                if (k=="objectguid" || k=="name" || k=="msds-psoappliesto") continue;
                detail+=attr+": "+pso::first(old,k)+"\n";
            }
            detail+="\nDirekte Zuweisungen (DN):\n";
            for (auto& link:pso::links(old)) detail+=link+"\n";
            if (pso::links(old).empty()) detail+="Keine\n";
            // Human-readable values as reported by Samba; raw inventory also works for unusual names.
            if (pso::safeName(name) && run(owner,{"samba-tool","domain","passwordsettings","pso","show",name},raw))
                detail=raw+"\nLDAP-Rohwerte:\n"+detail;
            report(owner,"Kennwortrichtlinie – "+name,detail); continue;
        }
        if (!create && !pso::safeName(name)) {
            fail(owner,"Dieser vorhandene Name enthält Zeichen, die der Samba-PSO-CLI nicht sicher übergeben werden können. Nur Details sind verfügbar."); continue;
        }
        pso::Settings settings, original;
        pso::Record accountRecord;
        bool change=action==Chooser::Edit || create;
        if (change) {
            if (!create && !pso::decode(old,settings)) { fail(owner,"Externe Werte sind nicht exakt in den unterstützten Bereichen darstellbar. Bearbeiten gesperrt."); continue; }
            original=settings;
            if (!edit(owner,name,settings,create)) continue;
            if (!create && settings==original) continue;
            if (!create && !confirm(owner,"Diese Änderung kann auf alle zugewiesenen Konten wirken. Speichern?")) continue;
        } else if (action==Chooser::Assign || action==Chooser::Unassign) {
            if (action==Chooser::Assign && !pso::decode(old,settings)) {
                fail(owner,"Die Einstellungen sind nicht exakt darstellbar. Neue Zuweisung gesperrt."); continue;
            }
            FXString input;
            if (!mmc::askText(owner,action==Chooser::Assign?"Richtlinie zuweisen":"Zuweisung entfernen",
                "Anmeldename (sAMAccountName) eines Benutzers oder einer globalen Sicherheitsgruppe:",input,true)) continue;
            account=input.text();
            if (!target(base,account,accountRecord) || (action==Chooser::Assign && !eligible(accountRecord))) {
                fail(owner,"Konto nicht eindeutig lesbar oder kein Benutzer/keine globale Sicherheitsgruppe."); continue;
            }
            bool already=pso::linked(old,pso::first(accountRecord,"dn"));
            if (already==(action==Chooser::Assign)) { fail(owner,"Die direkte Zuweisung hat bereits den gewünschten Zustand."); continue; }
            std::string question=(action==Chooser::Assign?"Zuweisen: ":"Zuweisung entfernen: ")+pso::first(accountRecord,"dn")+
                "\nRichtlinie: "+name+"\nDie wirksamen Kennwort- und Sperrregeln betroffener Konten können sich ändern. Fortfahren?";
            if (!confirm(owner,question.c_str())) continue;
        } else if (action==Chooser::Delete) {
            if (!pso::links(old).empty()) { fail(owner,"Vor dem Löschen alle direkten Zuweisungen ausdrücklich entfernen."); continue; }
            if (!confirm(owner,("Nicht zugewiesene Richtlinie '"+name+"' endgültig löschen?").c_str())) continue;
        } else continue;

        // Re-read after the dialogs, before any write. Compare object GUID and
        // all settings/links, not just the display name. No distributed lock.
        std::vector<pso::Record> fresh;
        if (!available(base) || !inventory(base,fresh)) { fail(owner,"Domäne/PSO-Inventar nicht mehr lesbar."); continue; }
        auto* current=find(fresh,name);
        if ((create && current) || (!create && (!current || !pso::same(*current,old)))) {
            fail(owner,"Die Richtlinie wurde inzwischen geändert/angelegt/gelöscht. Bitte neu auswählen."); continue;
        }
        if (change && (create || settings.precedence!=original.precedence)) {
            bool duplicate=false;
            for (auto& r:fresh) if (&r!=current && pso::first(r,"msds-passwordsettingsprecedence")==std::to_string(settings.precedence)) duplicate=true;
            if (duplicate) { fail(owner,"Diese Rangfolge ist bereits vergeben. Wählen Sie eine eindeutige Rangfolge."); continue; }
        }
        if (!account.empty()) {
            pso::Record checked;
            if (!target(base,account,checked) || !pso::same(checked,accountRecord)) {
                fail(owner,"Das Zielkonto wurde inzwischen verändert. Keine Änderung."); continue;
            }
        }
        std::vector<std::string> command;
        if (change) command=pso::command(create?"create":"set",name,settings);
        else {
            command={"samba-tool","domain","passwordsettings","pso",
                action==Chooser::Assign?"apply":action==Chooser::Unassign?"unapply":"delete",name};
            if (!account.empty()) command.push_back(account);
        }
        if (!run(owner,command,raw)) continue;
        // A successful CLI exit is not enough. Verify local readback.
        std::vector<pso::Record> after;
        bool ok=inventory(base,after);
        auto* saved=ok?find(after,name):nullptr;
        if (ok && action==Chooser::Delete) ok=!saved;
        else if (ok && saved) {
            ok=create || pso::first(*saved,"objectguid")==pso::first(old,"objectguid");
            if (change) {
                pso::Settings check;
                ok=ok && pso::decode(*saved,check) && check==settings && pso::links(*saved)==pso::links(old);
            } else {
                auto expected=pso::links(old);
                auto dn=pso::first(accountRecord,"dn");
                if (action==Chooser::Assign) expected.push_back(dn);
                else expected.erase(std::remove_if(expected.begin(),expected.end(),
                    [&](auto& v){return pso::fold(v)==pso::fold(dn);}),expected.end());
                for (auto& v:expected) v=pso::fold(v);
                auto actual=pso::links(*saved); for (auto& v:actual) v=pso::fold(v);
                std::sort(expected.begin(),expected.end()); std::sort(actual.begin(),actual.end());
                ok=ok && expected==actual;
            }
        } else ok=false;
        if (!ok) fail(owner,"Samba meldete Erfolg, die lokale Rückleseprüfung konnte ihn aber nicht bestätigen. Zustand prüfen, nicht blind wiederholen.");
        else ice2kui::information(owner,MBOX_OK,"Kennwortrichtlinien (PSO)",
            "Änderung am lokalen DC verifiziert. AD-Replikation und Client-Anmeldung getrennt prüfen.");
        previous=name;
    }
}
} // namespace psopanel
