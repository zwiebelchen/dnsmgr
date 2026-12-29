// Fixed local assistant launcher from existing FOX consoles. Never execute a
// local command on behalf of a remotely selected computer.
#pragma once
#include <unistd.h>
#include <sys/wait.h>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "../remote/remote.h"
namespace haops {
enum class Dialog { SMB, Replica };
inline const char* script(Dialog d) {
    return d == Dialog::SMB ? "/usr/lib/ice2k/haops/smb_dialog.py" : "/usr/lib/ice2k/haops/drbd_dialog.py";
}
inline bool available(Dialog d) { return !remote::active() && access(script(d), R_OK)==0; }
inline void execDialog(Dialog d,const std::string& share="",const std::string& lang="") {
    std::vector<std::string> args={"python3","-I",script(d)};
    if(d==Dialog::SMB && !share.empty()){args.push_back("--share");args.push_back(share);}
    if(lang=="de" || lang=="en"){args.push_back("--lang");args.push_back(lang);}
    std::vector<char*> argv;
    for(auto& a:args)argv.push_back(a.data());
    argv.push_back(nullptr);
    if(available(d))::execv("/usr/bin/python3",argv.data());
}
inline bool open(Dialog d,const std::string& share="") {
    if(!available(d))return false;
    pid_t pid=fork();
    if(pid==0){
        setsid();
        pid_t child=fork();
        if(child==0){execDialog(d,share);_exit(127);}
        _exit(child<0?1:0);
    }
    if(pid<0)return false;
    int status=0;pid_t result;
    do {result=waitpid(pid,&status,0);} while(result<0 && errno==EINTR);
    return result==pid && WIFEXITED(status) && WEXITSTATUS(status)==0;
}
// Server Manager can open the same assistant directly using the existing
// program's entry point. Returns -1 if normal console startup should proceed.
inline int direct(int argc,char** argv,Dialog d,const char* flag) {
    if(argc<2 || std::strcmp(argv[1],flag)!=0)return -1;
    std::string lang;
    if(argc==4 && std::strcmp(argv[2],"--lang")==0 && (std::strcmp(argv[3],"de")==0 || std::strcmp(argv[3],"en")==0))lang=argv[3];
    else if(argc!=2)return 2;
    if(!available(d)){std::fprintf(stderr,"Local assistant unavailable. Select local computer and install ice2k-cli.\n");return 1;}
    execDialog(d,"",lang);return 1;
}
}
