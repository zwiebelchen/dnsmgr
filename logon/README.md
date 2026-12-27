# ice2k-logon -- Windows-2000-Anmeldung als LightDM-Greeter

Nachbau der Windows-2000-Anmeldung (`msgina.dll`) für
[ice2k](https://github.com/comdlg32/ice2k): "Willkommen bei Windows"
mit Strg+Alt+Entf, das Dialogfeld "Windows-Anmeldung" mit
"Optionen <<"/">>" und "Anmelden an:", dazu "Windows herunterfahren".
Gebaut mit FOX wie die übrigen Programme im Repo. Backend: **LightDM**
über `liblightdm-gobject` (PAM-Anmeldung, Sitzungsstart,
Herunterfahren).

![Willkommen](../docs/logon/screenshots/willkommen.png)
![Anmeldung](../docs/logon/screenshots/anmeldung.png)

![Anmeldung mit Optionen](../docs/logon/screenshots/anmeldung-optionen.png)
![Herunterfahren](../docs/logon/screenshots/herunterfahren.png)

Banner, Farbband und Animation stammen aus der `msgina.dll` (siehe
unten); ohne sie zeigt der Greeter einen eigenen Platzhalter.

## Umfang

- **Willkommen bei Windows**: wartet auf Strg+Alt+Entf (abschaltbar);
  "Hilfe" öffnet "Hilfe bei der Anmeldung" samt Tastatur-Animation.
- **Windows-Anmeldung**: Benutzername, Kennwort, "Optionen >>" klappt
  "Anmelden an:", "Über das DFÜ-Netzwerk anmelden" (nur zur Optik,
  immer deaktiviert), die Sprachkennung ("DE", aus LightDMs
  Tastaturbelegung) und "Herunterfahren..." auf. Abbrechen führt
  zurück zu "Willkommen". Zugriffstasten (Alt+B, Alt+K, Alt+A, Alt+O,
  Alt+U), Eingabe = OK, Esc = Abbrechen.
- **Anmelden an**:
  - Mitgliedsserver/Arbeitsstation (`security = ads` oder `domain` in
    `smb.conf`): "RECHNER (dieser Computer)" und die Domäne.
  - Domänencontroller (`server role = active directory domain
    controller`): ebenfalls Rechner und Domäne. Windows 2000 hat auf
    einem DC keine lokalen Konten, Linux schon (z.B. der Benutzer aus
    der Debian-Installation, der ice2k installiert hat). Mit
    `local-logon-on-dc=false` steht wie im Original nur die Domäne da.
  - ohne Domäne (Arbeitsgruppe): nur der Rechner, das Feld ist dann
    ausgegraut. Mit Domäne bleibt es bedienbar, auch wenn auf einem DC
    nur ein Eintrag darin steht.
  - weitere Domänen (z.B. vertraute) über `domains=` in der Konfiguration.

  Bei gewählter Domäne geht der Name als `DOMÄNE\benutzer` an PAM
  (winbind); `benutzer@realm` oder ein selbst eingegebenes `DOM\name`
  bleiben unverändert.
- **Fehlgeschlagene Anmeldung**: "Anmeldemeldung" mit dem Text des
  Originals; Meldungen von PAM (z.B. "Kennwort abgelaufen") werden
  angehängt. Fragt PAM nach dem Kennwort noch etwas (neues Kennwort),
  erscheint dafür ein eigenes Dialogfeld.
- **Windows herunterfahren**: Herunterfahren, Neu starten, dazu Standby
  und Ruhezustand, sofern LightDM sie anbietet, jeweils mit der
  Beschreibung darunter.
- Letzter Benutzername, gewählte Domäne und ob die Optionen aufgeklappt
  waren, bleiben bis zur nächsten Anmeldung erhalten (im Cache-Ordner
  des LightDM-Benutzers).
- Die Dialogfelder lassen sich an der Titelleiste verschieben.

## Windows Server 2003

Mit `windows=srv03` zeigt der Greeter die Anmeldung von Windows Server
2003 -- systemweit in `/etc/ice2k/edition` oder nur für den Greeter in
`ice2k-logon.conf` (geht vor). Ohne beides bleibt es bei Windows 2000.

![Willkommen (2003)](../docs/logon/screenshots/srv03-willkommen.png)
![Anmeldung (2003)](../docs/logon/screenshots/srv03-anmeldung.png)
![Anmeldung mit Optionen (2003)](../docs/logon/screenshots/srv03-anmeldung-optionen.png)

Unterschiede zu 2000: Hintergrund `#666F74`, Text zu Strg+Alt+Entf,
Maße der Dialogfelder (aus Bildschirmfotos eines deutschen 2003 R2
ausgemessen), kein "Auf NT-Technologie basierend", keine
DFÜ-Zeile, "Anmelden an:" nur mit Domäne; mit `allow-shutdown=false`
ist "Herunterfahren..." grau statt versteckt.

Offen: Banner, Farbband und Tastatursymbol aus der `msgina.dll` von
2003. Bis dahin erscheint ein eigener Platzhalter; einzelne Bilder gehen
über `banner=`, `banner-short=` und `band=`. "Anmelden an:" (Domäne) und
"Windows herunterfahren" sind noch nicht mit dem Original verglichen.

## Aufbau

LightDM startet den Greeter auf einem eigenen X-Server **ohne
Fenstermanager**. Das Programm besteht deshalb aus einem randlosen
Vollbildfenster in der Hintergrundfarbe; die Dialogfelder sind
Kindfenster darin und zeichnen Rahmen und Titelleiste (Farbverlauf,
Schließen-Knopf) selbst. Modale Unterdialoge ("Herunterfahren",
Meldungen) laufen ohne verschachtelte Ereignisschleife: Tastatur und
Fokus gehören immer dem obersten; Mausereignisse für die Dialogfelder
darunter filtert das Programm heraus, bevor FOX sie verteilt (kein
Verschieben, kein Markieren, stattdessen ein Signalton). Wie unter
Windows ist nur die Titelleiste des obersten Dialogfelds blau, die
darunter sind grau. Die GLib-Ereignisse von liblightdm werden per
FOX-Timer abgearbeitet.

Farben (klassisches Windows-Standard-Schema) und Schrift setzt das
Programm selbst, weil der LightDM-Benutzer keine ice2k-Einstellungen
hat. Vorgabe ist Tahoma 8 pt; unter Debian liefert `fonts-wine` eine
passende Tahoma, die fontconfig allerdings erst findet, wenn sie
verlinkt ist:

```sh
sudo apt install fonts-wine
sudo mkdir -p /usr/local/share/fonts/wine
sudo ln -s /usr/share/wine/fonts/tahoma*.ttf /usr/local/share/fonts/wine/
sudo fc-cache -f
```

Mauszeiger: der Greeter setzt das Zeigerthema von ice2k
(`standard-with-shadow`, der weiße Windows-Pfeil samt Sanduhr).
ice2k selbst legt es nur in `~/.icons` des installierenden Benutzers
ab; `sudo make install` kopiert es aus `~/ice2k/.icons` nach
`/usr/share/icons`, damit auch der LightDM-Benutzer es findet. Liegt
der ice2k-Quellbaum woanders:
`sudo make install-cursors ICE2K=/pfad/zu/ice2k`. Auch der Hintergrund
des X-Servers bekommt den Pfeil statt des "X".

Strg+Alt+Entf ist hier eine Nachbildung, keine echte "Secure Attention
Sequence" wie unter Windows: der Greeter fängt die Tastenkombination
auf seinem eigenen X-Server ab. Auf der Textkonsole löst sie weiterhin
systemds `ctrl-alt-del.target` aus (Neustart), solange das nicht
maskiert ist.

## Bauen und einrichten

Voraussetzung: ice2k ist mit seinem `installer.sh` installiert, der
Quellbaum liegt unter `~/ice2k` (sonst überall `ICE2K=/pfad/zu/ice2k`
anhängen).

```sh
cd logon
sudo make deps        # lightdm, polkitd, liblightdm-gobject-dev, pkgconf
make
sudo make install
sudo make enable
sudo reboot
```

`make install` richtet ein:
- den Greeter (`/usr/local/sbin/ice2k-logon`, Eintrag in
  `/usr/share/xgreeters`, `/etc/lightdm/ice2k-logon.conf`, falls noch
  nicht vorhanden),
- die Sitzung **ice2k** (`/usr/local/bin/ice2k-session`,
  `/usr/share/xsessions/ice2k.desktop`). Sie startet `~/.Xsession`; fehlen
  einem Konto die ice2k-Dateien, ergänzt sie sie aus `/etc/skel`,
- die **ice2k-Vorlage in `/etc/skel`**: dieselben Dateien, die
  `installer.sh` ins eigene Home kopiert (`.icewm`, `.Xsession`,
  `.foxrc`, Themen, Symbole ...). Jedes neue Home -- weiterer lokaler
  Benutzer oder Domänenkonto -- bekommt damit ice2k,
- **pam_mkhomedir**: das Home eines Domänenkontos entsteht bei der
  ersten Anmeldung,
- die Windows-Mauszeiger in `/usr/share/icons`.

`make enable` trägt Greeter und Sitzung in
`/etc/lightdm/lightdm.conf.d/50-ice2k-logon.conf` ein, aktiviert
LightDM, stellt auf `graphical.target` um und maskiert
`ctrl-alt-del.target` (sonst startet Strg+Alt+Entf auf der Textkonsole
neu). `make disable` nimmt Eintrag und Maskierung zurück.

Ausprobieren ohne LightDM, z.B. in Xephyr:
`Xephyr :1 -screen 1024x768 & DISPLAY=:1 ./ice2k-logon --demo` (Kennwort
`ice2k`; der Benutzer `ablauf` bekommt nach dem Kennwort die Abfrage
eines neuen Kennworts).

Damit sich Domänenkonten anmelden können, richtet `dcpromo` beim
Heraufstufen winbind in `nsswitch.conf` und PAM ein und setzt
`template shell = /bin/bash` und `template homedir = /home/%D/%U`.

## Konfiguration

`/etc/lightdm/ice2k-logon.conf`, Abschnitt `[greeter]` -- die
mitgelieferte [`ice2k-logon.conf`](ice2k-logon.conf) beschreibt alle
Einstellungen. Die wichtigsten:

| Schlüssel | Vorgabe | Bedeutung |
|---|---|---|
| `windows` | `/etc/ice2k/edition`, sonst `2k` | Aussehen: `2k` oder `srv03` (spätere Versionen zeigen vorerst 2003) |
| `require-ctrl-alt-del` | `true` | "Willkommen" mit Strg+Alt+Entf vorschalten |
| `allow-shutdown` | `true` | "Herunterfahren..." im Anmeldedialog (Windows 2000 Server: aus) |
| `remember-last-user` | `true` | letzten Benutzer und Domäne vorbelegen |
| `local-logon-on-dc` | `true` | auf einem DC auch "dieser Computer" anbieten |
| `computer-name` | Hostname | Name in "… (dieser Computer)", ungekürzt |
| `domains` | -- | weitere Domänen für "Anmelden an:" |
| `edition` | `Server` | Ausgabe der Banner aus `msgina.dll` bzw. Zeile im Platzhalter |
| `banner`, `banner-short`, `band` | -- | einzelne Bilder statt der Auswahl über `edition` |
| `font` | `Tahoma,80` | Schrift (FOX-Format) |
| `cursor-theme` | `standard-with-shadow` | Mauszeiger-Thema aus `/usr/share/icons` |
| `session` | LightDM-Vorgabe | zu startende Sitzung |

## Original-Banner aus msgina.dll

Banner, Farbband und die Tastatur-Animation aus "Hilfe bei der
Anmeldung" stammen aus der `msgina.dll` eines deutschen Windows 2000
SP4 und liegen -- wie die Grafiken in ice2k selbst -- ausgelesen unter
[`res/msgina/`](res/msgina/) im Repository (die DLL selbst nicht).
`make install` kopiert sie nach `/usr/share/ice2k-logon/msgina/`:
- alle Bitmaps als PNG (`msgina_<Nummer>.png`) -- FOX 1.6 kann
  RLE-komprimierte BMPs nicht sicher lesen,
- die Animation (AVI 2413, Microsoft-RLE8) als Filmstreifen
  `msgina_avi_2413.png` samt `.ini`.

Aus einer anderen `msgina.dll` (z.B. einer anderen Sprache) lassen sie
sich neu auslesen; das braucht `icoutils`, `imagemagick` und `python3`
(alle aus `sudo make deps`), die Animation entpackt `avi2strip.py` ohne
ffmpeg:

```sh
sudo make install-msgina MSGINA=/pfad/zu/msgina.dll
```

Die `msgina.dll` enthält die Banner aller Ausgaben; der Greeter wählt
sie über `edition=` in `/etc/lightdm/ice2k-logon.conf`:

| `edition` | Anmeldebanner | kurz (Herunterfahren) |
|---|---|---|
| `Professional` | 107 | 101 |
| `Server` (Vorgabe) | 112 | 114 |
| `Advanced Server` | 119 | 118 |
| `Datacenter Server` | 122 | 121 |

Farbband: 103. Die übrigen Bitmaps sind 16-Farben-Varianten (111, 113,
117), größere Fassungen für große Schriftarten (102, 120, 123, 126) und
"Windows Powered" (124-126). Unter das 88 Pixel hohe Anmeldebanner
schreibt der Greeter wie Windows selbst "Auf **NT**-Technologie
basierend" (String 8100, Tahoma). Fehlen die Dateien, erscheint der
eigene Platzhalter.

## Texte und Symbole

- Texte: deutsches Windows 2000 SP4, `msgina.dll` (Strings und
  Dialogvorlagen) -- u.a. "Anmeldemeldung" (1505), die Beschreibungen in
  "Windows herunterfahren" (8001-8009), "Sie sind nicht berechtigt, den
  Computer herunterzufahren." (1525), "Hilfe bei der Anmeldung"
  (Dialog 109, Text 8200), "Kennwort ändern" (1509).
- Größen der Dialogfelder aus den Dialogvorlagen (Willkommen und
  Herunterfahren 274 DLU = 411 Pixel, Anmeldung 279 DLU = 419 Pixel),
  Schriftgrößen und die Lage der Unterzeile aus Bildschirmfotos des
  Originals nachgemessen.
- Tastatur- und Computersymbol: aus Bildschirmfotos der Original-
  Dialogfelder ausgeschnitten.
- Der Platzhalter-Banner (Eiskristall, "ice2k") ist eigenes Material.

## Bekannte Grenzen

- "Kennwort ändern" ist kein eigener Nachbau des Windows-Dialogs; PAM-
  Abfragen nach der Anmeldung (z.B. neues Kennwort) erscheinen als
  einfaches Eingabefeld, eines nach dem anderen.
- Vertraute Domänen werden nicht automatisch ermittelt (`wbinfo -m`),
  sondern über `domains=` eingetragen.
- Kein "Bitte warten..."/"Persönliche Einstellungen werden geladen"
  nach der Anmeldung -- das wäre Sache der Sitzung.
- Ein Bildschirm: die Dialogfelder stehen mittig auf dem gesamten
  X-Bildschirm, bei mehreren Monitoren also ggf. über der Fuge.
