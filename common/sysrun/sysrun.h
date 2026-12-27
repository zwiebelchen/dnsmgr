// sysrun.h -- Befehle ausführen, als Benutzer oder über i2ksudo als root.
// Bewusst außerhalb der FOX-Klassen, dort verdeckt FXTopWindow::close() die
// Systemfunktion.
#pragma once

#include <string>
#include <vector>

namespace sysrun {

typedef std::vector<std::string> Args;

int run(Args args, std::string& out, bool root);
inline int run(const Args& args, bool root) { std::string o; return run(args, o, root); }
void detach(const Args& args);                      // starten und vergessen
bool readFile(const std::string& path, std::string& out);
std::string quote(const std::string& s);            // für die Shell

} // namespace sysrun
