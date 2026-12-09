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

Auf den Bildern ist der eigene Platzhalter-Banner zu sehen. Die
Original-Banner lassen sich aus einer `msgina.dll` einrichten (siehe
unten).

## Umfang

- **Willkommen bei Windows**: wartet auf Strg+Alt+Entf (abschaltbar);
  "Hilfe" öffnet einen kurzen Hinweis.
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
| `require-ctrl-alt-del` | `true` | "Willkommen" mit Strg+Alt+Entf vorschalten |
| `allow-shutdown` | `true` | "Herunterfahren..." im Anmeldedialog (Windows 2000 Server: aus) |
| `remember-last-user` | `true` | letzten Benutzer und Domäne vorbelegen |
| `local-logon-on-dc` | `true` | auf einem DC auch "dieser Computer" anbieten |
| `computer-name` | Hostname | Name in "… (dieser Computer)", ungekürzt |
| `domains` | -- | weitere Domänen für "Anmelden an:" |
| `banner`, `banner-short`, `band` | Platzhalter | Banner aus `msgina.dll` |
| `edition` | `Server` | Zeile neben "ice2k" im Platzhalter |
| `font` | `Tahoma,80` | Schrift (FOX-Format) |
| `cursor-theme` | `standard-with-shadow` | Mauszeiger-Thema aus `/usr/share/icons` |
| `session` | LightDM-Vorgabe | zu startende Sitzung |

## Original-Banner aus msgina.dll

Die Banner ("Windows 2000 Server", "Auf NT-Technologie basierend") und
das Farbband darunter sind Bitmaps in `msgina.dll`. Sie liegen nicht im
Repository; `extract-msgina.sh` (installiert als
`ice2k-logon-extract-msgina`) holt sie aus einer vorhandenen DLL:

```sh
sudo apt install icoutils imagemagick
sudo ice2k-logon-extract-msgina /pfad/zu/msgina.dll
```

Das Skript legt alle Bitmaps als PNG unter
`/usr/share/ice2k-logon/msgina/` ab, zeigt ihre Größen an und schlägt
die Zeilen `banner=`, `banner-short=` und `band=` vor. Weil die DLL je
Ausgabe (Professional, Server, Advanced Server) eigene Banner enthält,
ist die passende von Hand zu wählen. PNG statt BMP, weil FOX 1.6 beim
Lesen RLE-komprimierter BMPs abstürzt; solche BMP-Dateien lehnt der
Greeter ab und zeigt den Platzhalter.

Das Skript ist mit nachgebauten Bitmap-Ressourcen getestet, noch nicht
mit einer echten `msgina.dll`.

## Texte und Symbole

- Texte der Dialogfelder: deutsches Windows 2000 (`msgina.dll`).
  Wortgleich nach Bildschirmfotos des Originals: "Willkommen bei
  Windows", die Beschriftungen des Anmeldedialogs und "Windows
  herunterfahren" samt Beschreibung von "Herunterfahren". Aus dem
  Gedächtnis und noch gegen die DLL zu prüfen: der Text der
  "Anmeldemeldung" und die Beschreibung von "Neu starten". Eigene
  Formulierungen: die Beschreibungen von "Standby" und "Ruhezustand"
  sowie der Hilfetext hinter "Hilfe".
- Tastatur- und Computersymbol: aus Bildschirmfotos der Original-
  Dialogfelder ausgeschnitten.
- Maße (Dialogbreite, Bannerhöhe 88/72 px, Farbband 5 px, Abstände,
  Knopfbreiten) und Farben aus denselben Bildschirmfotos ausgemessen.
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
