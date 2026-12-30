# Debian-Pakete bauen

`build-debs.sh` baut aus diesem Repository `.deb`-Pakete und auf Wunsch
gleich den Index für ein eigenes APT-Repository.

## Pakete

| Paket | Inhalt |
|---|---|
| `ice2k-adfs` | Verbunddienste-Konsole (Python/Tk, Keycloak über HTTPS; Server separat) |
| `ice2k-certsrv`, `ice2k-compmgmt`, `ice2k-dcpromo`, `ice2k-dfs`, `ice2k-dhcpmgr`, `ice2k-diskmgmt`, `ice2k-dnsmgr`, `ice2k-domadmin`, `ice2k-dsadmin`, `ice2k-dssite`, `ice2k-eventvwr`, `ice2k-fsrm`, `ice2k-gpmc`, `ice2k-exadmin`, `ice2k-hvmgr`, `ice2k-ias`, `ice2k-inetmgr`, `ice2k-ntbackup`, `ice2k-perfmon`, `ice2k-printmgr`, `ice2k-remoteapp`, `ice2k-rras`, `ice2k-secpol`, `ice2k-services`, `ice2k-srvcfg`, `ice2k-termsvc`, `ice2k-tsadmin` | je ein Programm nach `/usr/bin` |
| `ice2k-logon` | Anmeldebildschirm: Greeter, LightDM-Einträge, Sitzung `ice2k`, Banner aus `msgina.dll`, Mauszeiger, Symbolthemen und die `/etc/skel`-Vorlage aus ice2k |
| `ice2k-wac` | Admin Center (Cockpit-Paket, `Architecture: all`) nach `/usr/share/cockpit/ice2k-wac`; einschalten mit `ice2k-wac-setup on` |
| `ice2k-cli` | `ice2k-dns`, `ice2k-dhcp`, `ice2k-hv` ohne Oberfläche; gehört auf jeden Server, dessen DNS, DHCP oder virtuelle Computer das Admin Center verwalten soll |
| `ice2k-owa` | Outlook Web Access 2000 (Python, `Architecture: all`) nach `/usr/share/ice2k-owa`; eingerichtet von `exsetup` |
| `ice2k-plymouth` | Startbildschirm als Plymouth-Theme (`Architecture: all`); richtet bei der Erstinstallation den stillen Start ein (GRUB ohne Menü und Meldungen), setzt das Theme und baut das initramfs neu |
| `ice2k-server-tools` | Metapaket, zieht alle anderen (mindestens in seiner Version; einzelne dürfen neuer sein) |

- **Depends**: die Bibliotheken (ermittelt von `dpkg-shlibdeps`), bei
  `ice2k-logon` zusätzlich `lightdm` und `polkitd`.
- **Recommends**: das jeweilige Backend (`samba`, `bind9`,
  `kea-dhcp4-server`, `xrdp` ...) -- wie in der Tabelle der Haupt-README.
- **i2ksudo** kommt aus ice2k selbst (`installer.sh`, nach `/usr/local`)
  und ist deshalb keine Paketabhängigkeit. ice2k muss also wie bisher
  installiert sein.

`ice2k-logon` beim Installieren:
- trägt Greeter und Sitzung über
  `/etc/lightdm/lightdm.conf.d/50-ice2k-logon.conf` ein,
- kopiert die ice2k-Vorlage nach `/etc/skel` (vorhandene Dateien bleiben),
- aktiviert `pam_mkhomedir`,
- bei der Erstinstallation: LightDM beim Start, `graphical.target`,
  `ctrl-alt-del.target` maskiert (beim Entfernen wieder freigegeben).

Die großen Symbolthemen (LinXP, SE98) liegen einmal in
`/usr/share/icons`; `~/.icons` neuer Benutzer enthält nur Verweise.

Die Pakete, deren Programme den Versionsschalter lesen, legen
`/etc/ice2k/edition` als auskommentierte Vorlage an
([`edition.template`](edition.template)), wenn es die Datei noch nicht
gibt. Eine vorhandene bleibt unverändert, auch beim Aktualisieren und
Entfernen.

## Bauen

