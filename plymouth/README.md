# ice2k-plymouth -- Windows-2000-Startbildschirm für Plymouth

Der grafische Startbildschirm von Windows 2000 als
[Plymouth](https://gitlab.freedesktop.org/plymouth/plymouth)-Theme
`ice2k`: der Startbildschirm aus der `ntoskrnl.exe`, darunter das
Farbband, das sich dreht, und der Balken "Startvorgang...", der sich
mit dem Fortschritt des Systemstarts füllt.

![Startbildschirm](../docs/plymouth/screenshots/startbildschirm.png)
![Animation](../docs/plymouth/screenshots/animation.gif)

## Umfang

- **Startbildschirm** bildschirmfüllend ohne schwarzen Rand: das
  Original (640x480) so groß wie möglich in der Mitte, daneben bzw.
  darüber geht es weiß weiter, darunter grau, und das Farbband läuft über
  die ganze Breite. Geht der Faktor ganzzahlig auf (z.B. 1280x960), ist
  das Bild pixelgenau; sonst wird es aus der nächstgrößeren pixelgenauen
  Fassung verkleinert (bei 1280x800 aus 2x) und bleibt so recht scharf.
- **Farbband**: dreht sich wie im Original; Tempo und Richtung stehen
  oben in `ice2k.script.in` (`BAND_STEP`, `BAND_DIR`).
- **Fortschrittsbalken**: folgt dem Fortschritt, den Plymouth aus den
  Startzeiten früherer Starts schätzt, und läuft wie beim Original nur
  vorwärts. Farbe wie beim Kernel: zweiter Eintrag der Palette des
  Startbildschirms.
- **Kennwortabfrage** (z.B. LUKS beim Start) und Fragen: als
  Dialogfeld im Windows-2000-Stil mit "*" je Zeichen.

  ![Kennwortabfrage](../docs/plymouth/screenshots/kennwort.png)
- **Herunterfahren/Neustart**: schwarzer Bildschirm. Windows 2000 zeigte
  dabei keinen Startbildschirm. "Windows wird heruntergefahren" gehört
  zur Anmeldung ([`logon/`](../logon/README.md)).

## Stiller Start (GRUB)

Damit zwischen BIOS und Startbildschirm nichts mehr zu sehen ist, legt
`theme-setup.sh enable` (und damit das Paket) zwei Dateien an und ruft
`update-grub` auf:

| Datei | Wirkung |
|---|---|
| `/etc/default/grub.d/ice2k-plymouth.cfg` (aus `grub-quiet.cfg`) | kein Menü (`GRUB_TIMEOUT_STYLE=hidden`, 1 Sekunde, in der Esc das Menü zeigt); Grafikmodus bis zum Kernel behalten (`GRUB_GFXPAYLOAD_LINUX=keep`) -- sonst startet der Kernel im Textmodus und zeigt kurz noch einmal die BIOS- und GRUB-Zeilen; Kernel-Parameter `quiet splash loglevel=3 vt.global_cursor_default=0` (ein `nosplash` fliegt raus) |
| `/etc/grub.d/06_ice2k_quiet` | "Booting ...", "Loading Linux ..." und "Loading initial ramdisk ..." schwarz auf schwarz, kein Hintergrundbild; das Menü selbst bleibt hell auf schwarz lesbar |

`/etc/default/grub` bleibt unverändert; `theme-setup.sh disable` (bzw.
Entfernen des Pakets) löscht beide Dateien wieder. Wer das Menü nie
braucht, setzt `GRUB_TIMEOUT=0` in der `.cfg` (danach `update-grub`).

Was so nicht weggeht:

- **"GRUB loading." und "Welcome to GRUB!"** ganz am Anfang: Das gibt
  GRUB selbst aus, bevor es seine Konfiguration liest. Abschalten lässt
  es sich nur beim Übersetzen (`--enable-quiet-boot`); Debian baut GRUB
  ohne, Ubuntu mit.
- **BIOS-Zeilen und Logo** (bei Proxmox: SeaBIOS-Zeilen, Proxmox-Logo,
  "Press ESC for Boot Menu"): kommen von der Firmware der VM, nicht vom
  Gastsystem.

## Ausgaben

Die `ntoskrnl.exe` von Windows 2000 enthält mehrere Startbildschirme.
Welcher genommen wird, bestimmt `EDITION` beim Bauen (als Make- oder
Umgebungsvariable):

| `EDITION=` | Bitmap | Startbildschirm |
|---|---|---|
| `server` (Vorgabe) | 12 | Serverfamilie, Copyright 1985-2000 (SP4) |
| `server1999` | 4 | Serverfamilie, Copyright 1985-1999 |
| `professional` | 1 | Professional |
| `powered` | 9 | Windows Powered |

Ohne Paket -- `EDITION` auch beim `install` angeben, sonst baut es mit
der Vorgabe neu:

```sh
sudo make install EDITION=professional PREFIX=/usr
sudo make enable                     # nur beim ersten Mal nötig
```

Als Paket:

```sh
EDITION=professional packaging/build-debs.sh plymouth
sudo apt install ./debs/ice2k-plymouth_*.deb
```

Hat das Paket dieselbe Version wie das schon installierte (gleicher
Commit, nur andere Ausgabe), installiert `apt install` nichts -- dann
`sudo apt reinstall ./debs/ice2k-plymouth_*.deb`.

Beim Wechsel der Ausgabe baut `make` selbst neu (`build/edition` merkt
sich die zuletzt gebaute). Ist das Theme schon gesetzt, braucht ein
installiertes Paket kein `enable` mehr -- es baut das initramfs bei der
Aktualisierung neu; ohne Paket danach `sudo update-initramfs -u`.

## Bilder aus der ntoskrnl.exe

Die Bitmaps liegen -- aus der deutschen `ntoskrnl.exe` von Windows 2000
SP4 ausgelesen -- in `res/ntoskrnl` (die EXE selbst nicht). Aus einer
anderen `ntoskrnl.exe` (z.B. anderer Sprache) neu auslesen:

```sh
sudo apt install icoutils python3-pil
make install-ntoskrnl NTOSKRNL=/pfad/zu/ntoskrnl.exe
```

Aus `res/ntoskrnl` baut `mkassets.py` die Dateien des Themes (nach
`build/`): die vergrößerten Bilder, das doppelt gelegte Farbband und
`ice2k.script` mit den Maßen von Farbband und Balken, die es selbst aus
dem Bild liest.

## Installieren

Als Paket (siehe [`packaging/`](../packaging/README.md)):

```sh
packaging/build-debs.sh plymouth
sudo apt install ./debs/ice2k-plymouth_*.deb
```

Bei der Erstinstallation richtet das Paket den stillen Start ein (siehe
oben), setzt das Theme und baut das initramfs neu. Aktualisierungen
bringen die GRUB-Dateien auf den neuen Stand und bauen das initramfs neu,
solange `ice2k` das gesetzte Theme ist; beim Entfernen geht es auf das
Standard-Theme zurück und die GRUB-Dateien verschwinden.

Ältere Fassungen des Pakets haben `splash` direkt in
`/etc/default/grub` eingetragen; das bleibt stehen und schadet nicht.

Ohne Paket:

```sh
sudo apt install plymouth plymouth-label python3-pil
make
sudo make install PREFIX=/usr
sudo make enable            # stiller Start, Theme, initramfs
```

`make disable` stellt das Standard-Theme wieder ein, `make uninstall`
entfernt zusätzlich die Dateien.

Ausprobieren, ohne neu zu starten (auf der Konsole, als root):

```sh
plymouthd; plymouth show-splash; sleep 10; plymouth quit
```

## Hinweise

- **Nichts zu sehen beim Start**: Plymouth braucht früh ein
  Grafikgerät. In Proxmox-VMs funktioniert der Grafiktyp "Standard VGA"
  (Treiber `bochs`) bzw. bei UEFI das EFI-Framebuffer (`simpledrm`);
  `splash` muss auf der Kernel-Befehlszeile stehen
  (`cat /proc/cmdline`, sonst `update-grub` vergessen?).
- **HiDPI**: Setzt Plymouth selbst einen Skalierungsfaktor (sehr hohe
  Pixeldichte), wird der Startbildschirm interpoliert. Abhilfe:
  `DeviceScale=1` im Abschnitt `[Daemon]` von
  `/etc/plymouth/plymouthd.conf`.
- Die Texte im Dialogfeld zeichnet `plymouth-label` (Pango) mit der
  Schrift "Sans" -- im initramfs gibt es keine Tahoma.
- Getestet mit Plymouth 24.004 unter X11 (`plymouth-x11`, Xvfb) in
  800x600, 1024x768, 1280x800, 1280x1024, 1920x1080 und 3840x2160.
