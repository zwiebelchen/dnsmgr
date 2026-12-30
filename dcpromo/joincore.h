// Validation and argument planning for writable and read-only replica DCs.
#pragma once
#include "../common/ad/credentials.h"
#include <algorithm>
#include <cctype>
#include <sstream>
#include <vector>

namespace ice2kjoin {
inline std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
inline std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(" \t\r\n")-a+1);
}
inline bool validHost(const std::string& s) {
    if (s.empty() || s.size()>15 || s.front()=='-' || s.back()=='-') return false;
    for (char c : s) if (!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-')) return false;
    return true;
}
inline bool validTarget(const std::string& domain, const std::string& source, const std::string& host) {
    if (!ice2kad::validDnsDomain(domain) || !ice2kad::validDnsDomain(source) || !validHost(host)) return false;
    auto d = lower(domain), s = lower(source);
    return s.size()>d.size()+1 && s.compare(s.size()-d.size()-1,d.size()+1,"."+d)==0 && s!=lower(host)+"."+d;
}
inline std::string infoValue(const std::string& output, const std::string& key) {
    std::istringstream lines(output); std::string line;
    while (std::getline(lines,line)) {
        auto sep=line.find(':');
        if (sep!=std::string::npos && trim(line.substr(0,sep))==key) return trim(line.substr(sep+1));
    }
    return {};
}
inline bool containsLine(const std::string& output,const std::string& expected) {
    std::istringstream lines(output); std::string line;
    while (std::getline(lines,line)) if (lower(trim(line))==lower(expected)) return true;
    return false;
}
inline bool accountExists(const std::string& output,const std::string& host) {
    return containsLine(output,host+"$");
}
inline bool hasInboundReplication(const std::string& output) {
    auto begin=output.find("==== INBOUND NEIGHBORS ====");
    auto end=output.find("==== OUTBOUND NEIGHBORS ====",begin);
    if (begin==std::string::npos || end==std::string::npos) return false;
    return output.substr(begin,end-begin).find("Last success @")!=std::string::npos;
}
// Windows 2000 compatible domains keep DNS in the domain partition and use
// Samba's own DNS server; every further DC has to do the same.
inline bool level2000(const std::string& out) {
    return infoValue(out,"Domain function level")=="(Windows) 2000";
}
// Host-only bridges and container links (libvirt, Docker, Podman, LXC...).
// Their addresses are the same on every host and unreachable for clients;
// Samba would otherwise publish them in DNS as addresses of the DC.
inline bool virtualInterface(const std::string& n) {
    for (const char* p : {"virbr","docker","veth","vnet","cni","podman","lxcbr","lxdbr","incusbr","flannel","cali"})
        if (n.compare(0,std::string(p).size(),p)==0) return true;
    // Docker user networks: br-<12 hex digits>. Plain br0/vmbr0 are real.
    return n.size()==15 && n.compare(0,3,"br-")==0 &&
        n.find_first_not_of("0123456789abcdef",3)==std::string::npos;
}
// Value for smb.conf "interfaces", empty if Samba's default is fine.
inline std::string adInterfaces(const std::vector<std::string>& names) {
    std::string value="lo"; bool found=false, real=false;
    for (auto& n : names) {
        if (n=="lo") continue;
        if (virtualInterface(n)) { found=true; continue; }
        if ((" "+value+" ").find(" "+n+" ")==std::string::npos) value+=" "+n;
        real=true;
    }
    return found&&real ? value : std::string();
}
// Conservative RODC join gate: both levels at least 2008 (no implicit raise).
inline bool rodcLevel(const std::string& v) {
    return v=="(Windows) 2008" || v=="(Windows) 2008 R2" || v=="(Windows) 2012" ||
        v=="(Windows) 2012 R2" || v=="(Windows) 2016" || v=="(Windows) higher than 2016";
}
inline bool rodcLevels(const std::string& out) {
    return rodcLevel(infoValue(out,"Forest function level")) &&
           rodcLevel(infoValue(out,"Domain function level")) &&
           rodcLevel(infoValue(out,"Lowest function level of a DC"));
}
inline bool writableSource(const std::string& out,const std::string& source) {
    std::string hostname,uac;
    std::istringstream lines(out); std::string line;
    while (std::getline(lines,line)) {
        auto sep=line.find(':');
        if (sep==std::string::npos) continue;
        auto key=lower(trim(line.substr(0,sep)));
        if (key=="dnshostname") {
            if (!hostname.empty()) return false;
            hostname=trim(line.substr(sep+1));
        } else if (key=="useraccountcontrol") {
            if (!uac.empty()) return false;
            uac=trim(line.substr(sep+1));
        }
    }
    if (lower(hostname)!=lower(source)) return false;
    if (uac.empty() || uac.size()>10 || uac.find_first_not_of("0123456789")!=std::string::npos) return false;
    auto flags=std::stoull(uac);
    return flags<=0xffffffffUL && (flags&0x2000) && !(flags&0x04000002);
}
inline bool validSite(const std::string& s) {
    if (s.empty()) return true; // Samba chooses the discovered site.
    if (s.size()>64 || s.front()=='-' || s.front()==' ' || s.back()==' ') return false;
    for (unsigned char c:s)
        if (!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c==' ')) return false;
    return true;
}
// Only edit the freshly generated SYSVOL/NETLOGON definitions. Effective
// read-only settings are also checked by testparm before starting Samba.
inline std::string readOnlySysvol(const std::string& conf) {
    std::istringstream lines(conf); std::string line,out;
    bool target=false;
    while (std::getline(lines,line)) {
        auto t=lower(trim(line));
        if (!t.empty() && t.front()=='[') {
            target=t=="[sysvol]"||t=="[netlogon]";
            out+=line+"\n";
            if (target) out+="\tread only = yes\n";
            continue;
        }
        auto p=t.find('=');
        auto key=p==std::string::npos?"":trim(t.substr(0,p));
        if (target && (key=="read only"||key=="writable"||key=="writeable"||key=="write list"||key=="admin users")) continue;
        out+=line+"\n";
    }
    return out;
}
inline std::vector<std::string> joinArgs(const std::string& domain,const std::string& source,
    const std::string& host,const std::string& account,const std::string& authFile,
    bool rodc=false,const std::string& site={},const std::string& interfaces={},bool win2k=false) {
    if (!validTarget(domain,source,host)||!ice2kad::validAccount(account)||authFile.empty()||!validSite(site)||(rodc&&win2k)) return {};
    std::vector<std::string> args={"timeout","1800","samba-tool","domain","join",domain,rodc?"RODC":"DC","--server="+source,
        win2k?"--dns-backend=SAMBA_INTERNAL":"--dns-backend=BIND9_DLZ","-U",ice2kad::qualifiedAccount(account,domain),"-A",authFile};
    if (!site.empty()) args.push_back("--site="+site);
    if (!interfaces.empty()) args.push_back("--option=interfaces="+interfaces);
    if (win2k) args.push_back("--option=dns forwarder=127.0.0.1:5353");
    if (rodc) args.push_back("--use-kerberos=required");
    return args;
}
} // namespace ice2kjoin
