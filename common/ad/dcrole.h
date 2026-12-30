// Local, read-only Samba role probe. No credentials or database writes.
#pragma once
#include <string>
#include <sstream>
namespace ice2kdc {
enum Role { Unknown, Writable, ReadOnly };
inline constexpr const char* probe =
    "from samba.param import LoadParm\n"
    "from samba.auth import system_session\n"
    "from samba.samdb import SamDB\n"
    "lp=LoadParm(); lp.load_default()\n"
    "db=SamDB(session_info=system_session(),lp=lp)\n"
    "print('ICE2K_DC_ROLE=RODC' if db.am_rodc() else 'ICE2K_DC_ROLE=WRITABLE')\n";
inline Role parse(int rc, const std::string& raw) {
    if (rc!=0) return Unknown;
    Role role=Unknown;
    std::istringstream lines(raw);
    std::string line;
    while (std::getline(lines,line)) {
        if (line.compare(0,14,"ICE2K_DC_ROLE=")!=0) continue;
        if (role!=Unknown) return Unknown;
        if (line=="ICE2K_DC_ROLE=RODC") role=ReadOnly;
        else if (line=="ICE2K_DC_ROLE=WRITABLE") role=Writable;
        else return Unknown;
    }
    return role;
}
}
