#include "rodc.h"
#include <cassert>
#include <iostream>
using namespace rodc;
static std::string sid(std::initializer_list<uint32_t> parts) {
    std::string raw(8,'\0');raw[0]=1;raw[1]=parts.size();raw[7]=5;
    for(auto x:parts) for(int j=0;j<4;++j) raw+=char((x>>(8*j))&255);
    return raw;
}
int main() {
    const std::string domain="S-1-5-21-1-2-3";
    const std::set<std::string> defaults={domain+"-572","S-1-5-32-544","S-1-5-32-548","S-1-5-32-549","S-1-5-32-551"};
    Record user={{"objectclass","user"},{"objectsid",sid({21,1,2,3,1401})},
        {"objectguid",std::string(16,'u')},{"useraccountcontrol","512"},{"primarygroupid","513"},
        {"tokengroups",sid({21,1,2,3,513})},{"tokengroups",sid({32,545})}};
    assert(protectedDefaults(defaults,domain));
    assert(ordinary(user,domain,defaults));
    auto missing=defaults; missing.erase(domain+"-572");
    assert(!ordinary(user,domain,missing));
    auto admin=user;admin.emplace("tokengroups",sid({21,1,2,3,512}));
    assert(!ordinary(admin,domain,defaults));
    admin=user;admin.emplace("admincount","1");
    assert(!ordinary(admin,domain,defaults));
    admin=user;admin.emplace("sidhistory",sid({21,1,2,3,500}));
    assert(!ordinary(admin,domain,defaults));
    auto partial=user;partial.emplace("tokengroups;range=0-1499",sid({21,1,2,3,513}));
    assert(!ordinary(partial,domain,defaults));
    auto noToken=user;noToken.erase("tokengroups");
    assert(!ordinary(noToken,domain,defaults));
    auto denied=user;denied.emplace("tokengroups",sid({21,1,2,3,572}));
    assert(!ordinary(denied,domain,defaults));
    auto custom=defaults;custom.insert(domain+"-1401");
    assert(!ordinary(user,domain,custom));
    auto computer=user;computer.emplace("objectclass","computer");computer.erase("useraccountcontrol");computer.emplace("useraccountcontrol","4096");
    computer.erase("primarygroupid");computer.emplace("primarygroupid","515");
    computer.erase("tokengroups");computer.emplace("tokengroups",sid({21,1,2,3,515}));
    assert(ordinary(computer,domain,defaults));
    auto dc=computer;dc.erase("useraccountcontrol");dc.emplace("useraccountcontrol","67112960");
    assert(!ordinary(dc,domain,defaults));
    dc.emplace("dn","CN=RODC");dc.emplace("samaccountname","RODC$");dc.emplace("dnshostname","rodc.example.org");
    dc.emplace("msds-krbtgtlink","CN=krbtgt_rodc");dc.emplace("usnchanged","10");
    assert(isRodc(dc));assert(!isRodc(computer));
    dc.emplace("msds-neverrevealgroup;range=0-1499","CN=x");
    assert(!complete(dc,deny));
    assert(!mayRemoveDeny(domain+"-572",domain));
    assert(!mayRemoveDeny("S-1-5-32-544",domain));
    assert(!mayRemoveDeny("S-1-5-21-4-5-6-1401",domain));
    assert(mayRemoveDeny(domain+"-1401",domain));
    assert(plainDn("B:4:AB12:CN=x,DC=y")=="CN=x,DC=y");
    assert(plainDn("CN=x,DC=y")=="CN=x,DC=y");
    std::cout<<"RODC PRP model tests passed.\n";
}