Einmalig die Build-Pakete (auf einem System mit ice2k; `python3-pil` nur für
`ice2k-plymouth`):

```sh
sudo apt install build-essential dpkg-dev apt-utils libboost-json-dev \
                 libcups2-dev libvncserver-dev libspice-client-glib-2.0-dev \
                 liblightdm-gobject-dev pkgconf python3-pil
```

Dann im Repository:

```sh
packaging/build-debs.sh -r              # alle Pakete + Repository-Index nach ./debs
packaging/build-debs.sh logon dnsmgr    # nur einzelne Programme
```

Optionen:

| Option | Bedeutung |
|---|---|
| `-o DIR` | Ausgabeordner (Vorgabe `./debs`) |
| `-v VER` | Version (Vorgabe aus dem letzten Commit, z.B. `0.20261209.1857+git36f54d9`) |
| `-i DIR` | ice2k-Quellbaum für Mauszeiger, Symbolthemen und `/etc/skel` (Vorgabe `~/ice2k`) |
| `-r` | zusätzlich `Packages`, `Packages.gz` und `Release` erzeugen |
| `-k` | ältere Versionen im Ausgabeordner behalten (Vorgabe: werden gelöscht) |

Lokal installieren:

```sh
sudo apt install ./debs/*.deb
```

`apt` löst dabei auch die Abhängigkeiten (Recommends wie samba, bind9)
auf; `dpkg -i debs/*.deb` geht ebenfalls, weil im Ordner nur noch die
jeweils neueste Version liegt.

Ohne ice2k-Quellbaum baut `ice2k-logon` trotzdem, nur ohne Mauszeiger
und Vorlage (mit Hinweis).

## Eigenes APT-Repository

Mit `-r` ist der Ausgabeordner ein einfaches ("flat") Repository. Auf
einen Webserver kopieren (z.B. `https://repo.example.org/ice2k/`) und auf
den Clients eintragen:

```sh
echo "deb [trusted=yes] https://repo.example.org/ice2k/ ./" | \
    sudo tee /etc/apt/sources.list.d/ice2k.list
sudo apt update
sudo apt install ice2k-server-tools
```

`[trusted=yes]` schaltet die Signaturprüfung für dieses Repository ab.
Signiert wird `Release` mit einem eigenen GPG-Schlüssel:

```sh
cd debs
gpg --default-key ice2k --clearsign -o InRelease Release
gpg --default-key ice2k -abs -o Release.gpg Release
```

Den öffentlichen Schlüssel (`gpg --export ice2k > ice2k.gpg`) auf den
Clients nach `/etc/apt/keyrings/ice2k.gpg` legen und statt
`[trusted=yes]` `[signed-by=/etc/apt/keyrings/ice2k.gpg]` eintragen.
Für mehrere Distributionen/Versionen nebeneinander ist `reprepro` die
bequemere Wahl; die `.deb` lassen sich dort mit
`reprepro includedeb trixie debs/*.deb` aufnehmen.

## Umstieg von "make install"

Wer den Greeter vorher mit `make install` nach `/usr/local` installiert
hat, entfernt das vor dem Paket, damit nichts doppelt liegt:

```sh
cd logon && sudo make uninstall
```

(Die Programme im Repository installieren nach `/usr/local/bin`; die
Pakete nach `/usr/bin`. Alte Kopien in `/usr/local/bin` gehen im
`PATH` vor -- ggf. löschen.)

### Server-Manager

`packaging/build-debs.sh servermgr` baut `ice2k-servermgr` (FOX, Worker in Python) mit zwei Menüeinträgen für den Server-Manager und die Erstkonfiguration. Das srvcfg-Paket empfiehlt servermgr; ab dem Profil srv08 wird er beim Start von srvcfg geöffnet, sofern installiert. Das Paket selbst installiert keine Serverrollen.

`packaging/build-debs.sh sysvol` baut `ice2k-sysvol` mit `sysvolctl`, `sysvolmgr`, Service und Timer. `dcpromo` und `dssite` empfehlen das Paket. Installation aktiviert weder Timer noch SSH-Export; die Einrichtung erfolgt ausdrücklich auf Quelle und Empfänger (siehe `sysvol/README.md`).
