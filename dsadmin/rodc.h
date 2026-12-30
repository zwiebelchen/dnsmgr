// Password replication policy (PRP) model. No password/cache data.
#pragma once
#include "msa.h"
#include <set>
namespace rodc {
using msa::Record;
using msa::first;
using msa::fold;
inline constexpr const char* allow="msDS-RevealOnDemandGroup";
inline constexpr const char* deny="msDS-NeverRevealGroup";
inline bool isRodc(const Record& r) {
    int64_t uac;
    return msa::computer(r) && first(r,"objectguid").size()==16 &&
        !first(r,"dn").empty() && !first(r,"samaccountname").empty() &&
        !first(r,"dnshostname").empty() && !first(r,"msds-krbtgtlink").empty() &&
        !first(r,"usnchanged").empty() &&
        pso::integer(first(r,"useraccountcontrol"),uac) && uac>=0 && uac<=0xffffffffLL &&
        (uac&0x04000000) && (uac&0x1000) && !(uac&(0x2000|2));
}
inline bool complete(const Record& r,const std::string& attr) {
    const std::string k=fold(attr);
    for (auto& kv:r) if (kv.first.compare(0,k.size()+1,k+";")==0) return false;
    return true;
}
inline std::set<std::string> values(const Record& r,const std::string& attr) {
    std::set<std::string> out;
    auto range=r.equal_range(fold(attr));
    for(auto i=range.first;i!=range.second;++i) out.insert(fold(i->second));
    return out;
}
inline bool protectedDefaults(const std::set<std::string>& denySids,const std::string& domainSid) {
    for (const auto& sid: {domainSid+"-572",std::string("S-1-5-32-544"),
        std::string("S-1-5-32-548"),std::string("S-1-5-32-549"),std::string("S-1-5-32-551")})
        if (!denySids.count(sid)) return false;
    return true;
}
inline bool ordinary(const Record& r,const std::string& domainSid,const std::set<std::string>& denySids) {
    const auto sid=msa::sid(first(r,"objectsid"));
    if (!msa::domainPrincipal(sid,domainSid) || first(r,"objectguid").size()!=16 ||
        !complete(r,"tokenGroups") || !complete(r,"sIDHistory") || r.count("sidhistory") ||
        (r.count("admincount") && first(r,"admincount")!="0") ||
        denySids.count(sid) || !protectedDefaults(denySids,domainSid)) return false;
    bool computer=msa::computer(r);
    bool user=msa::hasClass(r,"user") && !msa::hasClass(r,"computer") &&
        !msa::gmsa(r) && !msa::standalone(r) && !msa::hasClass(r,"msds-delegatedmanagedserviceaccount");
    int64_t uac,pg;
    if ((!computer&&!user) || !pso::integer(first(r,"useraccountcontrol"),uac) ||
        uac<0 || uac>0xffffffffLL || (uac&(0x04000000|0x01000000|0x00080000|0x2000|0x0800|0x20|2)) ||
        (computer?!(uac&0x1000):!(uac&0x0200)) ||
        !pso::integer(first(r,"primarygroupid"),pg) || pg!=(computer?515:513)) return false;
    // Require a complete calculated token incl. primary group. Reject
    // all privileged/default group RIDs except ordinary Users/Computers;
    // reject other domains and built-in operator/administrator groups.
    const std::string primary=domainSid+"-"+std::to_string(pg);
    bool seenPrimary=false;
    auto token=r.equal_range("tokengroups");
    for(auto i=token.first;i!=token.second;++i) {
        auto group=msa::sid(i->second);
        if (group.empty() || denySids.count(group)) return false;
        if (group==primary) {seenPrimary=true;continue;}
        if (group==domainSid+"-513" || group==domainSid+"-515" ||
            group=="S-1-5-32-545" || group=="S-1-5-11" || group=="S-1-1-0") continue;
        if (!msa::domainPrincipal(group,domainSid)) return false;
    }
    return seenPrimary;
}
// "B:96:<hex>:CN=..." -> "CN=..."; gewöhnliche DNs bleiben
inline std::string plainDn(const std::string& v) {
    if (v.compare(0,2,"B:")!=0) return v;
    size_t a=v.find(':',2), b=a==std::string::npos?a:v.find(':',a+1);
    return b==std::string::npos?v:v.substr(b+1);
}
inline bool mayRemoveDeny(const std::string& sid,const std::string& domainSid) {
    // All default/built-in/foreign identities remain protected.
    return msa::domainPrincipal(sid,domainSid);
}
}
