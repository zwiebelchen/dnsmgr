// sandlg.h -- "Eigenschaften von iSCSI-Initiator" (nach iscsicpl.dll aus Windows
// Server 2008 R2), "Eigenschaften von MPIO" und NVMe over Fabrics
#pragma once
#include <fx.h>
#include "diskcore.h"

namespace san {
bool iscsiAvailable();
void iscsiDialog(FXWindow* owner);
void mpioDialog(FXWindow* owner, disk::Runner run);
void devicesDialog(FXWindow* owner, disk::Runner run);   // alle Datenträger aus dem SAN
void nvmeDialog(FXWindow* owner, disk::Runner run);
}
