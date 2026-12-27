# perfmon -- Systemmonitor

Nachbau von `perfmon.msc` aus Windows 2000: die Systemmonitorsteuerung
(`sysmon.ocx`) und darunter "Leistungsprotokolle und Warnungen"
(`smlogcfg.dll`). Texte und Symbole stammen aus den deutschen Dateien (SP4),
die Dateien selbst liegen nicht im Repository.

## Systemmonitor

- **Diagramm** mit wandernder Zeitlinie, **Histogramm**, **Bericht**;
  Legende, Wertleiste (Vorherige, Durchschnitt, Minimum, Maximum, Dauer),
  Markierung, Fixieren, Raster, Titel, Skala, Farbe/Breite/Stil/Faktor
- **Leistungsindikatoren hinzufügen** mit Datenobjekt, Instanzen und
  Erklärung: Prozessor, System, Speicher, Auslagerungsdatei, Physikalischer
  und Logischer Datenträger, Netzwerkschnittstelle, TCP, Prozess
- **Protokolldatei** (CSV/TSV) als Quelle, mit wählbarem Zeitraum;
  auch `perfmon DATEI`
- Beim ersten Start ist die Anzeige leer wie unter 2000; ab `tools=srv03`
  stehen die drei Standardindikatoren da und der Hintergrund ist weiß. Die
  Auswahl bleibt beim Beenden erhalten (Original: nur beim Speichern der
  Konsole).

Messen darf jeder Benutzer; nach Root-Rechten fragt das Programm erst, wenn
Protokolle oder Warnungen geändert werden.

## Protokolle und Warnungen

Jede Einstellung ist eine Datei in `/etc/ice2k/perflogs/`. Ausgeführt wird
sie von `perflogd` als systemd-Instanz `ice2k-perflog@KENNUNG.service`; die
Vorlage dazu legt perfmon beim Starten an. Laufende Protokolle überstehen
einen Neustart. Endet eines nach Zeitplan, schaltet es sich selbst ab.

- **Protokolle**: Textdatei im PDH-Format (CSV/TSV), wie es auch Windows
  liest und schreibt; Ordner (Vorgabe `/var/log/PerfLogs`), Namensschema,
  Größe, Zeitplan, Befehl beim Schließen
- **Warnungen**: Eintrag im Ereignisprotokoll (Quelle `SysmonLog`),
  Protokoll starten, Programm ausführen. Programme laufen als root.

## Was fehlt

- Protokolle der Ablaufverfolgung (ETW hat unter Linux keine Entsprechung,
  `perf`/`ftrace` wären ein eigenes Thema)
- binäre Protokolle (`.blg`) und zirkuläre Dateien
- Netzwerkmeldung bei Warnungen, Einstellungen als HTML speichern/laden
- Indikatoren anderer Computer; Farben und Schriftarten der Anzeige
- "Prozessorzeit" je Prozess springt, wenn ein gleichnamiger Prozess endet
  und die Nummern (`name#1`) nachrücken -- das ist im Original genauso

## Kern und Tests

`pdcore` (Messen, Protokollformat, Einstellungen) kommt ohne Oberfläche aus:
`make test`.
