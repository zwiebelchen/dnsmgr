// Command planning for Samba AD trusts, independent of FOX.
#pragma once
#include "../common/ad/credentials.h"
#include <vector>

namespace ice2ktrust {
enum class Type { External, Forest };
enum class Direction { Incoming, Outgoing, Both };

// Forest trusts need forest functional level 2003 or higher on both sides.
inline bool canCreateForest(bool modernTools, bool rootDomain, const std::string& forestLevel) {
    return modernTools && rootDomain && !forestLevel.empty() && forestLevel.find("2000") == std::string::npos;
}

// samba-tool prints progress and errors; stderr may arrive before stdout.
inline std::string errorLine(const std::string& out) {
    size_t p = out.compare(0, 6, "ERROR:") == 0 ? 0 : std::string::npos;
    const size_t later = out.rfind("\nERROR:");
    if (later != std::string::npos) p = later + 1;
    if (p == std::string::npos) return {};
    size_t e = out.find('\n', p);
    return out.substr(p, e == std::string::npos ? std::string::npos : e - p);
}

// After a trust was removed, winbind keeps its old secure channel. A new trust
// to the same domain is then created but fails validation until Samba restarts.
inline bool staleChannel(const std::string& out) {
    const std::string e = errorLine(out);
    return e.find("WERR_ACCOUNT_DISABLED") != std::string::npos ||
           e.find("WERR_NO_SUCH_DOMAIN") != std::string::npos ||
           e.find("WERR_NETNAME_DELETED") != std::string::npos ||
           e.find("WERR_CANT_ACCESS_DOMAIN_INFO") != std::string::npos ||
           e.find("WERR_NO_TRUST") != std::string::npos;
}

// One side still runs at forest functional level 2000
inline bool forestLevelTooLow(const std::string& out) {
    return errorLine(out).find("WERR_INVALID_DOMAIN_STATE") != std::string::npos;
}

// samba-tool always ends a one-way forest trust with this error: the trusted
// side asks for the partner's namespaces over a channel that only the trusting
// side has. Both trust objects exist; the trusting side decides whether it works.
inline bool oneWayForestNotice(const std::string& out, Type type, Direction direction) {
    if (type != Type::Forest || direction == Direction::Both) return false;
    const std::string e = errorLine(out);
    return e.find("netr_DsRGetForestTrustInformation() failed") != std::string::npos && !forestLevelTooLow(out) &&
           e.find(direction == Direction::Outgoing ? "REMOTE_DC[" : "LOCAL_DC[") != std::string::npos;
}

inline std::string explain(const std::string& out, const std::string& remote) {
    const std::string e = errorLine(out);
    auto has = [&](const char* t) { return e.find(t) != std::string::npos; };
    if (has("Failed to find a writeable DC"))
        return "Für " + remote + " wurde kein Domänencontroller gefunden.\n\n"
               "Richten Sie auf beiden Seiten in der DNS-Verwaltung eine bedingte Weiterleitung\n"
               "zur jeweils anderen Domäne ein und prüfen Sie die Netzwerkverbindung.";
    if (has("0xC000006D") || has("0xC000006A") || has("0xC0000064"))
        return "Die Anmeldung an " + remote + " ist fehlgeschlagen. Benutzername oder Kennwort sind falsch.";
    if (has("0xC0000022"))
        return "Das Konto darf in " + remote + " keine Vertrauensstellungen verwalten.\n"
               "Verwenden Sie dort ein Mitglied der Domänen-Admins.";
    if (forestLevelTooLow(out))
        return "Eine der beiden Gesamtstrukturen arbeitet noch auf Funktionsebene 2000.\n"
               "Dort gibt es nur externe Vertrauensstellungen. Wählen Sie diese Art oder heben\n"
               "Sie die Funktionsebene auf beiden Seiten auf mindestens 2003 an.";
    if (has("already exist"))
        return "Zu " + remote + " besteht auf mindestens einer Seite schon eine Vertrauensstellung.\n"
               "Entfernen Sie diese zuerst.";
    if (has("0xC0000133"))
        return "Die Uhren beider Seiten gehen zu weit auseinander.";
    return {};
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
