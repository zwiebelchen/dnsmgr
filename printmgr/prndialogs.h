// prndialogs.h -- Dialoge des Druckservers
#pragma once
#include <fx.h>
#include "prncore.h"

extern bool g_haveRoot;
extern const FXString TITLE;

bool allowed(FXWindow* w);
// Befehl als root; meldet Fehler mit "what" davor
bool change(FXWindow* w, const std::vector<std::string>& args, const char* what);
std::string sambaConf();
bool addPrinter(FXWindow* w, const std::vector<prn::Printer>& all, std::string& name);
bool printerProperties(FXWindow* w, prn::Printer p, const std::vector<prn::Printer>& all, int tab);
bool printerDefaults(FXWindow* w, const std::string& printer);
bool deletePrinter(FXWindow* w, const prn::Printer& p);
bool renamePrinter(FXWindow* w, const prn::Printer& p, const std::vector<prn::Printer>& all, const std::string& name);
void testPage(FXWindow* w, const std::string& printer);
void serverProperties(FXWindow* w, const std::vector<prn::Printer>& all);
extern const char* const FORMS[][2];
extern const int FORM_COUNT;
