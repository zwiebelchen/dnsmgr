#include "msa.h"
#include <cassert>
#include <iostream>

int main() {
    using namespace msa;
    assert(name("svc-sql") && sam("svc-sql$"));
    for (auto n:{"","-svc","svc-","svc$","svc,OU=x","svc_a","--name","0123456789012345","s\nvc"}) assert(!name(n));
    assert(fqdn("Svc.Example.org","EXAMPLE.ORG"));
    for (auto n:{"example.org","a.other.org","a..example.org","a.example.org.","a-.example.org","*.example.org","a.example.org.evil"}) assert(!fqdn(n,"example.org"));
    assert(create("svc","svc.example.org","EXAMPLE.ORG",30)==std::vector<std::string>({"samba-tool","service-account","create","--name=svc","--dns-host-name=svc.example.org","--managed-password-interval=30"}));
    assert(create("svc","svc.example.org","example.org",0).empty());
    assert(update("svc$","svc.example.org","example.org").size()==5);
    assert(msa::remove("svc$").back()=="--name=svc$" && msa::remove("svc").empty());
    assert(writeLevels(5,5) && !writeLevels(4,5) && !writeLevels(5,4));
    assert(writableDC("FALSE",0x2000) && writableDC("",0x2000));
    assert(!writableDC("TRUE",0x2000) && !writableDC("FALSE",0x04002000) &&
           !writableDC("FALSE",0x2002) && !writableDC("FALSE",0x1000));
    assert(domainPrincipal("S-1-5-21-1-2-3-1000","S-1-5-21-1-2-3"));
    assert(!domainPrincipal("S-1-5-21-1-2-3-515","S-1-5-21-1-2-3"));
    assert(!domainPrincipal("S-1-5-21-1-2-30-1000","S-1-5-21-1-2-3"));
    assert(membership("add","svc$","S-1-5-21-1-2-3-1000","S-1-5-21-1-2-3").back()=="--principal=S-1-5-21-1-2-3-1000");
    assert(membership("add","svc$","S-1-1-0","S-1-5-21-1-2-3").empty());
    std::string b={1,5,0,0,0,0,0,5,21,0,0,0,1,0,0,0,2,0,0,0,3,0,0,0,char(0xe8),3,0,0};
    assert(sid(b)=="S-1-5-21-1-2-3-1000" && sid(b+"x").empty());
    Record target{{"objectclass","computer"},{"objectclass","user"},{"objectguid",std::string(16,'x')},{"objectsid",b}};
    assert(safePrincipal(target,"S-1-5-21-1-2-3"));
    target.emplace("objectclass","msDS-GroupManagedServiceAccount"); assert(gmsa(target));
    // The value case is in fact immaterial: gMSA can never be a retrieval computer.
    assert(hasClass(target,"msds-groupmanagedserviceaccount"));
    assert(!safePrincipal(target,"S-1-5-21-1-2-3"));
    target.emplace("objectclass","msDS-DelegatedManagedServiceAccount");
    assert(!gmsa(target)&&!standalone(target)&&!computer(target));
    int64_t now=1800000000, nt=(now+ntEpoch)*ticksPerSec;
    Record key{{"name","12345678-9abc-1234-5678-abcdef123456"},
               {"mskds-usestarttime",std::to_string(nt-1)},
               {"mskds-createtime",std::to_string(nt-tenHours)}};
    assert(usableKey(key,now) && !usableKey(key,now-1));
    std::string head="Account-DN: CN=svc,DC=test\nAccounts or groups that are able to retrieve this group managed service account password:\n";
    std::vector<std::string> before,after;
    assert(parseMembership("noise\n"+head+"  CN=Admin,DC=test\n","cn=svc,dc=test",before));
    assert(parseMembership(head+"  CN=Admin,DC=test\n  CN=Server,DC=test\n","cn=svc,dc=test",after));
    assert(membershipChange(before,after,"CN=Server,DC=test",true));
    assert(membershipChange(after,before,"CN=Server,DC=test",false));
    assert(!membershipChange(before,after,"CN=Other,DC=test",true));
    assert(!parseMembership(head+"broken\n","cn=svc,dc=test",after));
    assert(!parseMembership(head+"  CN=Admin,DC=test\n  cn=admin,dc=test\n","cn=svc,dc=test",after));
    assert(!parseMembership(head,"CN=other,DC=test",after));
    std::cout << "MSA model tests passed\n";
}
