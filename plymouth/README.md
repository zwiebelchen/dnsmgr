# ice2k-plymouth -- Windows-2000-Startbildschirm für Plymouth

Der grafische Startbildschirm von Windows 2000 als
[Plymouth](https://gitlab.freedesktop.org/plymouth/plymouth)-Theme
`ice2k`: der Startbildschirm aus der `ntoskrnl.exe`, darunter das
Farbband, das sich dreht, und der Balken "Startvorgang...", der sich
mit dem Fortschritt des Systemstarts füllt.

![Startbildschirm](../docs/plymouth/screenshots/startbildschirm.png)
![Animation](../docs/plymouth/screenshots/animation.gif)

## Umfang

- **Startbildschirm** in 640x480 wie das Original, pixelgenau in
  ganzzahligen Schritten vergrößert (1x bis 4x, die größte, die passt)
  und mittig auf schwarzem Grund -- bei 1920x1080 also 1280x960.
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

Bei der Erstinstallation setzt das Paket das Theme, ergänzt `splash` in
`GRUB_CMDLINE_LINUX_DEFAULT` (`/etc/default/grub`, danach `update-grub`)
und baut das initramfs neu. Aktualisierungen bauen das initramfs neu,
solange `ice2k` das gesetzte Theme ist; beim Entfernen geht es auf das
Standard-Theme zurück.

Ohne Paket:

```sh
sudo apt install plymouth plymouth-label python3-pil
make
sudo make install PREFIX=/usr
sudo make enable            # Theme, "splash", initramfs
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
  (`cat /proc/cmdline`).
- **HiDPI**: Setzt Plymouth selbst einen Skalierungsfaktor (sehr hohe
  Pixeldichte), wird der Startbildschirm interpoliert. Abhilfe:
  `DeviceScale=1` im Abschnitt `[Daemon]` von
  `/etc/plymouth/plymouthd.conf`.
- Die Texte im Dialogfeld zeichnet `plymouth-label` (Pango) mit der
  Schrift "Sans" -- im initramfs gibt es keine Tahoma.
- Getestet mit Plymouth 24.004 unter X11 (`plymouth-x11`, Xvfb) in
  800x600, 1024x768, 1280x1024, 1920x1080 und 3840x2160.
