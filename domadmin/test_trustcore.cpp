#include "trustcore.h"
#include <cassert>
#include <fstream>
#include <sys/stat.h>
#include <iostream>

int main() {
    using namespace ice2ktrust;
    assert(!canCreateForest(false,true,"(Windows) 2003"));
    assert(!canCreateForest(true,false,"(Windows) 2003"));
    assert(!canCreateForest(true,true,"(Windows) 2000"));
    assert(!canCreateForest(true,true,""));
    assert(canCreateForest(true,true,"(Windows) 2003"));
    // stderr first: the last line is not the error
    const std::string stale="ERROR: LocalValidation: DC[x] CONNECTION[WERR_OK] TRUST[WERR_ACCOUNT_DISABLED] VERIFY_STATUS_RETURNED\nCreating local TDO.\nValidating outgoing trust...\n";
    assert(staleChannel(stale) && explain(stale,"a.test").empty());
    assert(errorLine(stale).find("VERIFY_STATUS_RETURNED")!=std::string::npos && errorLine("ok\n").empty());
    assert(staleChannel("ERROR: REMOTE_DC[x]: netr_DsRGetForestTrustInformation() failed - ERROR(0x0000054B) - WERR_NO_SUCH_DOMAIN\n"));
    assert(errorLine("Creating\nERROR: a - ERROR(0x1) - b\nDone\n")=="ERROR: a - ERROR(0x1) - b");
    const std::string remote="ERROR: REMOTE_DC[x]: netr_DsRGetForestTrustInformation() failed - ERROR(0x00000547) - WERR_CANT_ACCESS_DOMAIN_INFO\n";
    assert(oneWayForestNotice(remote,Type::Forest,Direction::Outgoing));
    assert(!oneWayForestNotice(remote,Type::Forest,Direction::Incoming));
    assert(!oneWayForestNotice(remote,Type::Forest,Direction::Both));
    assert(!oneWayForestNotice(remote,Type::External,Direction::Outgoing));
    assert(!oneWayForestNotice(stale,Type::Forest,Direction::Outgoing));
    const std::string low="ERROR: LOCAL_DC[x]: netr_DsRGetForestTrustInformation() failed - ERROR(0x00000549) - WERR_INVALID_DOMAIN_STATE\n";
    assert(forestLevelTooLow(low) && !oneWayForestNotice(low,Type::Forest,Direction::Incoming) && !staleChannel(low) && !explain(low,"a.test").empty());
    assert(!staleChannel("ERROR: TrustedDomain a.test already exist'\n"));
    assert(explain("ERROR: TrustedDomain a.test already exist'\n","a.test").find("besteht")!=std::string::npos);
    assert(explain("ERROR: Failed to find a writeable DC for domain 'a.test': x\n","a.test").find("Weiterleitung")!=std::string::npos);
    assert(explain("ERROR: REMOTE_DC[x]: failed to connect lsa server - ERROR(0xC000006D) - y","a.test").find("Kennwort")!=std::string::npos);
    assert(!ice2kad::validDnsDomain("-bad.example"));
    assert(!ice2kad::validDnsDomain("foo.example."));
    assert(!ice2kad::validDnsDomain("foo..example"));
    assert(!ice2kad::validAccount("admin%password"));
    assert(!ice2kad::validSecret(" leading"));
    assert(!ice2kad::validSecret("bad\npassword"));
    std::string path;
    {
        ice2kad::AuthFile auth("test%pass=word");
        assert(auth);
        path=auth.path();
        struct stat st{};
        assert(stat(path.c_str(),&st)==0 && (st.st_mode & 0777)==0600);
        std::ifstream f(path);
        std::string line;
        std::getline(f,line);
        assert(line=="password = test%pass=word");
        assert(createArgs("partner.example",Type::Forest,Direction::Both,"admin",path) ==
            (std::vector<std::string>{"timeout","180","samba-tool","domain","trust","create","partner.example",
              "--type=forest","--direction=both","--create-location=both","-U","admin@partner.example","-A",path}));
        assert(createArgs("partner.example",Type::External,Direction::Incoming,"PARTNER\\admin",path)[8]=="--direction=incoming");
        assert(createArgs("partner.example",Type::External,Direction::Outgoing,"admin",path)[7]=="--type=external");
        assert(createArgs("--bad",Type::Forest,Direction::Both,"admin",path).empty());
    }
    assert(access(path.c_str(),F_OK)!=0);
    std::cout << "Trust planning and credential-file tests passed.\n";
}
