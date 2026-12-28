// Command planning for Samba AD trusts, independent of FOX.
#pragma once
#include "../common/ad/credentials.h"
#include <vector>

namespace ice2ktrust {
enum class Type { External, Forest };
enum class Direction { Incoming, Outgoing, Both };

inline bool canCreateForest(bool modernTools, bool rootDomain) {
    return modernTools && rootDomain;
}

inline std::vector<std::string> createArgs(const std::string& remote, Type type,
       Direction direction, const std::string& account, const std::string& authFile) {
    if (!ice2kad::validDnsDomain(remote) || !ice2kad::validAccount(account) || authFile.empty())
        return {};
    return {"timeout", "180", "samba-tool", "domain", "trust", "create", remote,
            type == Type::Forest ? "--type=forest" : "--type=external",
            direction == Direction::Both ? "--direction=both" :
            direction == Direction::Incoming ? "--direction=incoming" : "--direction=outgoing",
            "--create-location=both", "-U", ice2kad::qualifiedAccount(account, remote), "-A", authFile};
}
} // namespace ice2ktrust
