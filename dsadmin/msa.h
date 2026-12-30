// Managed service account validation and native Samba CLI argument planning.
#pragma once
#include "pso.h"
#include <sstream>

namespace msa {
using pso::Record;
using pso::first;
using pso::fold;
inline bool hasClass(const Record& r, const std::string& cls) {
    auto range=r.equal_range("objectclass");
    for (auto it=range.first;it!=range.second;++it) if (fold(it->second)==cls) return true;
    return false;
}
inline bool managedClass(const std::string& cls) {
    auto c=fold(cls);
    return c=="msds-managedserviceaccount" || c=="msds-groupmanagedserviceaccount" ||
           c=="msds-delegatedmanagedserviceaccount";
}
inline bool gmsa(const Record& r) { return hasClass(r,"msds-groupmanagedserviceaccount") && !hasClass(r,"msds-delegatedmanagedserviceaccount"); }
inline bool standalone(const Record& r) { return hasClass(r,"msds-managedserviceaccount") && !gmsa(r) && !hasClass(r,"msds-delegatedmanagedserviceaccount"); }
inline bool alphaNum(unsigned char c) {
    return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9');
}
inline bool label(const std::string& s,size_t max) {
    if (s.empty() || s.size()>max || !alphaNum(s.front()) || !alphaNum(s.back())) return false;
    for (unsigned char c:s) if (!alphaNum(c) && c!='-') return false;
    return true;
}
// Conservative Windows-compatible name, entered without the generated '$'.
inline bool name(const std::string& s) { return label(s,15); }
inline bool sam(const std::string& s) { return s.size()>1 && s.back()=='$' && name(s.substr(0,s.size()-1)); }
inline bool fqdn(const std::string& s,const std::string& realm) {
    if (s.size()>253 || realm.empty() || s.size()<=realm.size()+1 ||
        fold(s.substr(s.size()-realm.size()-1))!="."+fold(realm)) return false;
    size_t i=0;
    for (;;) {
        auto end=s.find('.',i);
        if (!label(s.substr(i,end==std::string::npos?end:end-i),63)) return false;
        if (end==std::string::npos) return true;
        i=end+1;
    }
}
inline std::string sid(const std::string& b) {
    if (b.size()<12 || static_cast<unsigned char>(b[0])!=1) return {};
    auto n=static_cast<unsigned char>(b[1]);
    if (n==0 || n>15 || b.size()!=8+4u*n) return {};
    uint64_t authority=0;
    for (size_t i=2;i<8;i++) authority=(authority<<8)|static_cast<unsigned char>(b[i]);
    std::string out="S-1-"+std::to_string(authority);
    for (size_t i=0;i<n;++i) {
        uint32_t v=0;
        for (size_t j=0;j<4;++j) v|=uint32_t(static_cast<unsigned char>(b[8+i*4+j]))<<(8*j);
        out+="-"+std::to_string(v);
    }
    return out;
}
inline bool domainPrincipal(const std::string& sid,const std::string& domainSid) {
    if (domainSid.compare(0,9,"S-1-5-21-")!=0 || sid.compare(0,domainSid.size()+1,domainSid+"-")!=0) return false;
    int64_t rid;
    return pso::integer(sid.substr(domainSid.size()+1),rid) && rid>=1000 && rid<=4294967295LL;
}
inline bool computer(const Record& r) {
    return hasClass(r,"computer") && !gmsa(r) && !standalone(r) && !hasClass(r,"msds-delegatedmanagedserviceaccount");
}
inline bool securityGroup(const Record& r) {
    return hasClass(r,"group") && pso::globalSecurityGroup(first(r,"grouptype"));
}
inline bool safePrincipal(const Record& r,const std::string& domainSid) {
    return first(r,"objectguid").size()==16 && domainPrincipal(sid(first(r,"objectsid")),domainSid) &&
           (computer(r)||securityGroup(r));
}
inline bool guidName(const std::string& s) {
    if (s.size()!=36) return false;
    for (size_t i=0;i<s.size();++i) {
        if (i==8||i==13||i==18||i==23) { if (s[i]!='-') return false; }
        else if (!(s[i]>='0'&&s[i]<='9') && !(s[i]>='a'&&s[i]<='f') && !(s[i]>='A'&&s[i]<='F')) return false;
    }
    return true;
}
inline bool validInterval(int days) { return days>=1 && days<=365; }
inline bool writeLevels(int64_t domain,int64_t forest) { return domain>=5 && forest>=5; }
inline bool writableDC(const std::string& rodc,int64_t uac) {
    // Writable DC trust account; reject disabled/partial-secrets accounts.
    return (rodc.empty()||fold(rodc)=="false") && uac>=0 && uac<=4294967295LL &&
           (uac&0x2000) && !(uac&(0x04000000|0x2));
}
inline bool keyMetadata(const Record& r,int64_t& start,int64_t& created) {
    return guidName(first(r,"name")) && pso::integer(first(r,"mskds-usestarttime"),start) && start>0 &&
           pso::integer(first(r,"mskds-createtime"),created) && created>0;
}
inline constexpr int64_t ntEpoch=11644473600LL, ticksPerSec=10000000;
inline constexpr int64_t tenHours=36000LL*ticksPerSec;
inline bool usableKey(const Record& r,int64_t unixSeconds) {
    int64_t start,created;
    if (!keyMetadata(r,start,created) || unixSeconds<0 ||
        unixSeconds>std::numeric_limits<int64_t>::max()/ticksPerSec-ntEpoch) return false;
    int64_t now=(unixSeconds+ntEpoch)*ticksPerSec;
    // Do not accelerate a newly generated key, even if an external tool backdates it.
    return start<=now && created<=now && now-created>=tenHours;
}
inline std::vector<std::string> create(const std::string& n,const std::string& dns,
                                       const std::string& realm,int days) {
    if (!name(n)||!fqdn(dns,realm)||!validInterval(days)) return {};
    return {"samba-tool","service-account","create","--name="+n,"--dns-host-name="+dns,
            "--managed-password-interval="+std::to_string(days)};
}
inline std::vector<std::string> update(const std::string& account,const std::string& dns,const std::string& realm) {
    if (!sam(account)||!fqdn(dns,realm)) return {};
    return {"samba-tool","service-account","modify","--name="+account,"--dns-host-name="+dns};
}
inline std::vector<std::string> remove(const std::string& account) {
    if (!sam(account)) return {};
    return {"samba-tool","service-account","delete","--name="+account};
}
inline std::vector<std::string> membership(const std::string& op,const std::string& account,
                                          const std::string& trusteeSid={}, const std::string& domainSid={}) {
    if (!sam(account) || (op!="show"&&op!="add"&&op!="remove")) return {};
    std::vector<std::string> args={"samba-tool","service-account","group-msa-membership",op,"--name="+account};
    if (op!="show") {
        if (!domainPrincipal(trusteeSid,domainSid)) return {};
        args.push_back("--principal="+trusteeSid);
    }
    return args;
}
// Strict parser for the non-secret native CLI membership view. Refuse ambiguous
// or unexpected output; unrepresentable SDDL is rejected by Samba itself.
inline bool parseMembership(const std::string& raw,const std::string& expectedDn,std::vector<std::string>& trustees) {
    trustees.clear();
    std::istringstream lines(raw);
    std::string line; bool dn=false,header=false;
    const std::string prefix="Account-DN: ";
    const std::string title="Accounts or groups that are able to retrieve this group managed service account password:";
    while (std::getline(lines,line)) {
        if (!line.empty()&&line.back()=='\r') line.pop_back();
        if (line.compare(0,prefix.size(),prefix)==0) {
            if (dn || header || fold(line.substr(prefix.size()))!=fold(expectedDn)) return false;
            dn=true;
        } else if (line==title) {
            if (!dn || header) return false;
            header=true;
        } else if (header && !line.empty()) {
            if (line.size()<3||line.compare(0,2,"  ")!=0||line[2]==' '||
                line.find('\0')!=std::string::npos) return false;
            std::string v=fold(line.substr(2));
            if (std::find(trustees.begin(),trustees.end(),v)!=trustees.end()) return false;
            trustees.push_back(v);
        } else if (dn && !line.empty()) return false;
    }
    std::sort(trustees.begin(),trustees.end());
    return dn&&header;
}
inline bool membershipChange(std::vector<std::string> before,std::vector<std::string> after,const std::string& dn,bool add) {
    auto v=fold(dn);
    auto it=std::find(before.begin(),before.end(),v);
    if (add) {
        if (it!=before.end()) return false;
        before.push_back(v);
    } else {
        if (it==before.end()) return false;
        before.erase(it);
    }
    std::sort(before.begin(),before.end()); std::sort(after.begin(),after.end());
    return before==after;
}
} // namespace msa
