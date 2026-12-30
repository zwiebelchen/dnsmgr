// Password Settings Objects: independently testable validation and CLI model.
#pragma once
#include <algorithm>
#include <cstdint>
#include <limits>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace pso {
using Record = std::multimap<std::string,std::string>;
inline std::string first(const Record& r, const std::string& k) {
    auto range = r.equal_range(k);
    return range.first != range.second && std::next(range.first) == range.second
        ? range.first->second : "";
}
inline std::string fold(std::string s) {
    for (auto& c : s) if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}
// Samba's current PSO CLI builds DNs and LDAP filters from its arguments.
// Do not pass names containing DN/filter syntax, controls or option prefixes.
inline bool safeName(const std::string& s) {
    if (s.empty() || s.size() > 64 || s.front() == '-' ||
        s.front() == ' ' || s.back() == ' ') return false;
    for (unsigned char c : s)
        if (!(c >= 'a' && c <= 'z') && !(c >= 'A' && c <= 'Z') &&
            !(c >= '0' && c <= '9') && c != ' ' && c != '.' && c != '_' && c != '-' && c != '$')
            return false;
    return true;
}
inline bool integer(const std::string& s, int64_t& value) {
    if (s.empty()) return false;
    size_t i = s[0] == '-' ? 1 : 0;
    if (i == s.size()) return false;
    for (; i < s.size(); ++i) if (s[i] < '0' || s[i] > '9') return false;
    try { value = std::stoll(s); return true; } catch (...) { return false; }
}
inline bool bounded(const std::string& s, int& value, int lo, int hi) {
    int64_t n;
    if (!integer(s,n) || n < lo || n > hi) return false;
    value = static_cast<int>(n); return true;
}
inline constexpr int maxPrecedence = 2147483647;
inline constexpr int maxDays = 36500;
inline constexpr int maxMins = 999999;
inline constexpr int64_t dayTicks = 864000000000LL, minuteTicks = 600000000LL;

struct Settings {
    int precedence = 100, history = 24, length = 12, minAge = 1, maxAge = 0;
    int duration = 15, threshold = 5, window = 15;
    bool complexity = true, reversible = false;
    bool operator==(const Settings& b) const {
        return precedence == b.precedence && history == b.history && length == b.length &&
               minAge == b.minAge && maxAge == b.maxAge && duration == b.duration &&
               threshold == b.threshold && window == b.window &&
               complexity == b.complexity && reversible == b.reversible;
    }
};
inline bool valid(const Settings& s) {
    return s.precedence >= 1 && s.history >= 0 && s.history <= 1024 &&
           s.length >= 0 && s.length <= 255 && s.minAge >= 0 && s.minAge <= maxDays &&
           s.maxAge >= 0 && s.maxAge <= maxDays && (s.maxAge == 0 || s.minAge < s.maxAge) &&
           s.duration >= 0 && s.duration <= maxMins && s.threshold >= 0 && s.threshold <= 65535 &&
           s.window >= 0 && s.window <= maxMins &&
           (s.threshold == 0 || (s.window > 0 && (s.duration == 0 || s.duration >= s.window)));
}
inline const std::vector<std::string>& attrs() {
    static const std::vector<std::string> a = {
        "name","objectGUID","msDS-PasswordSettingsPrecedence","msDS-PasswordComplexityEnabled",
        "msDS-PasswordReversibleEncryptionEnabled","msDS-PasswordHistoryLength","msDS-MinimumPasswordLength",
        "msDS-MinimumPasswordAge","msDS-MaximumPasswordAge","msDS-LockoutDuration",
        "msDS-LockoutThreshold","msDS-LockoutObservationWindow","msDS-PSOAppliesTo"
    };
    return a;
}
inline bool interval(const std::string& s, int& out, int64_t unit, int max, bool never = false) {
    int64_t n;
    if (!integer(s,n)) return false;
    if (never && n == std::numeric_limits<int64_t>::min()) { out = 0; return true; }
    // Never round or silently overwrite external sub-day/sub-minute settings.
    if (n > 0 || n < -unit * max || n % unit != 0) return false;
    out = static_cast<int>(-n / unit); return true;
}
inline bool flag(const std::string& s, bool& out) {
    auto v = fold(s);
    if (v != "true" && v != "false") return false;
    out = v == "true"; return true;
}
inline bool decode(const Record& r, Settings& s) {
    return bounded(first(r,"msds-passwordsettingsprecedence"),s.precedence,1,maxPrecedence) &&
        bounded(first(r,"msds-passwordhistorylength"),s.history,0,1024) &&
        bounded(first(r,"msds-minimumpasswordlength"),s.length,0,255) &&
        interval(first(r,"msds-minimumpasswordage"),s.minAge,dayTicks,maxDays) &&
        interval(first(r,"msds-maximumpasswordage"),s.maxAge,dayTicks,maxDays,true) &&
        interval(first(r,"msds-lockoutduration"),s.duration,minuteTicks,maxMins) &&
        bounded(first(r,"msds-lockoutthreshold"),s.threshold,0,65535) &&
        interval(first(r,"msds-lockoutobservationwindow"),s.window,minuteTicks,maxMins) &&
        flag(first(r,"msds-passwordcomplexityenabled"),s.complexity) &&
        flag(first(r,"msds-passwordreversibleencryptionenabled"),s.reversible) && valid(s);
}
inline std::vector<std::string> command(const std::string& action, const std::string& name, const Settings& s) {
    if (!safeName(name) || !valid(s) || (action != "create" && action != "set")) return {};
    return {"samba-tool","domain","passwordsettings","pso",action,name,
        (action == "create" ? "" : "--precedence=") + std::to_string(s.precedence),
        std::string("--complexity=")+(s.complexity?"on":"off"),
        std::string("--store-plaintext=")+(s.reversible?"on":"off"),
        "--history-length="+std::to_string(s.history),"--min-pwd-length="+std::to_string(s.length),
        "--min-pwd-age="+std::to_string(s.minAge),"--max-pwd-age="+std::to_string(s.maxAge),
        "--account-lockout-duration="+std::to_string(s.duration),
        "--account-lockout-threshold="+std::to_string(s.threshold),
        "--reset-account-lockout-after="+std::to_string(s.window)};
}
inline std::vector<std::string> links(const Record& r) {
    std::vector<std::string> v;
    auto range = r.equal_range("msds-psoappliesto");
    for (auto it=range.first; it!=range.second; ++it) v.push_back(it->second);
    std::sort(v.begin(),v.end()); return v;
}
inline bool linked(const Record& r, const std::string& dn) {
    for (auto& v : links(r)) if (fold(v)==fold(dn)) return true;
    return false;
}
inline bool same(const Record& a, const Record& b) {
    // Compare independently of LDAP multi-value order.
    std::vector<std::pair<std::string,std::string>> x(a.begin(),a.end()), y(b.begin(),b.end());
    std::sort(x.begin(),x.end()); std::sort(y.begin(),y.end()); return x == y;
}
inline bool globalSecurityGroup(const std::string& type) {
    int64_t n;
    return integer(type,n) && (n == -2147483646LL || n == 2147483650LL);
}
} // namespace pso
