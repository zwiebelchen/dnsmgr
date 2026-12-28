// Validation and argument planning for a writable replica DC.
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
inline std::vector<std::string> joinArgs(const std::string& domain,const std::string& source,
    const std::string& host,const std::string& account,const std::string& authFile) {
    if (!validTarget(domain,source,host)||!ice2kad::validAccount(account)||authFile.empty()) return {};
    return {"timeout","1800","samba-tool","domain","join",domain,"DC","--server="+source,
        "--dns-backend=BIND9_DLZ","-U",ice2kad::qualifiedAccount(account,domain),"-A",authFile};
}
} // namespace ice2kjoin
