# Menüabgleich mit dem Original

Verglichen mit den Befehlstexten der deutschen Windows-2000-DLLs (SP4). Die
Snap-Ins haben keine Menü-Ressourcen; sie melden ihre Befehle der MMC einzeln
aus der Texttabelle. In Klammern steht die Nummer dort.

Was hier fehlt, steht bewusst **nicht** ausgegraut im Programm, sondern nur in
dieser Liste. Vorhandene Befehle tragen Beschriftung und Tastenbuchstaben des
Originals.

## Rahmen (`mmcndmgr.dll`, `mmc.exe`) -- `common/mmc`

Vorhanden: Spalten wählen (Dialog 1070, mit Umordnen), Große/Kleine Symbole,
Liste, Details, Anpassen (Dialog 1086), Neues Fenster, Löschen, Umbenennen,
Aktualisieren, Liste exportieren, Eigenschaften, Hilfedatei anzeigen,
Zurück/Vorwärts/Nach oben, Konsolenstruktur ein-/ausblenden.

| Fehlt | Anmerkung |
|---|---|
| Ausschneiden, Kopieren, Einfügen (13460-13462), Drag & Drop | je Snap-In umzusetzen |
| Alles auswählen (13457) | braucht Mehrfachauswahl |
| Untermenü "Alle Tasks" (13476) | die Befehle stehen direkt im Menü |
| Beschreibungsleiste, Favoriten, Taskpads | |
| Standardmenüs und Snap-In-Teile in "Ansicht anpassen" | |
| Snap-In hinzufügen/entfernen, Konsolendateien (`.msc`) | jede Konsole ist ein eigenes Programm |

"Große Symbole" zeigt vorerst die 16-Pixel-Symbole.

## Snap-Ins

| Programm | Fehlende Befehle |
|---|---|
| `dsadmin` (`dsadmin.dll`) | Konto aktivieren/deaktivieren (58, 60), Konto zurücksetzen (32), Kopieren (62), Namensauflösungen (59), Filteroptionen (49), Benutzer, Gruppen und Computer als Container (47), Verbindung mit Domäne/Domänencontroller (773, 253), Betriebsmaster (780); Löschen, Umbenennen und Verschieben einer OU im Baum |
| `dssite` (`dsadmin.dll`) | Dienstknoten anzeigen (111), Verbindung mit Domänencontroller herstellen (253), Umbenennen, Verschieben |
| `domadmin` (`domadmin.dll`) | Verbindung mit Domänencontroller herstellen |
| `dnsmgr` (`dnsmgr.dll`) | Mit Computer verbinden (1003), Server konfigurieren (1555), Alterung/Aufräumen (1534, 1535), Serverdatendateien aktualisieren (1550, 1601), Neu laden (1602), Neue Domäne (1548), Neue Delegierung (1549), Erweiterte Ansicht (1001), Filter (1002), Zone anhalten/starten (57345, 57346), Unterdomänen löschen |
| `dhcpmgr` (`dhcpsnap.dll`) | Server hinzufügen (501), Bereichsgruppierungen (502, 529, 530), Multicastbereiche (534), Bereich aktivieren/deaktivieren (513, 514), Statistik (508, 516), Abstimmen (527, 540), Vordefinierte Optionen (515), Klassen (536, 537), Autorisieren (541, 542), Reservierungsoptionen (521), Dienst starten/beenden/neu starten (543-547), Lease löschen |
| `compmgmt` (`localsec.dll`, `filemgmt.dll`) | Umbenennen von Benutzern und Gruppen, Sitzung schließen (32894), Geöffnete Datei schließen (32896), Alle Sitzungen trennen (32898), Alle geöffneten Dateien trennen (32900) |
| `services` (`filemgmt.dll`) | Anhalten/Fortsetzen (142, 143) -- kennt systemd nicht |
| `eventvwr` (`els.dll`) | Protokolldatei öffnen/speichern (326, 219), Suchen (255), Alle Einträge/Neuere/Ältere zuerst (221-224), Neue Protokollansicht (328), Verbindung mit anderem Computer (303), Protokolleigenschaften |
| `dfs` (`dfsgui.dll`) | Vorhandenen DFS-Stamm anzeigen (261), Neues Stammreplikat (301), Anzeige entfernen (302), Replikationsrichtlinie (304, 353), Status überprüfen (305, 354, 402), Öffnen (306, 355, 403), Replikat offline/online (401) |
| `certsrv` (`certmmc.dll`) | Filter (652), eigene Spalten (655); Knoten "Ausstehende" und "Fehlgeschlagene Anforderungen", Vorlagen |
| `rras` (`mprsnap.dll`, `ipsnap.dll`) | Server hinzufügen (57), Starten/Beenden/Neu starten (54, 55, 1033), Wählen bei Bedarf (1001, 1011), Schnittstelle aktivieren/deaktivieren (1008, 1009), Neuer IP-Tunnel (1030), Status und Trennen eines Clients (1019, 1020), Neue Schnittstelle/Neues Routingprotokoll (121, 122), IP-Routingtabelle und weitere Anzeigen (123, 128-132) |
| `diskmgmt` (`dmdskres.dll`) | Das "Vorgang"-Menü kennt nur die allgemeinen Befehle; Datenträgerbefehle gibt es per Rechtsklick. Anzeige oben/unten (1800, 1801), Alle Laufwerkpfade (1803) |
