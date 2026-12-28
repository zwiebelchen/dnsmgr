#include "trustcore.h"
#include <cassert>
#include <fstream>
#include <sys/stat.h>
#include <iostream>

int main() {
    using namespace ice2ktrust;
    assert(!canCreateForest(false,true));
    assert(!canCreateForest(true,false));
    assert(canCreateForest(true,true));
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
