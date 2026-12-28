// Temporary Samba authentication file. Never put passwords in command arguments.
#pragma once

#include <cerrno>
#include <cstdlib>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace ice2kad {
inline bool validSecret(const std::string& secret) {
    // Samba's authentication-file parser strips leading spaces and tabs.
    return !secret.empty() && secret.front() != ' ' && secret.front() != '\t' &&
           secret.find_first_of("\r\n") == std::string::npos &&
           secret.find('\0') == std::string::npos;
}
inline bool validAccount(const std::string& account) {
    return !account.empty() && account.front() != '-' &&
           account.find_first_of("%\r\n") == std::string::npos &&
           account.find('\0') == std::string::npos;
}
inline bool validDnsDomain(const std::string& name) {
    if (name.empty() || name.size() > 253 || name.find('.') == std::string::npos) return false;
    size_t start = 0;
    while (start < name.size()) {
        size_t end = name.find('.', start);
        if (end == std::string::npos) end = name.size();
        if (end == start || end - start > 63 || name[start] == '-' || name[end-1] == '-') return false;
        for (size_t i = start; i < end; ++i) {
            char c = name[i];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '-')) return false;
        }
        if (end == name.size()) return true;
        start = end + 1;
    }
    return false;
}

class AuthFile {
    std::string name_;
public:
    AuthFile(const AuthFile&) = delete;
    AuthFile& operator=(const AuthFile&) = delete;
    explicit AuthFile(const std::string& secret) {
        if (!validSecret(secret)) return;
        char path[] = "/tmp/ice2k-ad-auth-XXXXXX";
        int fd = mkstemp(path);
        if (fd < 0) return;
        name_ = path;
        const std::string data = "password = " + secret + "\n";
        size_t done = 0;
        bool ok = fchmod(fd, S_IRUSR | S_IWUSR) == 0;
        while (ok && done < data.size()) {
            ssize_t n = write(fd, data.data()+done, data.size()-done);
            if (n < 0 && errno == EINTR) continue;
            if (n <= 0) { ok = false; break; }
            done += static_cast<size_t>(n);
        }
        if (close(fd) != 0) ok = false;
        if (!ok) { unlink(name_.c_str()); name_.clear(); }
    }
    ~AuthFile() { if (!name_.empty()) unlink(name_.c_str()); }
    const std::string& path() const { return name_; }
    explicit operator bool() const { return !name_.empty(); }
};

inline std::string qualifiedAccount(const std::string& account, const std::string& domain) {
    if (account.find_first_of("@\\/") != std::string::npos) return account;
    return account + "@" + domain;
}
} // namespace ice2kad
