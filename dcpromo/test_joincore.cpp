#include "joincore.h"
#include <cassert>
#include <iostream>
using namespace ice2kjoin;
int main() {
    assert(validTarget("ad.example.org","dc01.ad.example.org","dc02"));
    assert(!validTarget("ad.example.org","dc02.ad.example.org","DC02"));
    assert(!validTarget("ad.example.org","dc01.other.example.org","dc02"));
    assert(!validTarget("ad.example.org","dc01.ad.example.org","-dc"));
    assert(!validTarget("ad.example.org","dc01.ad.example.org","long-computer-name"));
    assert(infoValue("Forest : example.org\nDomain : ad.example.org\n","Domain")=="ad.example.org");
    assert(infoValue("Not Domain : ad.example.org\n","Domain").empty());
    assert(containsLine("Load smb config OK.\nstandalone server\n","standalone server"));
    assert(!containsLine("not a standalone server","standalone server"));
    assert(accountExists("DC01$\nDc02$\n","DC02"));
    assert(!accountExists("DC021$\n","DC02"));
    assert(hasInboundReplication("==== INBOUND NEIGHBORS ====\n DC=ad\n Last success @ yesterday\n==== OUTBOUND NEIGHBORS ====\n"));
    assert(!hasInboundReplication("==== INBOUND NEIGHBORS ====\n==== OUTBOUND NEIGHBORS ====\n Last success @ yesterday"));
    auto args=joinArgs("ad.example.org","dc01.ad.example.org","dc02","Administrator","/tmp/auth");
    assert(args.size()==13 && args[5]=="ad.example.org" && args[6]=="DC" && args[8]=="--dns-backend=BIND9_DLZ");
    assert(args[10]=="Administrator@ad.example.org" && args[12]=="/tmp/auth");
    assert(joinArgs("ad.example.org","dc01.ad.example.org","dc02","admin%secret","/tmp/auth").empty());
    std::cout<<"Replica join planning tests passed.\n";
}
