// servermgr.h -- was sich die Teile des Server-Managers teilen
#pragma once

#include "../common/mmc3/worker.h"

namespace json = boost::json;

extern const worker::Where W_READ;        // worker.py ohne Root-Rechte
// Startet ein Verwaltungsprogramm für denselben Computer
void launch(FXWindow* owner, const std::string& program, std::vector<std::string> args = {});
// "IP-Adressverwaltung" (ipam.cpp)
void ipamWindow(FXWindow* owner);
