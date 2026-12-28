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
| Untermenü "Alle Tasks" (13476) | nur im DHCP-Manager; sonst stehen die Befehle direkt im Menü |
| Beschreibungsleiste, Favoriten, Taskpads | |
| Standardmenüs und Snap-In-Teile in "Ansicht anpassen" | |
| Snap-In hinzufügen/entfernen, Konsolendateien (`.msc`) | jede Konsole ist ein eigenes Programm |

"Große Symbole" zeigt vorerst die 16-Pixel-Symbole.

## Snap-Ins

| Programm | Fehlende Befehle |
|---|---|
| `dsadmin` (`dsadmin.dll`) | Namensauflösungen (59), Benutzer, Gruppen und Computer als Container (47), Verbindung mit Domäne/Domänencontroller (773, 253) |
| `dssite` (`dsadmin.dll`) | Dienstknoten anzeigen (111), Verbindung mit Domänencontroller herstellen (253), Umbenennen, Verschieben |
| `domadmin` (`domadmin.dll`) | Verbindung mit Domänencontroller herstellen |
| `dnsmgr` (`dnsmgr.dll`) | Mit Computer verbinden (1003), Server konfigurieren (1555), Erweiterte Ansicht (1001); Zone anhalten/starten (57345, 57346) kennt BIND nicht. Alterung gibt es nur für AD-Zonen; `_msdcs` nimmt Samba davon aus |
| `dhcpmgr` (`dhcpsnap.dll`) | Server hinzufügen (501), Bereichsgruppierungen (502, 529, 530), Multicastbereiche (534), Abstimmen (527, 540), Vordefinierte Optionen (515), Klassen (536, 537); Autorisieren (541, 542) kennt Kea nicht |
| `compmgmt` (`localsec.dll`, `filemgmt.dll`) | -- ("Geöffnete Datei schließen" trennt die ganze Freigabeverbindung des Benutzers, eine einzelne Datei kann Samba nicht schließen) |
| `tsadmin` (`tsadmin.exe`) | Verbinden (32772), Remoteüberwachung (32775), alles für mehrere Server und Domänen (32818-32831), Register "Lizenzen" |
| `perfmon` (`sysmon.ocx`, `smlogcfg.dll`) | Protokolle der Ablaufverfolgung (565, 721), Einstellungen als HTML speichern und laden (562, 566, 570, 576), binäre Protokolle (508, 509), Netzwerkmeldung bei Warnungen (704), Farben und Schriftarten der Steuerung, Leistungsindikatoren anderer Computer |
| `inetmgr` (`inetmgr.dll`) | Verbinden (3100), Trennen (3115), Anhalten (3105), Berechtigungs-Assistent (3116), Computereigenschaften (3014), Taskpadansicht (3114) |
| `hvmgr` | Original lag nicht vor (`C:\Program Files\Hyper-V`, erst ab 2008); noch kein Abgleich |
| `fsrm` | Original lag nicht vor (`fsrm.msc`, Server 2003 R2); noch kein Abgleich |
| `ntbackup` | Original lag nicht vor (`ntbackup.exe`); noch kein Abgleich. Bekannt: Sicherungsarten, Medienpool, "Katalog", Auswahl speichern und laden (`.bks`) |
| `ias` | Original lag nicht vor (`iassnap.dll`, `rasuser.dll`); noch kein Abgleich |
| `printmgr` | Original lag nicht vor (`printui.dll`, `pmcsnap.dll`); noch kein Abgleich. Bekannt: "Drucker offline verwenden", "Verknüpfung erstellen", eigene Filter |
| `services` (`filemgmt.dll`) | Anhalten/Fortsetzen (142, 143) -- kennt systemd nicht |
| `eventvwr` (`els.dll`) | Protokolldatei öffnen (326), Neue Protokollansicht (328), Protokolleigenschaften; gespeichert wird als Text oder CSV, nicht als EVT |
| `dfs` (`dfsgui.dll`) | Vorhandenen DFS-Stamm anzeigen (261), Anzeige entfernen (302), Status überprüfen (305, 354, 402), Öffnen (306, 355, 403), Replikat offline/online (401) nur in Domänenstämmen |
| `certsrv` (`certmmc.dll`) | Filter (652), eigene Spalten (655); Knoten "Ausstehende" und "Fehlgeschlagene Anforderungen", Vorlagen |
| `rras` (`mprsnap.dll`, `ipsnap.dll`) | Server hinzufügen (57), Starten/Beenden/Neu starten (54, 55, 1033), Wählen bei Bedarf (1001, 1011), Schnittstelle aktivieren/deaktivieren (1008, 1009), Neuer IP-Tunnel (1030), Status und Trennen eines Clients (1019, 1020), Neue Schnittstelle/Neues Routingprotokoll (121, 122), IP-Routingtabelle und weitere Anzeigen (123, 128-132) |
| `diskmgmt` (`dmdskres.dll`) | Das "Vorgang"-Menü kennt nur die allgemeinen Befehle; Datenträgerbefehle gibt es per Rechtsklick. Anzeige oben/unten (1800, 1801), Alle Laufwerkpfade (1803) |
