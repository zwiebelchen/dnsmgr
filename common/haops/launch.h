// launch.h -- SMB-Einstellungen (Computerverwaltung) und Speicherreplikat
// (Datenträgerverwaltung). Eigene Fenster im Aufbau der MMC 3.0; die Arbeit
// machen smb_worker.py und drbd_worker.py aus dem Paket ice2k-cli, auch auf
// einem anderen Computer (../remote).
#pragma once
#include <string>
#include <fx.h>
namespace haops {
enum class Dialog { SMB, Replica };
bool available(Dialog d);                 // Worker auf dem verwalteten Computer installiert?
bool open(FXApp* app, Dialog d, const std::string& share = "");
// Aufruf mit "--smb-settings" oder "--storage-replica" (Server-Manager): nur
// dieses Fenster. Liefert -1, wenn das Programm normal starten soll.
int direct(int argc, char** argv, Dialog d, const char* flag);
}
