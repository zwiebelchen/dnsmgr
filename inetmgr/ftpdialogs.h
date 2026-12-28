// ftpdialogs.h -- Assistenten und Eigenschaften der FTP-Sites
#pragma once
#include <fx.h>
#include <functional>
#include "ftpcore.h"
#include "iiscore.h"

struct FtpChange { ftp::Site site; std::string cert, key; };   // cert leer = unverändert
typedef std::function<bool(FXWindow*, FtpChange&)> FtpSave;

void ftpSiteWizard(FXWindow* owner, FtpSave create);
void ftpVdirWizard(FXWindow* owner, std::function<bool(FXWindow*, const ftp::Vdir&)> create);
void ftpProperties(FXWindow* owner, const ftp::Site& site, bool haveCert, FtpSave save);
bool ftpVdirProperties(FXWindow* owner, ftp::Vdir& v);
void ftpUserFolder(FXWindow* owner, const ftp::Site& site);   // Ordner für die Benutzerisolierung

// aus inetmgr.cpp
bool ipDialog(FXWindow* owner, iis::Dir& d);
iis::Strings localAddresses();
