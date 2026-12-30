// Included by the existing domadmin console; all privileged logic is in adlevels.py.
#pragma once
#include "../common/mmc/ask.h"

namespace adlevelspanel {
struct Action { std::string label, operation, target; };

inline const char* profile() {
    using namespace ice2kedition;
    switch (tools()) {
        case Srv03: case Srv03R2: return "2003";
        case Srv08: return "2008";
        case Srv08R2: return "2008_R2";
        case Srv12: return "2012";
        case Srv12R2: return "2012_R2";
        case Srv16: return "2016";
        case Srv19: return "2019";
        case Srv22: return "2022";
        case Srv25: return "2025";
        default: return "2000";
    }
}
inline std::vector<Action> actions() {
    using namespace ice2kedition;
    std::vector<Action> items={
        {"Status aktualisieren","",""},
        {"Schema durchsuchen (Klassen und Attribute)","search","all"},
        {"Nur Schemaklassen durchsuchen","search","classes"},
        {"Nur Schemaattribute durchsuchen","search","attributes"}
    };
    struct Level { Version min; const char* name; };
    for (auto v: {Level{Srv03,"2003"},Level{Srv08,"2008"},Level{Srv08R2,"2008_R2"},
                  Level{Srv12,"2012"},Level{Srv12R2,"2012_R2"},Level{Srv16,"2016"},Level{Srv19,"2019"}}) {
        if (tools()<v.min) continue;
        if (v.min>=Srv12) items.push_back({std::string("Schema anheben auf ")+v.name,"schema",v.name});
        if (v.min>=Srv12 && v.min<=Srv16) {
            items.push_back({std::string("Gesamtstruktur vorbereiten für ")+v.name,"forest-prep",v.name});
            items.push_back({std::string("Domäne vorbereiten für ")+v.name,"domain-prep",v.name});
        }
        if (v.min<=Srv16) {
            items.push_back({std::string("Lokale DC-Fähigkeit anheben auf ")+v.name,"dc",v.name});
            items.push_back({std::string("Domänenfunktionsebene anheben auf ")+v.name,"domain",v.name});
            items.push_back({std::string("Gesamtstrukturfunktionsebene anheben auf ")+v.name,"forest",v.name});
        }
    }
    return items;
}
inline std::string field(const std::string& raw,const std::string& prefix) {
    std::string value;
    for (const auto& line : splitLines(raw)) {
        if (line.rfind(prefix,0)!=0) continue;
        if (!value.empty()) return {};
        value=trimStr(line.substr(prefix.size()));
    }
    return value;
}
inline int run(FXWindow* owner,const std::vector<std::string>& args,std::string& out) {
    const char* helper=access("/usr/lib/ice2k/domadmin-adlevels",R_OK)==0
        ? "/usr/lib/ice2k/domadmin-adlevels" : "/usr/local/lib/ice2k/domadmin-adlevels";
    if (access(helper,R_OK)!=0) {out="Hilfsmodul fehlt. Aktuelles ice2k-domadmin installieren.";return 1;}
    std::vector<std::string> command={"/usr/bin/python3","-I",helper};
    command.insert(command.end(),args.begin(),args.end());
    out.clear();
    owner->getApp()->beginWaitCursor();
    int rc=runAsRootCaptured(command,out);
    owner->getApp()->endWaitCursor();
    return rc;
}
inline void report(FXWindow* owner,const char* title,const std::string& content) {
    FXDialogBox dlg(owner,title,DECOR_TITLE|DECOR_BORDER|DECOR_CLOSE|DECOR_RESIZE,0,0,780,490);
    auto* body=new FXVerticalFrame(&dlg,LAYOUT_FILL_X|LAYOUT_FILL_Y);
    auto* text=new FXText(body,nullptr,0,TEXT_READONLY|FRAME_SUNKEN|LAYOUT_FILL_X|LAYOUT_FILL_Y);
    text->setText(content.c_str());
    new FXButton(body,"Schließen",nullptr,&dlg,FXDialogBox::ID_ACCEPT,BUTTON_NORMAL|LAYOUT_RIGHT);
    dlg.execute(PLACEMENT_OWNER);
}
inline bool confirmPlan(FXWindow* owner,const std::string& plan,const std::string& host) {
    FXDialogBox dlg(owner,"AD-Änderung ausdrücklich bestätigen",DECOR_TITLE|DECOR_BORDER|DECOR_CLOSE|DECOR_RESIZE,0,0,780,540);
    auto* body=new FXVerticalFrame(&dlg,LAYOUT_FILL_X|LAYOUT_FILL_Y);
    auto* text=new FXText(body,nullptr,0,TEXT_READONLY|FRAME_SUNKEN|LAYOUT_FILL_X|LAYOUT_FILL_Y);
    text->setText(plan.c_str());
    auto* backup=new FXCheckButton(body,"Aktuelle AD-/SYSVOL-Sicherung und Wiederherstellung geprüft; Wartungsfenster aktiv.");
    new FXLabel(body,"Änderung nicht automatisch rückgängig machbar. Alle Anwendungen und DCs berücksichtigen.",nullptr,JUSTIFY_LEFT);
    new FXLabel(body,("Zur Bestätigung lokalen DC exakt eingeben: "+host).c_str(),nullptr,JUSTIFY_LEFT);
    auto* confirm=new FXTextField(body,40,nullptr,0,FRAME_SUNKEN|LAYOUT_FILL_X);
    auto* buttons=new FXHorizontalFrame(body,LAYOUT_FILL_X|PACK_UNIFORM_WIDTH);
    new FXFrame(buttons,LAYOUT_FILL_X);
    new FXButton(buttons,"Änderung ausführen",nullptr,&dlg,FXDialogBox::ID_ACCEPT,BUTTON_NORMAL);
    new FXButton(buttons,"Abbrechen",nullptr,&dlg,FXDialogBox::ID_CANCEL,BUTTON_NORMAL|BUTTON_DEFAULT);
    if (!dlg.execute(PLACEMENT_OWNER)) return false;
    if (!backup->getCheck() || std::string(confirm->getText().text())!=host) {
        ice2kui::error(owner,MBOX_OK,"Active Directory","Sicherungs- und Hostbestätigung fehlen. Keine Änderung.");
        return false;
    }
    return true;
}
inline void manage(FXWindow* owner) {
    if (!g_haveRoot) {ice2kui::error(owner,MBOX_OK,"Active Directory","Root-Rechte fehlen.");return;}
    const auto items=actions();
    while (true) {
        std::string status;
        int rc=run(owner,{"status"},status);
        FXDialogBox dlg(owner,"AD-Schema und Funktionsebenen",DECOR_TITLE|DECOR_BORDER|DECOR_CLOSE|DECOR_RESIZE,0,0,780,510);
        auto* body=new FXVerticalFrame(&dlg,LAYOUT_FILL_X|LAYOUT_FILL_Y);
        new FXLabel(body,"Verzeichnisstatus, Schemainventar und getrennte, geprüfte Aktualisierungsschritte.",nullptr,JUSTIFY_LEFT);
        auto* text=new FXText(body,nullptr,0,TEXT_READONLY|FRAME_SUNKEN|LAYOUT_FILL_X|LAYOUT_FILL_Y);
        text->setText(status.c_str());
        auto* choose=new FXComboBox(body,48,nullptr,0,COMBOBOX_STATIC|FRAME_SUNKEN|LAYOUT_FILL_X);
        for (auto& action:items) choose->appendItem(action.label.c_str());
        choose->setCurrentItem(0);
        auto* buttons=new FXHorizontalFrame(body,LAYOUT_FILL_X|PACK_UNIFORM_WIDTH);
        new FXFrame(buttons,LAYOUT_FILL_X);
        new FXButton(buttons,"Weiter / Vorprüfen",nullptr,&dlg,FXDialogBox::ID_ACCEPT,BUTTON_NORMAL);
        new FXButton(buttons,"Schließen",nullptr,&dlg,FXDialogBox::ID_CANCEL,BUTTON_NORMAL|BUTTON_DEFAULT);
        if (!dlg.execute(PLACEMENT_OWNER)) return;
        int i=choose->getCurrentItem();
        if (i<=0 || static_cast<size_t>(i)>=items.size()) continue;
        const auto& action=items[i];
        if (action.operation=="search") {
            FXString q;
            if (!mmc::askText(owner,"Schema durchsuchen","Teil des LDAP-Anzeigenamens oder vollständige OID:",q,true)) continue;
            std::string raw;
            run(owner,{"search","--query="+std::string(q.text()),"--kind="+action.target},raw);
            report(owner,"Schema – Suchergebnis",raw);
            continue;
        }
        if (rc!=0) {ice2kui::error(owner,MBOX_OK,"Active Directory","Status nicht eindeutig lesbar. Keine Änderung.");continue;}
        std::vector<std::string> args={"--operation="+action.operation,"--target="+action.target,"--profile="+std::string(profile())};
        std::vector<std::string> check={"check"};
        check.insert(check.end(),args.begin(),args.end());
        std::string plan;
        if (run(owner,check,plan)!=0) {report(owner,"Vorprüfung fehlgeschlagen – keine Änderung",plan);continue;}
        std::string token=field(plan,"ICE2K_PLAN="), host=field(plan,"Lokaler DC: ");
        if (token.size()!=64 || token.find_first_not_of("0123456789abcdef")!=std::string::npos || host.empty()) {
            report(owner,"Vorprüfung nicht eindeutig – keine Änderung",plan);continue;
        }
        if (!confirmPlan(owner,plan,host)) continue;
        std::vector<std::string> apply={"apply","--expect="+token,"--confirm-host="+host,"--verified-backup"};
        apply.insert(apply.end(),args.begin(),args.end());
        std::string raw;
        int result=run(owner,apply,raw);
        report(owner,result==0?"Lokaler Zustand bestätigt – Replikation prüfen":"Vorgang fehlgeschlagen – Zustand prüfen",raw);
    }
}
}
