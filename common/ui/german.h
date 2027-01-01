// german.h -- deutsche Texte für die eingebauten Dialoge von FOX
// (Datei öffnen/speichern, Ordner wählen, Suchen und Ersetzen).
//
//     FXApp app("Name", "Ice2KProj");
//     ice2kui::Session ice2kSession(app);
#ifndef ICE2K_UI_GERMAN_H
#define ICE2K_UI_GERMAN_H

#include <fx.h>
#include <FXTranslator.h>
#include <cstring>
#include "focus.h"

namespace ice2kui {

class German : public FXTranslator {
public:
	German(FXApp* a) : FXTranslator(a) {}
	virtual const FXchar* tr(const FXchar*, const FXchar* message, const FXchar* = NULL) const {
		static const char* const T[][2] = {
			{ "&OK", "&OK" }, { "&Cancel", "Abbrechen" }, { "&Accept", "OK" }, { "&Close", "&Schließen" },
			{ "&Yes", "&Ja" }, { "&No", "&Nein" }, { "&Quit", "&Beenden" }, { "&Save", "&Speichern" }, { "&Skip", "Ü&berspringen" },
			{ "Skip &All", "&Alle überspringen" }, { "Yes to &All", "Ja, &alle" }, { "No &to All", "Nein, a&lle" },
			{ "&File Name:", "Datei&name:" }, { "File F&ilter:", "Datei&typ:" }, { "Read Only", "Schreibgeschützt öffnen" },
			{ "Directory:", "Suchen in:" }, { "&Directory:", "&Ordner:" },
			{ "Name", "Name" }, { "Type", "Typ" }, { "Size", "Größe" }, { "Modified Date", "Geändert am" }, { "User", "Besitzer" },
			{ "Group", "Gruppe" }, { "Attributes", "Rechte" }, { "Link", "Verknüpfung" }, { "File Folder", "Ordner" },
			{ "&Set bookmark\t\tBookmark current directory.", "&Lesezeichen setzen\t\tMerkt sich den angezeigten Ordner." },
			{ "&Clear bookmarks\t\tClear bookmarks.", "Lesezeichen lö&schen\t\tLöscht alle Lesezeichen." },
			{ "\tGo up one directory\tMove up to higher directory.", "\tÜbergeordneter Ordner\tÖffnet den übergeordneten Ordner." },
			{ "\tGo to home directory\tBack to home directory.", "\tPersönlicher Ordner\tÖffnet Ihren persönlichen Ordner." },
			{ "\tGo to work directory\tBack to working directory.", "\tArbeitsordner\tÖffnet den Ordner, aus dem das Programm gestartet wurde." },
			{ "\tBookmarks\tVisit bookmarked directories.", "\tLesezeichen\tZeigt gemerkte Ordner." },
			{ "\tCreate new directory\tCreate new directory.", "\tNeuer Ordner\tLegt einen neuen Ordner an." },
			{ "\tShow list\tDisplay directory with small icons.", "\tListe\tKleine Symbole." },
			{ "\tShow icons\tDisplay directory with big icons.", "\tSymbole\tGroße Symbole." },
			{ "\tShow details\tDisplay detailed directory listing.", "\tDetails\tMit Größe, Datum und Rechten." },
			{ "\tHide Hidden Files\tHide hidden files and directories.", "\tVersteckte Dateien ausblenden" },
			{ "\tShow hidden files\tShow hidden files and directories.", "\tVersteckte Dateien anzeigen" },
			{ "Up one level", "Übergeordneter Ordner" }, { "Home directory", "Persönlicher Ordner" }, { "Work directory", "Arbeitsordner" },
			{ "Select all", "Alles markieren" }, { "Sort by", "Sortieren nach" }, { "Sorting", "Sortierung" }, { "Time", "Datum" },
			{ "Reverse", "Umgekehrt" }, { "Ignore case", "Groß-/Kleinschreibung ignorieren" }, { "View", "Ansicht" },
			{ "Small icons", "Kleine Symbole" }, { "Big icons", "Große Symbole" }, { "Details", "Details" }, { "Rows", "Zeilen" }, { "Columns", "Spalten" },
			{ "Preview images", "Bilder anzeigen" }, { "Normal images", "Bilder klein" }, { "Medium images", "Bilder mittel" }, { "Giant images", "Bilder groß" },
			{ "Hidden files", "Versteckte Dateien" }, { "Bookmarks", "Lesezeichen" }, { "Set bookmark", "Lesezeichen setzen" }, { "Clear bookmarks", "Lesezeichen löschen" },
			{ "New directory...", "Neuer Ordner..." }, { "Copy...", "Kopieren..." }, { "Move...", "Verschieben..." }, { "Link...", "Verknüpfen..." }, { "Delete...", "Löschen..." },
			{ "Create New Directory", "Neuer Ordner" }, { "Create new directory in: ", "Neuen Ordner anlegen in: " }, { "DirectoryName", "Neuer Ordner" },
			{ "Already Exists", "Schon vorhanden" }, { "File or directory %s already exists.\n", "%s gibt es schon.\n" },
			{ "Cannot Create", "Anlegen nicht möglich" }, { "Cannot create directory %s.\n", "Der Ordner %s lässt sich nicht anlegen.\n" }, { "Cannot create directory %s.", "Der Ordner %s lässt sich nicht anlegen." },
			{ "Copy File", "Datei kopieren" }, { "Move File", "Datei verschieben" }, { "Link File", "Datei verknüpfen" }, { "Deleting file", "Datei löschen" }, { "Deleting files", "Dateien löschen" },
			{ "Copy file from location:\n\n", "Datei kopieren von:\n\n" }, { "Move file from location:\n\n", "Datei verschieben von:\n\n" }, { "Link file from location:\n\n", "Datei verknüpfen von:\n\n" }, { "\n\nto location:", "\n\nnach:" },
			{ "Error Copying File", "Kopieren fehlgeschlagen" }, { "Error Moving File", "Verschieben fehlgeschlagen" }, { "Error Linking File", "Verknüpfen fehlgeschlagen" }, { "Error Deleting File", "Löschen fehlgeschlagen" },
			{ "File Dialog", "Datei" }, { "Directory Dialog", "Ordner" },
			{ "&Search", "&Suchen" }, { "&Replace", "&Ersetzen" }, { "Re&place All", "A&lle ersetzen" }, { "S&earch for:", "S&uchen nach:" }, { "Replace &with:", "Ersetzen &durch:" },
			{ "Ex&act", "&Genau" }, { "&Ignore Case", "&Groß/klein egal" }, { "E&xpression", "&Regulärer Ausdruck" }, { "&Backward", "&Rückwärts" },
		};
		for (auto& t : T) if (!strcmp(t[0], message)) return t[1];
		return message;
	}
};

// Gehört in jedes Programm, direkt hinter die FXApp. Endet main, läuft der
// Destruktor vor dem der FXApp: FOX löscht dort zuerst das Hauptfenster und
// dann die Menüs. Ein Menübefehl mit Tastenkürzel meldet sich dabei aber noch
// beim Hauptfenster ab, und das Programm stürzte beim Schließen ab.
class Session {
	FXApp& app;
	struct Key : public FXMenuCommand { static void forget(FXMenuCommand* c) { c->*(&Key::acckey) = 0; } };
	static void forget(FXWindow* w) {
		if (FXMenuCommand* c = dynamic_cast<FXMenuCommand*>(w)) Key::forget(c);
		for (FXWindow* c = w->getFirst(); c; c = c->getNext()) forget(c);
	}
public:
	// FOX erwartet den zweiten Klick nach 400 ms, Windows lässt 500 ms Zeit. Wer
	// "clickspeed" selbst eingestellt hat, behält es (nach FXApp::init() gelesen).
	Session(FXApp& a) : app(a) {
		app.setTranslator(new German(&app));
		app.setClickSpeed(500);
		app.reg().deleteEntry("SETTINGS", "clickspeed");
	}
	~Session() { forget(app.getRootWindow()); }
};

} // namespace ice2kui
#endif
