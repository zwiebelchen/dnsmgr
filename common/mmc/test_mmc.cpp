// Prüfungen für common/mmc. Ohne X-Server laufen nur die Vergleiche.
//   g++ -std=c++17 `fox-config --cflags` test_mmc.cpp mmc.cpp mmcicons.cpp ../ui/msgicons.cpp `fox-config --libs` -o /tmp/test_mmc
#include "mmc.h"
#include "sortkey.h"
#include <cstdio>
#include <cstdlib>

static int failed = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("FEHLER Zeile %d: %s\n", __LINE__, #c); } } while (0)

int main(int argc, char** argv) {
	using mmc::compareText;
	CHECK(compareText("9", "10") < 0);
	CHECK(compareText("192.168.1.9", "192.168.1.10") < 0);
	CHECK(compareText("10.0.0.1", "9.255.255.255") > 0);
	CHECK(compareText("31.12.2025", "01.02.2026") < 0);
	CHECK(compareText("01.02.2026 10:00", "01.02.2026 09:59") > 0);
	CHECK(compareText("Anna", "anna") == 0);
	CHECK(compareText("Ärger", "Azur") < 0);
	CHECK(compareText("Zebra", "Übung") > 0);
	CHECK(compareText("", "a") < 0);
	CHECK(compareText("Host 007", "host 7") == 0);
	if (!getenv("DISPLAY")) { printf("%d Prüfungen, %d Fehler (ohne X)\n", checks, failed); return failed != 0; }

	FXApp app("test", "ice2k");
	app.init(argc, argv);
	FXMainWindow* w = new FXMainWindow(&app, "test", NULL, NULL, DECOR_ALL, 0,0, 400,300);
	mmc::List* l = new mmc::List(w, NULL, 0, LAYOUT_FILL_X | LAYOUT_FILL_Y);
	auto headers = [&]() {
		while (l->getNumHeaders()) l->removeHeader(0);
		l->appendHeader("Name", NULL, 100);
		l->appendHeader("Adresse", NULL, 100);
		l->appendHeader("Notiz", NULL, 100);
	};
	auto fill = [&]() {
		l->clearItems();
		l->appendItem("cäsar\t10.0.0.10\tx");
		l->appendItem("Anton\t10.0.0.9\ty");
		l->appendItem("berta\t9.0.0.1\tx");
	};
	headers(); fill();
	app.create();
	w->show();
	l->layout();
	CHECK(l->currentRow() == -1);              // FOX' Vormarkierung zählt nicht
	l->selectRow(1);
	CHECK(l->currentRow() == 1);
	l->sortBy(1);
	CHECK(l->currentRow() == 1);               // derselbe Datensatz bleibt markiert
	CHECK(l->rowText(1) == "Anton\t10.0.0.9\ty");
	CHECK(l->exportText(false) == "Name\tAdresse\tNotiz\r\nberta\t9.0.0.1\tx\r\nAnton\t10.0.0.9\ty\r\ncäsar\t10.0.0.10\tx\r\n");
	l->sortBy(1);
	CHECK(l->sortDescending());
	CHECK(l->exportText(false).find("Notiz\r\ncäsar") != std::string::npos);
	CHECK(l->currentRow() == 1);
	// Gleichstand: Reihenfolge des Programms, auch absteigend
	l->sortBy(2);
	CHECK(l->exportText(false).find("Notiz\r\ncäsar\t10.0.0.10\tx\r\nberta") != std::string::npos);
	// Neu laden samt neuer Köpfe: Sortierung und Spaltenwahl bleiben
	l->sortBy(0);
	l->setShownColumns({ 0, 2 });
	headers(); fill(); l->layout();
	CHECK(l->sortColumn() == 0);
	CHECK(!l->columnShown(1));
	CHECK(l->currentRow() == -1);
	CHECK(l->exportText(true) == "\"Name\",\"Notiz\"\r\n\"Anton\",\"y\"\r\n\"berta\",\"x\"\r\n\"cäsar\",\"x\"\r\n");
	l->selectRow(2);
	CHECK(l->rowText(l->currentRow()) == "berta\t9.0.0.1\tx");
	l->resetColumns();
	CHECK(l->columnShown(1));
	// Umordnen: Export, Sortieren und Neuladen folgen der Spalte, nicht der Position
	l->setShownColumns({ 2, 0 });
	CHECK(l->exportText(false).compare(0, 12, "Notiz\tName\r\n") == 0);
	l->handle(l->getHeader(), FXSEL(SEL_COMMAND, FXIconList::ID_HEADER_CHANGE), (void*)(FXival)0);
	CHECK(l->sortColumn() == 2);
	headers(); fill(); l->layout();
	CHECK(l->shownColumns() == std::vector<int>({ 2, 0 }));
	CHECK(l->exportText(false).compare(0, 12, "Notiz\tName\r\n") == 0);
	CHECK(l->rowText(1) == "Anton\t10.0.0.9\ty");
	l->resetColumns();
	CHECK(l->shownColumns() == std::vector<int>({ 0, 1, 2 }));
	// Andere Spalten: eigene Einstellungen
	while (l->getNumHeaders()) l->removeHeader(0);
	l->appendHeader("Option", NULL, 100);
	fill(); l->layout();
	CHECK(l->sortColumn() == -1);
	printf("%d Prüfungen, %d Fehler\n", checks, failed);
	return failed != 0;
}
