#include "../common/ad/dcrole.h"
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
    auto ro=joinArgs("ad.example.org","dc01.ad.example.org","dc02","Administrator","/tmp/auth",true,"Branch Office");
    assert(ro.size()==15 && ro[6]=="RODC" && ro[13]=="--site=Branch Office" && ro.back()=="--use-kerberos=required");
    assert(joinArgs("ad.example.org","dc01.ad.example.org","dc02","Administrator","/tmp/auth",true,"a,CN=Sites").empty());
    assert(!validSite("--help") && !validSite("a\nsite"));
    const std::string levels="Forest function level: (Windows) 2008\nDomain function level: (Windows) 2008 R2\nLowest function level of a DC: (Windows) 2016\n";
    assert(rodcLevels(levels));
    assert(!rodcLevels("Forest function level: (Windows) 2003\n"+levels));
    assert(!rodcLevels("Forest function level: (Windows) 2008\nDomain function level: (Windows) 2008\n"));
    assert(writableSource("dNSHostName: dc01.ad.example.org\nuserAccountControl: 8192\n","dc01.ad.example.org"));
    assert(!writableSource("dNSHostName: dc01.ad.example.org\nuserAccountControl: 67112960\n","dc01.ad.example.org"));
    assert(!writableSource("dNSHostName: dc01.ad.example.org\nuserAccountControl: 8194\n","dc01.ad.example.org"));
    assert(!writableSource("dNSHostName: dc01.ad.example.org\nuserAccountControl: 8192\nuserAccountControl: 8192\n","dc01.ad.example.org"));
    auto roconf=readOnlySysvol("[global]\nread only = no\n[sysvol]\nread only = No\nwrite list = @users\n[netlogon]\nwritable = yes\n[other]\nread only = no\n");
    assert(roconf=="[global]\nread only = no\n[sysvol]\n\tread only = yes\n[netlogon]\n\tread only = yes\n[other]\nread only = no\n");
    assert(ice2kdc::parse(0,"ICE2K_DC_ROLE=RODC\n")==ice2kdc::ReadOnly);
    assert(ice2kdc::parse(0,"ICE2K_DC_ROLE=WRITABLE\n")==ice2kdc::Writable);
    assert(ice2kdc::parse(1,"ICE2K_DC_ROLE=WRITABLE\n")==ice2kdc::Unknown);
    assert(ice2kdc::parse(0,"ICE2K_DC_ROLE=RODC\nICE2K_DC_ROLE=WRITABLE\n")==ice2kdc::Unknown);
    assert(virtualInterface("virbr0") && virtualInterface("docker0") && virtualInterface("br-0123456789ab") && virtualInterface("vnet3"));
    assert(!virtualInterface("vmbr0") && !virtualInterface("br0") && !virtualInterface("eno1") && !virtualInterface("br-lan"));
    assert(adInterfaces({"lo","eth0","virbr0","eth0"})=="lo eth0");
    assert(adInterfaces({"lo","eth0"}).empty() && adInterfaces({"lo","virbr0"}).empty());
    assert(level2000("Forest function level: (Windows) 2000\nDomain function level: (Windows) 2000\n"));
    assert(!level2000("Domain function level: (Windows) 2003\nLowest function level of a DC: (Windows) 2000\n"));
    {
        auto w=joinArgs("ad.example.org","dc1.ad.example.org","dc2","admin","/tmp/a",false,"","",true);
        auto has=[&](const char* x){return std::find(w.begin(),w.end(),x)!=w.end();};
        assert(has("--dns-backend=SAMBA_INTERNAL") && has("--option=dns forwarder=127.0.0.1:5353") && !has("--dns-backend=BIND9_DLZ"));
        assert(joinArgs("ad.example.org","dc1.ad.example.org","dc2","admin","/tmp/a",true,"","",true).empty());
    }
    std::cout<<"Replica join planning tests passed.\n";
}
