#include "pso.h"
#include <cassert>
#include <iostream>

int main() {
    using namespace pso;
    assert(safeName("Privileged Users-01"));
    for (auto s : {"", "-x", " x", "x ", "a,b", "a=b", "a*","a(b)","a\\b","a\nb","a#b","ä"}) assert(!safeName(s));
    assert(globalSecurityGroup("-2147483646"));
    assert(globalSecurityGroup("2147483650"));
    assert(!globalSecurityGroup("2") && !globalSecurityGroup("-2147483644") && !globalSecurityGroup("-2147483640"));
    Settings s;
    assert(valid(s));
    auto args = command("create","Admins",s);
    assert(args.size()==16 && args[6]=="100" && args[8]=="--store-plaintext=off");
    assert(command("set","Admins",s)[6]=="--precedence=100");
    assert(command("delete","Admins",s).empty() && command("create","--help",s).empty());
    s.maxAge=1; assert(!valid(s)); s.maxAge=0;
    s.duration=10; assert(!valid(s)); s.duration=0; assert(valid(s)); s.window=0; assert(!valid(s)); s.threshold=0; assert(valid(s));
    Record r = {{"name","Admins"},{"objectguid",std::string(16,'x')},
        {"msds-passwordsettingsprecedence","100"},{"msds-passwordhistorylength","24"},
        {"msds-minimumpasswordlength","12"},{"msds-minimumpasswordage","-864000000000"},
        {"msds-maximumpasswordage","-9223372036854775808"},{"msds-lockoutduration","-9000000000"},
        {"msds-lockoutthreshold","5"},{"msds-lockoutobservationwindow","-9000000000"},
        {"msds-passwordcomplexityenabled","TRUE"},{"msds-passwordreversibleencryptionenabled","FALSE"},
        {"msds-psoappliesto","CN=B,DC=test"},{"msds-psoappliesto","CN=A,DC=test"}};
    assert(decode(r,s) && s==Settings{});
    assert(linked(r,"cn=b,dc=test") && links(r).size()==2);
    auto changed = r; changed.erase("msds-lockoutduration"); changed.emplace("msds-lockoutduration","-1");
    assert(!decode(changed,s) && !same(r,changed));
    changed = r; changed.emplace("msds-passwordhistorylength","24"); assert(!decode(changed,s));
    assert(same(r,r)); int out;
    assert(!interval("-9223372036854775808",out,minuteTicks,maxMins));
    assert(!bounded("1a",out,0,10) && !bounded(" 1",out,0,10));
    std::cout << "PSO model tests passed\n";
}
