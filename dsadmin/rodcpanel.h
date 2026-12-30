// Included after existing dsadmin LDAP, credentials and MSA helpers.
#pragma once
#include "rodc.h"
namespace rodcpanel {
using rodc::Record; using rodc::first; using rodc::fold; using psopanel::search;
inline bool fail(FXWindow* owner,const std::string& msg) {
    ice2kui::error(owner,MBOX_OK,"Kennwortreplikation (RODC)","%s",msg.c_str()); return false;
}
inline const std::vector<std::string>& attrs() {
    static const std::vector<std::string> a={"objectClass","objectGUID","sAMAccountName","dNSHostName",
        "userAccountControl","msDS-KrbTgtLink","uSNChanged",rodc::allow,rodc::deny};
    return a;
}
inline bool inventory(const std::string& base,std::vector<Record>& rows) {
    if (!search(base,"sub","(&(objectClass=computer)(userAccountControl:1.2.840.113556.1.4.803:=67108864))",attrs(),rows)) return false;
    for (auto& r:rows) if (!rodc::isRodc(r) || !rodc::complete(r,rodc::allow) || !rodc::complete(r,rodc::deny)) return false;
    std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){return fold(first(a,"samaccountname"))<fold(first(b,"samaccountname"));});
    return true;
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
inline std::string details(const Record& r) {
    std::string out="RODC: "+first(r,"dnshostname")+"\nDN: "+first(r,"dn")+"\n";
    for (const char* attr:{rodc::allow,rodc::deny}) {
        out+=std::string("\n")+(std::string(attr)==rodc::allow?"Direkt erlaubt":"Direkt verweigert")+" (Gruppen wirken transitiv):\n";
        auto range=r.equal_range(fold(attr));
        for(auto i=range.first;i!=range.second;++i) out+=i->second+"\n";
        if(range.first==range.second) out+="Keine Einträge\n";
    }
    return out+"\nVerweigerung hat Vorrang. Erlaubnis ist keine Aussage über bereits gespeicherte Kennwörter.";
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
inline void manage(FXWindow* owner,const DomainInfo& domain) {
    std::string previous;
    while(true) {
        std::string sid;
        std::vector<Record> rows;
        if(!state(domain,sid) || !inventory(domain.baseDN.text(),rows)) {
            fail(owner,"Benötigt einen lokalen schreibbaren DC, AD-Ebene ab 2008 und vollständig lesbare RODC-Daten."); return;
        }
        FXDialogBox dlg(owner,"RODC – Kennwortreplikationsrichtlinie",
            DECOR_TITLE|DECOR_BORDER|DECOR_CLOSE|DECOR_RESIZE,0,0,680,360);
        auto* body=new FXVerticalFrame(&dlg,LAYOUT_FILL_X|LAYOUT_FILL_Y);
        new FXLabel(body,"RODC auswählen. Nur direkte AD-Richtlinien; kein Kennwort-Preload.",nullptr,JUSTIFY_LEFT);
        auto* list=new FXList(body,nullptr,0,LIST_SINGLESELECT|FRAME_SUNKEN|LAYOUT_FILL_X|LAYOUT_FILL_Y);
        int selected=0;
        for(size_t i=0;i<rows.size();++i) {
            auto& r=rows[i];
            list->appendItem((first(r,"samaccountname")+"  –  "+first(r,"dnshostname")).c_str());
            if(first(r,"objectguid")==previous) selected=static_cast<int>(i);
        }
        if(!rows.empty()) {list->setCurrentItem(selected);list->selectItem(selected);}
        // Selection plus explicit operation (the dialog's accept is not a write).
        auto* operations=new FXComboBox(body,40,nullptr,0,COMBOBOX_STATIC|FRAME_SUNKEN|LAYOUT_FILL_X);
        for(const char* item:{"Richtlinie anzeigen","Liste aktualisieren","Erlaubnis hinzufügen","Erlaubnis entfernen","Verweigerung hinzufügen","Verweigerung entfernen"})
            operations->appendItem(item);
        operations->setCurrentItem(0);
        auto* buttons=new FXHorizontalFrame(body,LAYOUT_FILL_X|PACK_UNIFORM_WIDTH);
        new FXFrame(buttons,LAYOUT_FILL_X);
        new FXButton(buttons,"Weiter",nullptr,&dlg,FXDialogBox::ID_ACCEPT,BUTTON_NORMAL|BUTTON_DEFAULT);
        new FXButton(buttons,"Schließen",nullptr,&dlg,FXDialogBox::ID_CANCEL,BUTTON_NORMAL);
        if(!dlg.execute(PLACEMENT_OWNER)) return;
        int idx=list->getCurrentItem(),act=operations->getCurrentItem();
        if(act==1) continue;
        if(idx<0 || static_cast<size_t>(idx)>=rows.size()) continue;
        const auto old=rows[idx]; previous=first(old,"objectguid");
        if(act==0) {psopanel::report(owner,"Kennwortreplikationsrichtlinie",details(old));continue;}
        FXString account;
        if(!mmc::askText(owner,"Kennwortreplikation","Anmeldename (sAMAccountName; Computer mit $):",account,true)) continue;
        Record target;
        if(!principal(domain.baseDN.text(),account.text(),target) || !permitted(act,old,target,sid)) {
            fail(owner,"Nicht zulässig oder nicht verlässlich prüfbar. Erlaubnis nur für einzelne normale Benutzer/Computer; Standard-Verweigerungen bleiben geschützt.");continue;
        }
        const char* attr=act<=3?rodc::allow:rodc::deny;
        const bool add=act==2||act==4;
        std::string msg=std::string(add?"Hinzufügen: ":"Entfernen: ")+(act<=3?"Erlaubnis":"Verweigerung")+
            "\nRODC: "+first(old,"dnshostname")+"\nKonto: "+first(target,"dn")+
            "\nÄnderungen beeinflussen den künftigen Kennwortcache. Bereits gespeicherte Kennwörter werden nicht gelöscht. Fortfahren?";
        if(ice2kui::question(owner,MBOX_YES_NO,"Kennwortreplikation","%s",msg.c_str())!=MBOX_CLICKED_YES) continue;
        std::string sidNow;
        std::vector<Record> fresh;
        Record checked;
        if(ensureAdminCreds(owner).empty()) continue;
        if(!state(domain,sidNow)||sidNow!=sid ||
            !search(first(old,"dn"),"base","(objectClass=computer)",attrs(),fresh)||fresh.size()!=1 ||
            !rodc::isRodc(fresh[0])||!pso::same(old,fresh[0])||
            !rodc::complete(fresh[0],rodc::allow)||!rodc::complete(fresh[0],rodc::deny)||
            !principal(domain.baseDN.text(),account.text(),checked)||!pso::same(target,checked)||
            !permitted(act,fresh[0],checked,sid)) {
            fail(owner,"RODC, Konto oder Richtlinie hat sich verändert; erneut prüfen.");continue;
        }
        // Atomic LDAP add/delete of one DN, no replace of the policy.
        std::string ldif=ldifAttrLine("dn",first(old,"dn"))+"changetype: modify\n"+
            (add?"add: ":"delete: ")+attr+"\n"+ldifAttrLine(attr,first(checked,"dn"))+"-\n";
        std::string log; FXString errorMsg;
        if(!runLdapChange(owner,domain.realm,ldif,false,log,errorMsg,true)) {fail(owner,errorMsg.text());continue;}
        auto expected=rodc::values(fresh[0],attr);
        auto other=std::string(attr)==rodc::allow?rodc::deny:rodc::allow;
        auto dn=fold(first(checked,"dn"));
        if(add) expected.insert(dn); else expected.erase(dn);
        auto unchanged=rodc::values(fresh[0],other);
        std::vector<Record> after;
        if(!search(first(old,"dn"),"base","(objectClass=computer)",attrs(),after)||after.size()!=1||
           first(after[0],"objectguid")!=previous||!rodc::isRodc(after[0])||
           !rodc::complete(after[0],attr)||!rodc::complete(after[0],other)||
           rodc::values(after[0],attr)!=expected||rodc::values(after[0],other)!=unchanged)
            fail(owner,"LDAP-Änderung gemeldet, aber Rückleseprüfung nicht eindeutig. Nicht blind wiederholen.");
        else ice2kui::information(owner,MBOX_OK,"Kennwortreplikation","Richtlinie am schreibbaren DC bestätigt. Replikation und Client-Anmeldung separat prüfen.");
    }
}
}
