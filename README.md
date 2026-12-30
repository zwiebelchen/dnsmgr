# win2k-dienste-fuer-ice2k

Nachbauten der klassischen Windows-2000-Server-MMC-Snapins für
[ice2k](https://github.com/comdlg32/ice2k) -- gebaut mit demselben
FOX-Toolkit-Muster wie `mmc/devmgmt` im ice2k-Repo, mit dem Ziel, den
Windows-2000-Server-Funktionsumfang möglichst komplett auf Linux
nachzubilden.

Jeder Dienst ist ein eigenständiges Projekt mit eigenem Makefile im
jeweiligen Unterordner.

## Handbuch

Vom ersten Domänencontroller über Benutzer, Clients, Gruppenrichtlinien und
Softwareverteilung bis zu Sicherung und Fehlersuche, dazu jedes Programm zum
Nachschlagen:
[Deutsch](docs/handbuch/handbuch-de.pdf) ·
[English](docs/handbuch/manual-en.pdf). Die LaTeX-Quellen liegen daneben,
`make -C docs/handbuch` setzt beide neu.

## Dienste

| Ordner | Dienst | Backend | Umfang |
|---|---|---|---|
| [`clustermgr/`](clustermgr/README.md) | Failovercluster-Manager (ab 2008) | Pacemaker, Corosync, PCS | Aufbau und Symbole aus `CluAdmin.msc` (2008 R2): Konfigurationsüberprüfung, Clustererstellung, Dienste und Clusteradressen, Knoten anhalten, Quorum mit Zeugen, IPMI-Fencing, clusterfähiges Aktualisieren ab 2012, Ereignisse; Zusatz: gemeinsame Adresse mit Keepalived. Praxistest mit echten Knoten offen |
| [`certsrv/`](certsrv/README.md) | Zertifizierungsstelle | openssl-CA unter `/etc/ice2k/ca` | einrichten, Zertifikate ausstellen und sperren, Sperrliste |
| [`compmgmt/`](compmgmt/README.md) | Computerverwaltung | Linux-Benutzer/-Gruppen, Samba, systemd-Journal, Datenträger, systemd | Ereignisanzeige, Lokale Benutzer und Gruppen, Freigegebene Ordner, Datenträgerverwaltung, Dienste -- Ansichten aus `common/`; DHCP, DNS, Routing und RAS als Zweige, die die eigenen Programme öffnen; Symbole wie im Original; ab 2012 SMB3 im Zweig Freigegebene Ordner und [ausfallsichere Dateiserver](common/haops/SMB.md) (Samba 4.25, CTDB, OCFS2) |
| [`dcpromo/`](dcpromo/README.md) | Active Directory installieren | Samba als AD-Domänencontroller | neue Domäne (Windows-2000-kompatibel oder BIND9-DLZ), Migration zwischen beiden; ab 2003 zusätzlicher schreibbarer DC (SYSVOL über sysvolmgr einrichten) und Entfernen als Assistentenseiten, ab 2008 RODC-Beitritt |
| [`dfs/`](dfs/README.md) | Verteiltes Dateisystem (DFS) | Samba (`msdfs`), Active Directory, Syncthing | eigenständige und domänenbasierte Stämme, Verknüpfungen, Replikate, Replikation der Inhalte |
| [`dhcpmgr/`](dhcpmgr/README.md) | DHCP | Kea DHCP | Bereiche, Reservierungen, Ausschlussbereiche, Bereichsoptionen, Konflikterkennung; ab 2008 IPv6 als eigener Zweig; ab 2012 Failover (Kea-HA, nicht im Betrieb erprobt) |
| [`diskmgmt/`](diskmgmt/README.md) | Datenträgerverwaltung | lsblk, parted, blkid, LVM, open-iscsi, multipath-tools, nvme-cli | iSCSI-Initiator nach `iscsicpl.dll` (2008 R2), MPIO, NVMe over Fabrics; Partitionen und dynamische Datenträger (LVM) anlegen, formatieren (Dateisysteme wie gparted), erweitern, verkleinern, spiegeln, reparieren, löschen; Eigenschaften; ab 2003 Schattenkopien; ab 2016 Speicherreplikat (DRBD 9) |
| [`dnsmgr/`](dnsmgr/README.md) | DNS | BIND9, samba-tool dns | Datei- und Active Directory-integrierte Zonen, alle gängigen Datensatztypen |
| [`ipamgr/`](ipamgr/README.md) | Linux-Identitätsverwaltung (Zusatz) | FreeIPA über Kerberos/RPC, Podman | Benutzer und Gruppen, Anmelderechte, sudo-Regeln und Computer einer FreeIPA-Domäne, Einmalkennwörter; Einrichtung im Container, Vertrauensstellung mit Samba AD in geführten Schritten. Praxistest offen |
| [`adfs/`](adfs/README.md) | AD FS, Verbunddienste (Server 2003 R2) | Keycloak Admin REST, LDAPS | Aufbau und Symbole aus `adfs.msc`: Active Directory als Anspruchsanbieter, Anwendungen mit OpenID Connect und SAML 2.0, zweiter Faktor je Anwendung, Einrichtungsassistent mit Docker; Windows-Anmeldung mit privacyIDEA im Testbetrieb. Praxistest offen |
| [`domadmin/`](domadmin/README.md) | AD-Domänen und -Vertrauensstellungen | samba-tool domain trust/level/fsmo, ldb | externe und ab Server 2003 Gesamtstruktur-Vertrauensstellungen, UPN-Suffixe, Betriebsmaster, Funktionsebenen heraufstufen und Adprep (ab Samba 4.25, Live-Abnahme offen), Active Directory-Schema als Anzeige |
| [`dsadmin/`](dsadmin/README.md) | Active Directory-Benutzer und -Computer | samba-tool, LDAP, SYSVOL | Konten, Gruppen, OUs, GPOs samt Gruppenrichtlinienobjekt-Editor; UNIX-Attribute ab 2003; Kennworteinstellungen (PSO) und Kennwortreplikationsrichtlinie am RODC ab 2008; verwaltete Dienstkonten ab 2008 R2, gMSA ab 2012 |
| [`dssite/`](dssite/README.md) | AD-Standorte und -Dienste | LDAP (`CN=Sites`), samba-tool sites/drs | Standorte, Subnetze, Standortverknüpfungen, Replikationstopologie, SYSVOL-Verwaltung |
| [`sysvol/`](sysvol/README.md) | SYSVOL-Replikation (`sysvolmgr`, Begriffe aus der DFS-Verwaltung) | SSH, Samba | Gruppenrichtlinien und Anmeldeskripts vom PDC-Emulator auf weitere Domänencontroller holen: Mitglieder, Vorschau, Zeitplan, Konflikterkennung |
| [`eventvwr/`](eventvwr/README.md) | Ereignisanzeige | systemd-Journal, ersatzweise `/var/log` | drei Protokolle, Eigenschaften, Filter |
| [`fsrm/`](fsrm/README.md) | Ressourcen-Manager für Dateiserver (ab 2003 R2) | btrfs, ext4/XFS (Projektkontingente), Samba (`veto files`) | Kontingente mit Vorlagen und Schwellenwerten, Dateiprüfungen, acht Speicherberichte nach Zeitplan, Ereignisprotokoll und E-Mail |
| [`gpmc/`](gpmc/README.md) | Gruppenrichtlinienverwaltung (Zusatz zu 2003, ab 2008 fest) | wie `dsadmin` | Verknüpfungen, Vererbung, Sicherheitsfilterung, Berichte, Sichern, Wiederherstellen und Kopieren von GPOs |
| [`exadmin/`](exadmin/README.md) | Exchange System-Manager, Exchange-Installation (`exsetup`) | Postfix, Dovecot, Prosody (XMPP), SOGo, Apache, Samba AD | Installations-Assistent mit ForestPrep/DomainPrep und Wahl der Weboberfläche; Baum wie in Exchange 2000; SMTP, POP3, IMAP4, Postfächer, Empfängerrichtlinien, Empfängeraktualisierungsdienst, Verteilergruppen, Warteschlangen, ab Exchange 2003 Mailfilter; virtuelle Instant Messaging-Server mit eigenen oder AD-Konten |
| [`ntbackup/`](ntbackup/README.md) | Sicherung | restic, Relax-and-Recover, btrfs/LVM-Snapshots, samba-tool | Sichern und Wiederherstellen mit Assistenten, Zeitplan, Systemstatus samt Active Directory, Ziele Ordner, Windows-Freigabe, SFTP und S3, Automatische Systemwiederherstellung mit Startabbild |
| [`owa/`](owa/README.md) | Outlook Web Access 2000 und 2003 | IMAP/SMTP (Dovecot, Postfix), CalDAV/CardDAV (SOGo), LDAP | Weboberfläche im Look des Originals: Mail, Kalender, Kontakte, globales Adressbuch, Optionen |
| [`cli/`](cli/README.md) | (Zusatz) | BIND, Samba, Kea, libvirt, Proxmox | `ice2k-dns`, `ice2k-dhcp`, `ice2k-hv`: dieselben Kerne ohne Oberfläche, Ausgabe als JSON |
| [`wac/`](wac/README.md) | Admin Center (ab 2018) | Cockpit | Server im Browser verwalten, mehrere Server: Übersicht, Dateien, Dienste, Ereignisse, Updates, AD, Cluster, SMB/CTDB, DRBD, Container-Engine/Verwaltung und Docker Compose, RemoteApp-Inventar, Terminal |
| [`inetmgr/`](inetmgr/README.md) | Internetdienste-Manager | Apache, ProFTPD | Websites und FTP-Sites, virtuelle Verzeichnisse, SSL, Zugriff, Sicherungskopien |
| [`ias/`](ias/README.md) | Internetauthentifizierungsdienst (RADIUS) | FreeRADIUS, winbind | Clients, RAS-Richtlinien, Profile, Protokollierung |
| [`printmgr/`](printmgr/README.md) | Druckserver | CUPS, Samba | Ordner "Drucker" mit Assistent, Warteschlangen, Freigaben; ab 2003 R2 "Druckverwaltung" |
| [`logon/`](logon/README.md) | Windows-Anmeldung (LightDM-Greeter) | LightDM (`liblightdm-gobject`), PAM/winbind | Strg+Alt+Entf, Anmeldedialog mit "Anmelden an:", Herunterfahren |
| [`plymouth/`](plymouth/README.md) | Startbildschirm (Plymouth-Theme) | Plymouth (Script-Plugin) | Startbildschirm aus `ntoskrnl.exe`, drehendes Farbband, Fortschrittsbalken, Kennwortabfrage |
| [`rdgateway/`](rdgateway/README.md) | Remotedesktopgateway- und Remotedesktopverbindungs-Manager (ab 2008) | rdpgw, OIDC / Keycloak | Aufbau und Symbole aus `tsgateway.msc` und `sbmgr.msc` (2008 R2): RDP über HTTPS, Assistent, Richtlinien, Überwachung; Farm mit Zuordnung, Wartung und Wechsel bei Ausfall, RemoteApp-Sitzungen. Praxistest mit mstsc und Keycloak offen |
| [`remoteapp/`](remoteapp/README.md) | RemoteApp-Manager (Zusatz, bei Windows erst ab 2008) | weston-rail (`weston-mirror`, `weston-rail-web`) | einrichten, Port, Programme veröffentlichen, RDP-Dateien, Web- und Anwendungsgruppen (NSS/AD) |
| [`rras/`](rras/README.md) | Routing und RAS | Kernel-Routing, nftables, WireGuard/OpenVPN/strongSwan | Routingschnittstellen, statische Routen, Paketfilter, NAT mit Adresspool, adressgebundener Portweiterleitung, Hairpin und Basisfirewall, VPN-Server mit Clientverwaltung |
| [`secpol/`](secpol/README.md) | Sicherheitsrichtlinien (lokal, Domäne, Domänencontroller) | wie `dsadmin` (GPO-Sicherheitseinstellungen) | drei Konsolen über `--local`, `--domain`, `--dc` |
| [`services/`](services/README.md) | Dienste | systemd | auflisten, starten/beenden, Starttyp, Konto, Wiederherstellung, Abhängigkeiten |
| [`srvcfg/`](srvcfg/README.md) | Konfiguration des Servers | Zustand aus smb.conf, systemd und `/etc/ice2k` | bis 2003 Startseite und Assistent; ab 2008 Weiterleitung an servermgr |
| [`servermgr/`](servermgr/README.md) | Server-Manager (ab 2008) | APT, dpkg, systemd, vorhandene Fachprogramme | Aufbau und Symbole aus `ServerManager.msc` (2008 R2): Übersicht, Rollen, Features, Diagnose, Konfiguration, Speicher; Assistenten "Rollen hinzufügen"/"Features hinzufügen" mit Paketvorschau, Aufgaben der Erstkonfiguration, IP-Adressverwaltung (IPAM) ab 2012 |
| [`termsvc/`](termsvc/README.md) | Terminaldienstekonfiguration | xrdp, PAM/winbind | Terminaldienste einrichten |
| [`tsadmin/`](tsadmin/README.md) | Terminaldiensteverwaltung | xrdp, logind, weston-rail | Sitzungen anzeigen, trennen, abmelden, Nachrichten senden |

Alle Programme holen sich Root-Rechte über `i2ksudo` (siehe unten).

## Wenn Linux mehr kann als das Original

- Die Dialoge des Originals bleiben, wie sie sind.
- Was darüber hinausgeht, steht getrennt davon und heißt sichtbar "Zusatz":
  ein eigenes Register, ein eigener Knoten oder ein eigener Befehl. Beispiele:
  FTPS und SFTP, die IPP-Freigabe von Druckern, "Letzte Anmeldungen" bei RADIUS.
- Zusätze, die einen Dienst nach außen öffnen, sind anfangs ausgeschaltet.
- Funktionen späterer Windows-Versionen erscheinen erst mit dem passenden Wert
  im Versionsschalter.

## Versionsschalter

`/etc/ice2k/edition` legt fest, welcher Windows-Version die Programme
folgen. Die Pakete legen sie als auskommentierte Vorlage an; ohne Datei oder
Eintrag gilt Windows 2000. Zum Umschalten die Zeilen als root aktivieren:

```
windows=srv03       # Aussehen (Anmeldung ...)
tools=srv03r2       # Funktionsumfang der Verwaltungsprogramme (Vorgabe: wie windows)
exchange=2003       # Outlook Web Access und Exchange System-Manager (Vorgabe: 2000)
```

Werte: `2k`, `srv03`, `srv03r2`, `srv08`, `srv08r2`, `srv12`, `srv12r2`,
`srv16`, `srv19`, `srv22`, `srv25`. Zum Ausprobieren gehen die Umgebungsvariablen
`ICE2K_WINDOWS` und `ICE2K_TOOLS` vor, z.B. `ICE2K_TOOLS=srv03 dnsmgr`.
Im Code heißt es immer "mindestens Version X" -- eine Funktion gilt damit
auch für alle späteren Versionen. Der Rollenkatalog umfasst alle Profile bis 2025; die Fachprogramme haben einen unterschiedlichen Funktionsstand.

## Stand gegenüber "Start → Programme → Verwaltung"

Alle Einträge des Verwaltungsmenüs eines Windows 2000 Servers, in der
Reihenfolge des Originalmenüs. "umgesetzt" heißt: Die Befehle des Originals
sind da, soweit sie unter Linux einen Sinn haben. "teilweise" heißt: nutzbar,
aber es fehlen noch Befehle -- welche, steht im
[Menüabgleich](docs/menueabgleich.md).

**Diese Tabelle ist bei jeder Änderung mitzupflegen** -- sie ist der
Überblick über den Projektstand.

| # | Menüpunkt (Verwaltung) | Hier | Stand |
|---|---|---|---|
| 1 | Terminaldiensteclient | -- | nicht geplant (unter Linux ein gewöhnlicher RDP-Client, z.B. `xfreerdp`) |
| 2 | Active Directory-Benutzer und -Computer | [`dsadmin/`](dsadmin/README.md) | **teilweise**: Baum/Listen, Benutzer (Allgemein, Adresse, Konto, Profil, Rufnummern, Organisation, Mitglied von), Gruppen (Allgemein, Mitglieder, Mitglied von, Verwaltet von), OU/Domäne (Allgemein, Verwaltet von, Gruppenrichtlinie), Computer, Kontakte, freigegebene Ordner, Suchen, Kopieren, Aktivieren/Deaktivieren, Konto zurücksetzen, Verschieben/Umbenennen/Löschen (auch OUs im Baum), Eigenschaften von Computern (samt Kennwortreplikationsrichtlinie am RODC), Betriebsmaster, Filteroptionen, Werkzeugleiste und Menü "Vorgang"; darin der Gruppenrichtlinienobjekt-Editor (siehe unten); Kennworteinstellungen (PSO) und RODC-Richtlinie an Samba 4.19 geprüft; gMSA ab 2012 ungeprüft |
| 3 | Active Directory-Domänen und -Vertrauensstellungen | [`domadmin/`](domadmin/README.md) | **teilweise**: Domäneneigenschaften, Vertrauensstellungen (extern und ab 2003 Gesamtstruktur; anlegen, prüfen, aufheben), UPN-Suffixe (auch in dsadmin wählbar), Domänennamen-Betriebsmaster, Funktionsebenen, Schema (nur lesen); Texte aus `domadmin.dll`, `dsprop.dll` und `schmmgmt.dll` |
| 4 | Active Directory-Standorte und -Dienste | [`dssite/`](dssite/README.md) | **teilweise**: Standorte, Server, Subnetze, Standortverknüpfungen (Kosten, Intervall, beteiligte Standorte) und die Replikationstopologie unter "NTDS Settings" (Verbindungen anlegen/löschen, "Jetzt replizieren", "Topologie prüfen"). Offen: Verknüpfungsbrücken, Server verschieben, Zeitpläne |
| 5 | Clusterverwaltung | [`clustermgr/`](clustermgr/README.md) | **teilweise**: Failovercluster-Manager auf Pacemaker/Corosync (Aufbau wie ab Server 2008): Cluster erstellen, Knoten, Dienste, Quorum mit Zeugen, IPMI-Fencing, rollierende Updates, Keepalived. Offen: Praxistest mit echten Knoten, freigegebene Datenträger |
| 6 | Computerverwaltung | [`compmgmt/`](compmgmt/README.md) | **teilweise**: *System* -- Ereignisanzeige (Anwendung, Sicherheit, System), Freigegebene Ordner (Freigaben, Sitzungen, geöffnete Dateien, auch trennen), Lokale Benutzer und Gruppen (auch umbenennen), ab 2003 "Schattenkopien konfigurieren..."; *Datenspeicher* -- Datenträgerverwaltung (siehe `diskmgmt`); *Dienste und Anwendungen* -- DHCP, Dienste, DNS, Routing und RAS (die drei Serverdienste öffnen ihr Programm, sofern installiert). Symbole aus dem Original. Offen: Systeminformationen, Leistungsprotokolle und Warnungen, Logische Laufwerke, Wechselmedien; Geräte-Manager kommt aus ice2k, Defragmentierung entfällt |
| 7 | Datenquellen (ODBC) | -- | nicht geplant |
| 8 | DHCP | [`dhcpmgr/`](dhcpmgr/README.md) | **teilweise**: Bereiche (auch aktivieren/deaktivieren), Reservierungen mit eigenen Optionen, Ausschlussbereiche, Server- und Bereichsoptionen, Leases anzeigen und löschen, Statistik, Dienst starten/beenden (Kea DHCP); ab 2008 IPv6-Bereiche, -Leases und -Reservierungen nach `dhcpsnap.dll`. Offen: Bereichsgruppierungen, Multicast, Klassen |
| 9 | Dienste | [`services/`](services/README.md) | **umgesetzt**: auflisten, starten/beenden/neu starten, Starttyp, Konto, Wiederherstellung, Abhängigkeiten (systemd) |
| 10 | DNS | [`dnsmgr/`](dnsmgr/README.md) | **teilweise**: Forward-/Reverse-Zonen als Zonendatei (BIND9) und Active Directory-integriert (`samba-tool dns`, auch im Windows-2000-Modus), sekundäre Zonen, Weiterleitungen, gängige Datensatztypen; ab 2003: bedingte Weiterleitungen, Stubzonen, Replikationsbereich. Unterdomänen und Delegierungen, Alterung/Aufräumen, Filter, Zone neu laden, andere Server. Offen: Erweiterte Ansicht |
| 11 | Ereignisanzeige | [`eventvwr/`](eventvwr/README.md) | **teilweise**: Protokolle Anwendung, Sicherheit und System aus dem systemd-Journal (ersatzweise aus `/var/log`), Liste mit den Spalten des Originals, Ereigniseigenschaften mit Blättern und Kopieren, Filter, Suchen, Neuere/Ältere zuerst, Speichern als Text oder CSV; Symbole aus `els.dll`. Offen: Protokolleigenschaften, gespeicherte Protokolle öffnen |
| 12 | Komponentendienste | -- | nicht geplant (COM+ hat unter Linux keine Entsprechung) |
| 13 | Konfiguration des Servers | [`srvcfg/`](srvcfg/README.md) | **umgesetzt**: Original-Banner und -Symbole aus `srvwiz.dll`, Navigationsleiste und Inhaltsseiten wie im Original; jede Seite zeigt den Zustand des Dienstes und startet das passende Programm. Für Dienste ohne eigenes Programm (Druck, Web, Medien, Datenbank, E-Mail) nennt sie die Linux-Gegenstücke. Ab 2003: **Serververwaltung** mit Serverkonfigurations-Assistent |
| 14 | Lizenzierung | -- | nicht geplant |
| 15 | Lokale Sicherheitsrichtlinie | [`secpol/`](secpol/README.md) `--local` | **umgesetzt**: bearbeitbar wie im Original, mit den Spalten "Lokale Einstellung" und "Effektive Einstellung" (lokale Werte, überschrieben von den wirksamen Gruppenrichtlinien). Lokale Werte werden gespeichert, aber noch nicht auf das Linux-System angewendet |
| 16 | Routing und RAS | [`rras/`](rras/README.md) | **teilweise**: Serverstatus, Aktivieren/Deaktivieren, Eigenschaften, Routingschnittstellen, statische Routen, **VPN-Server** (WireGuard, OpenVPN samt eigener Zertifizierungsstelle, strongSwan) mit Client-/Benutzerverwaltung und **Paketfilter** je Schnittstelle über nftables, alles über die Unit `ice2k-rras.service` neustartfest; Texte und Symbole aus `mprsnap.dll`, `rtrfiltr.dll` und `ipsnap.dll`. Adressumsetzung (NAT) mit Portweiterleitung und Basisfirewall. Offen: Einwahl (Modem/ISDN), Routingprotokolle |
| 17 | Systemmonitor | [`perfmon/`](perfmon/README.md) | **teilweise**: Diagramm, Histogramm und Bericht mit Legende, Wertleiste und den Symbolen aus `sysmon.ocx`; Leistungsindikatoren mit den Namen des Originals aus `/proc` und `/sys`; Leistungsindikatorenprotokolle (CSV/TSV) und Warnungen als systemd-Dienst, Texte aus `smlogcfg.dll`. Offen: Ablaufverfolgung, binäre Protokolle, andere Computer |
| 18 | Telefonie | -- | nicht geplant |
| 19 | Telnetserververwaltung | -- | nicht geplant |
| 20 | Terminaldienste-Clientinstallation | -- | nicht geplant (verteilte die Windows-Clientdateien) |
| 21 | Terminaldienstekonfiguration | [`termsvc/`](termsvc/README.md) | **teilweise**: Terminaldienste einrichten (xrdp, Authentifizierung lokal/AD, Win2k-Anmeldebildschirm, Dienste starten). Offen: Verbindungseigenschaften, Sitzungsgrenzen, Berechtigungen |
| 22 | Terminaldienstelizenzierung | -- | nicht geplant |
| 23 | Terminaldiensteverwaltung | [`tsadmin/`](tsadmin/README.md) | **teilweise**: Benutzer, Sitzungen und Prozesse dieses Servers (RDP über xrdp, RemoteApp über weston-rail, Konsole, SSH); Trennen, Abmelden, Zurücksetzen, Nachricht senden, Status, Prozess beenden; Texte und Symbole aus `tsadmin.exe`. Offen: Remoteüberwachung, Verbinden, weitere Server |
| 24 | Verbindungs-Manager-Verwaltungskit | -- | nicht geplant |
| 25 | Verteiltes Dateisystem (DFS) | [`dfs/`](dfs/README.md) | **teilweise**: eigenständige und domänenbasierte DFS-Stämme (Definition im AD, mehrere Stammreplikate), Replikation der Inhalte mit Syncthing, Verknüpfungen und Replikate über Samba `msdfs` (Freigabe mit `msdfs root = yes`, Symlinks `msdfs:server\freigabe`); Texte und Symbole aus `dfsgui.dll`. Offen: Status überprüfen, Zeitpläne und Topologien der Replikation |
| 26 | WINS | -- | nicht geplant (heute ohne Bedeutung) |
| 27 | Zertifizierungsstelle | [`certsrv/`](certsrv/README.md) | **teilweise**: eigene openssl-CA einrichten, Zertifikate ausstellen (Server, Client, Benutzer), sperren mit Grund, Sperrliste erzeugen und exportieren; Texte und Symbole aus `certmmc.dll`. Offen: Vorlagen, Anforderungen über das Netz, Veröffentlichung in AD |
| 28 | Internetauthentifizierungsdienst | [`ias/`](ias/README.md) | **teilweise**: RADIUS über FreeRADIUS mit Clients, RAS-Richtlinien (Gruppen, Tageszeiten, Client- und Anschlussattribute), Profilen (Zeitgrenzen, VLAN, PEAP/MS-CHAP v2/PAP, eigene Attribute), Protokollierung, Zertifikat und Anzeige der letzten Anmeldungen. Offen: EAP-TLS, Einwählberechtigung im Benutzerkonto, RADIUS-Proxy |
| 29 | Internetdienste-Manager | [`inetmgr/`](inetmgr/README.md) | **teilweise**: Websites und virtuelle Verzeichnisse von Apache mit Assistenten, Start/Stopp, Eigenschaften (Identität, SSL, Bandbreite, Umleitung, Standarddokumente, Anmeldung, IP-Beschränkung, Header, Fehlerseiten), Sicherungskopien; FTP-Sites von ProFTPD mit Benutzerisolierung (ab 2003), Zusatz FTPS und SFTP; Texte und Symbole aus `inetmgr.dll`. Offen: SMTP, NNTP, Berechtigungs-Assistent, Kerberos-Anmeldung |
| 30 | QoS-Zugangssteuerung | -- | nicht geplant |
| 31 | Remotespeicher | -- | nicht geplant |
| 32 | Sicherheitsrichtlinie für Domänen | [`secpol/`](secpol/README.md) `--domain` | **umgesetzt**: Zweig "Sicherheitseinstellungen" der Default Domain Policy |
| 33 | Sicherheitsrichtlinie für Domänencontroller | [`secpol/`](secpol/README.md) `--dc` | **umgesetzt**: Zweig "Sicherheitseinstellungen" der Default Domain Controllers Policy |

**Zusammen:** 5 umgesetzt, 16 teilweise, 12 nicht geplant.

Nicht im Verwaltungsmenü, aber Teil dieses Repos:

| Programm | Hier | Stand |
|---|---|---|
| Active Directory installieren (`dcpromo`) | [`dcpromo/`](dcpromo/README.md) | **umgesetzt**: neue Domäne (Windows-2000-kompatibel oder BIND9-DLZ), Migration zwischen beiden; ab 2003 zusätzlicher schreibbarer DC (SYSVOL über sysvolmgr einrichten), ab 2008 RODC-Beitritt (Samba, PRP in dsadmin; Live-Abnahme offen); ab 2003 mit den Seiten des dortigen Assistenten |
| Datenträgerverwaltung (`diskmgmt.msc`, sonst in der Computerverwaltung) | [`diskmgmt/`](diskmgmt/README.md) | **umgesetzt**: Basisdatenträger (Signatur, Partitionsassistent, löschen, formatieren mit allen Dateisystemen von gparted, Mountpunkt, aktiv, Partition erweitern/verkleinern), dynamische Datenträger über LVM (umwandeln, einfach/übergreifend/Stripeset/gespiegelt/RAID-5, erweitern, Spiegelungen, reparieren), Eigenschaften; Texte aus `dmdskres.dll`; ab 2003 Register "Schattenkopien" (btrfs, LVM-Thin-Pool). Jede Änderung mit Befehlsvorschau. LVM-Volumes sind wegen fehlenden Device-Mappers in der Testumgebung nur bis zur Befehlsvorschau getestet |
| Windows-Anmeldung (`msgina.dll`, als LightDM-Greeter) | [`logon/`](logon/README.md) | **umgesetzt**: "Willkommen bei Windows" mit Strg+Alt+Entf, Anmeldedialog mit "Optionen", "Anmelden an:" (lokal/Domäne aus smb.conf, auf einem DC nur die Domäne), Sprachkennung, "Windows herunterfahren" (Herunterfahren, Neu starten, Standby, Ruhezustand), PAM-Meldungen und Folgeabfragen; Original-Banner per `extract-msgina.sh` aus `msgina.dll`, sonst eigener Platzhalter. Umschaltbar auf Windows Server 2003 (`windows=srv03`), dort noch mit Platzhalter-Banner. Offen: eigener "Kennwort ändern"-Dialog, vertraute Domänen automatisch |
| Startbildschirm (`ntoskrnl.exe`, als Plymouth-Theme) | [`plymouth/`](plymouth/README.md) | **umgesetzt**: Original-Startbildschirm (Serverfamilie, wahlweise Professional/Windows Powered) bildschirmfüllend ohne schwarzen Rand, drehendes Farbband, Fortschrittsbalken "Startvorgang..." in der Kernel-Farbe, Kennwortabfrage (LUKS) als Dialogfeld; stiller Start (GRUB ohne Menü und Meldungen, Kernel ohne Textmodus); Bitmaps per `extract-ntoskrnl.sh` aus `ntoskrnl.exe`. Herunterfahren: schwarz wie im Original. Offen: "Welcome to GRUB!" (nur mit selbst gebautem GRUB) |
| Druckserver (Ordner "Drucker" bzw. "Drucker und Faxgeräte", ab 2003 R2 "Druckverwaltung") | [`printmgr/`](printmgr/README.md) | **teilweise**: Druckerinstallations-Assistent, Warteschlangen, Eigenschaften (Freigabe über Samba, Anschlüsse, Treiber, Trennseiten, Berechtigungen, Geräteeinstellungen), Servereigenschaften, Zusatz IPP-Freigabe. Offen: Treiberverteilung an Clients, Verfügbarkeitszeiten, Druckerpool, Veröffentlichung in AD |
| Exchange System-Manager (Exchange 2000, `exadmin.dll`) | [`exadmin/`](exadmin/README.md) | **teilweise**: Installation über den *Exchange 2000-Installations-Assistenten* (`exsetup`, auch `/forestprep` und `/domainprep`: Organisation im Konfigurationscontainer des AD, Gruppen "Exchange Domain Servers"/"Exchange Enterprise Servers", Komponentenauswahl); Baum, Menüs und Symbole wie im Original; *SMTP* (Postfix) mit Eigenschaften und Warteschlangen, *POP3/IMAP4* (Dovecot 2.3/2.4), Anmeldung mit dem AD-Konto, Postfächer unter `/var/vmail`, *Empfängerrichtlinien* und *Empfängeraktualisierungsdienst* (Adressen in `proxyAddresses`), *Instant Messaging (RVP)* über Prosody (XMPP) mit Assistent des Originals, eigenen oder AD-Konten, Anmeldung mit dem MSN Messenger Service aus Windows 2000 (Prosody-Modul `mod_msnp`). *HTTP*: Outlook Web Access unter `/exchange` (eigene OWA-2000-Oberfläche, [`owa/`](owa/README.md)) mit SOGo im Hintergrund für Kalender, Kontakte und ActiveSync; Weboberfläche umschaltbar zwischen OWA 2000 und SOGos eigener Oberfläche. Offen: Roundcube-Skin "owa2000", NNTP, Connectors, Nachrichtenverfolgung |
| Ressourcen-Manager für Dateiserver (2003 R2, `fsrm.msc`) | [`fsrm/`](fsrm/README.md) | **teilweise**: Kontingente (hart und weich, automatisch für Unterordner), Kontingent- und Dateiprüfungsvorlagen, Dateiprüfungen (aktiv über Samba, passiv per Durchlauf), Dateigruppen, Berichtsaufträge. Offen: Ausnahmen, Befehle bei Schwellenwerten, E-Mail an den Benutzer, CSV/XML |
| Sicherung (`ntbackup.exe`) | [`ntbackup/`](ntbackup/README.md) | **teilweise**: Sichern, Wiederherstellen und Planen mit Assistenten, Systemstatus, Volumeschattenkopie, Berichte, Automatische Systemwiederherstellung. Offen: Active Directory in der Oberfläche zurückspielen, Bandlaufwerke und Medienpools, `.bkf`-Dateien |
| Gruppenrichtlinienobjekt-Editor (aus AD-Benutzer und -Computer heraus) | [`dsadmin/`](dsadmin/README.md) | **umgesetzt**: Softwareinstallation, Skripts, Sicherheitseinstellungen (Kennwort-, Kontosperrungs-, Kerberos-, Überwachungs- und Ereignisprotokoll-Richtlinien, Benutzerrechte, Sicherheitsoptionen, eingeschränkte Gruppen, Systemdienste, Registrierung, Dateisystem), Administrative Vorlagen, Ordnerumleitung. Offen: Richtlinien öffentlicher Schlüssel, IP-Sicherheitsrichtlinien, Internet Explorer-Wartung, Remoteinstallationsdienste |
| RemoteApp-Manager (Server 2008 und 2008 R2, `remoteprograms.msc`) | [`remoteapp/`](remoteapp/README.md) | **teilweise**, vorgezogen als Zusatz: weston-rail einrichten und aktualisieren, Port, Programme veröffentlichen, RDP-Dateien, Web Access und logische Anwendungsgruppen mit serverseitigen NSS-/AD-Rechten. Offen: siehe "Was noch fehlt" |

Geräte-Manager, Systemeigenschaften und ähnliche Systemsteuerungs-
Werkzeuge kommen aus ice2k selbst und sind nicht Teil dieses Repos.

## Was noch fehlt

Stand der offenen Arbeiten, in der geplanten Reihenfolge. **Bei jeder
Änderung mitzupflegen.** Einzelne fehlende Befehle stehen im
[Menüabgleich](docs/menueabgleich.md), weitere Grenzen in der README des
jeweiligen Programms. Die vollständige [Roadmap bis Server 2025](docs/roadmap.md)
führt die geplanten funktionalen Meilensteine und bewussten Nicht-Ziele auf.

### 1. Programme aus Windows 2000

Alle geplanten Programme sind vorhanden; was ihnen noch fehlt, steht im
nächsten Abschnitt.

### 2. Größere Lücken in vorhandenen Programmen

| Programm | Fehlt |
|---|---|
| alle Konsolen | Verbindung mit anderen Servern (siehe unten), Ausschneiden/Kopieren/Einfügen, Drag & Drop, eigene Konsolendateien (`.msc`) |
| Computerverwaltung | Systeminformationen, Leistungsprotokolle und Warnungen als Zweig (gibt es im Systemmonitor), Logische Laufwerke, Wechselmedien, Berechtigungen von Freigaben, Kennwortoptionen lokaler Konten |
| DHCP | Bereichsgruppierungen, Multicast, Klassen, freie Optionen |
| DNS | Zonenübertragungen einschränken, SOA in den Eigenschaften ändern, Register "Schnittstellen", "Erweitert", "Hinweise auf das Stammverzeichnis" |
| AD-Standorte und -Dienste | Verknüpfungsbrücken, Server verschieben, Zeitpläne |
| AD-Installation | Test von Beitritt, SYSVOL-Synchronisation (kein FRS/DFS-R), Herabstufung und Austragen ausgefallener DCs mit Windows-Clients (mit zwei Samba-Servern geprüft), Unterdomänen und weitere Strukturen |
| Gruppenrichtlinien | Richtlinien öffentlicher Schlüssel, IP-Sicherheit; lokale Richtlinien werden gespeichert, aber nicht angewendet |
| Zertifizierungsstelle | Vorlagen, Anforderungen über das Netz, Veröffentlichung in AD |
| DFS | Status überprüfen, Zeitpläne und Topologien der Replikation |
| Routing und RAS | Routingprotokolle, Einwahl, IPv6-Paketfilter, Sperrliste für OpenVPN |
| Ereignisanzeige | Protokolleigenschaften, gespeicherte Protokolle öffnen |
| Systemmonitor | Ablaufverfolgung, binäre Protokolle |
| Terminaldienste | Verbindungseigenschaften, Sitzungsgrenzen, Berechtigungen, Remoteüberwachung |
| Internetdienste | Eigenschaften und Assistenten nach `w3scfg.dll` und `fscfg.dll`, Kerberos-Anmeldung, Übernahme vorhandener ProFTPD-Server |
| Internetauthentifizierungsdienst | Texte und Symbole des Originals (`iassnap.dll`, `rasuser.dll`), EAP-TLS (Smartcard, Zertifikat), Register "Einwählen" in `dsadmin`, RADIUS-Proxy, Protokoll in SQL |
| Druckserver | Texte und Symbole des Originals (`printui.dll`, `pmcsnap.dll`), Treiberverteilung (`print$`), Verfügbarkeitszeiten, Druckerpool, eigene Formulare, Veröffentlichung in AD, Bereitstellung über Gruppenrichtlinien |
| RemoteApp | Web-Anmeldung mit AD- und lokalem Konto, Gruppenentzug im Portal, Bremse gegen Kennwortraten und Ablehnung eines direkten unberechtigten RAIL-Starts erprobt; Ende-zu-Ende-Test mit Windows-Clients offen; fertige Debian-Pakete für weston-rail, Zertifikate, Trennen einer Sitzung (braucht einen Befehl im Broker) |
| Exchange | Exchange-Aufgaben in `dsadmin`, Nachrichtenverfolgung, Connectors |

#### Mehrere Server

Vorhanden: "Verbindung mit anderem Computer herstellen..." in Dienste,
Ereignisanzeige, Computer- und Datenträgerverwaltung, DNS, DHCP, Routing und
RAS, Druckverwaltung, Internetdienste, RADIUS, DFS, Zertifizierungsstelle und
den beiden Terminaldienste-Programmen, beim Start auch mit
`--computer=admin@srv2`. Die Verbindung läuft über SSH, auf dem anderen Server
genügen `sshd` und `sudo` (`common/remote`). Es fehlt noch:

- mehrere Server nebeneinander im Baum ("Server hinzufügen") bei DNS, DHCP,
  Routing und RAS, Internetdiensten, Terminaldiensteverwaltung und
  Druckverwaltung; bisher kann das nur der Hyper-V-Manager
- Active Directory-Konsolen: Domänencontroller wählen, Zugriff über LDAP und
  RPC statt SSH, soweit `samba-tool` das kann
- Systemmonitor, Exchange-System-Manager, RemoteApp-Manager, Lokale
  Sicherheitsrichtlinie, `dcpromo` und Serververwaltung
- "Durchsuchen" für Ordner auf dem anderen Server; bisher tippt man den Pfad

### 3. Windows Server 2003 und R2

**Gesamtstruktur-Vertrauensstellungen** können ab Server 2003 in `domadmin` an der Stammdomäne angelegt werden (ein- und beidseitig, Samba-Trust-CLI). Die Namensraumprüfung ist lesend. Geprüft zwischen zwei Samba-Gesamtstrukturen und extern mit einer Windows-2000-kompatiblen Domäne; gegen Windows noch nicht.

**SYSVOL**: [`sysvol`](sysvol/README.md) synchronisiert nach ausdrücklicher Einrichtung die Dateien und nativen ACLs vom PDC-Emulator zu weiteren Samba-DCs, mit Konflikt- und SID-Prüfung, Vorschau, Sicherung und Timer. Keine FRS-/DFS-R-Kompatibilität; realer Zwei-DC-Test offen.

**Schattenkopien** mit "Vorherige Versionen" für die Clients und opt-in Remote-VSS (FSRVP via Samba/Snapper auf geeigneten Dateiserver-Freigaben) sind da
([`common/shadow/`](common/shadow/README.md)), ebenso der **Ressourcen-Manager für
Dateiserver** ([`fsrm/`](fsrm/README.md)), **DFS** mit domänenbasierten Stämmen und
Replikation ([`dfs/`](dfs/README.md)) und die **Sicherung** mit Automatischer
Systemwiederherstellung ([`ntbackup/`](ntbackup/README.md)). Stand weiterer Neuerungen aus 2003 und R2 (offen oder bereits umgesetzt):

| Neuerung | Möglicher Unterbau |
|---|---|
| Domäne umbenennen (`rendom`, `gpfixup`) und Domänencontroller umbenennen (`netdom computername`) | `samba-tool domain backup rename` erzeugt nur eine umbenannte Kopie für einen neuen Domänencontroller; Clients müssten neu beitreten |
| Active Directory-Schema: Klassen und Attribute, auch deaktivieren | LDAP |
| Befehlszeilentools `dsquery`, `dsadd`, `dsmod`, `gpresult`, `schtasks` | vorhandene Kerne, systemd-Timer |
| Active Directory-Verbunddienste (AD FS, R2) | [`adfs`](adfs/README.md): Keycloak-Verwaltung, AD über LDAPS, OIDC und SAML; kein WS-Federation/WS-Trust, Praxistest offen |
| SAN-Speicher (R2) | [`diskmgmt`](diskmgmt/README.md) und Computerverwaltung: iSCSI-Initiator mit CHAP und bevorzugten Zielen, MPIO und SAN-Datenträger als Anzeige, NVMe over Fabrics; LUNs anlegen gehört in die Werkzeuge des Speichers |
| ADAM (AD-Anwendungsmodus) | OpenLDAP |
| Dienste für UNIX | [`compmgmt`](compmgmt/README.md): NFS-Freigaben und Clients; [`dsadmin`](dsadmin/README.md): RFC 2307 UID/GID, Home, Shell, GECOS; NSS/idmap-Konfiguration separat |
| Anwendungspools (IIS 6.0) | PHP-FPM-Pools |
| Watchdog | systemd (`RuntimeWatchdogSec`) |

Nicht geplant: Message Queuing (kaum Nutzen), .NET Framework, SharePoint.
Virtual Server 2005 deckt der Hyper-V-Manager ab.

Dazu kommt in vorhandenen Programmen:

- Schattenkopien: ganzes Volume zurücksetzen ("Wiederherstellen..."), `[homes]`,
  Freigaben aus dem Admin Center erst nach dem nächsten Speichern der Einstellungen
- Ressourcen-Manager: Dateiprüfungsausnahmen, Ausschlussmuster in Dateigruppen, Prüfung einzelner Unterordner einer Freigabe, Befehle bei Schwellenwerten, E-Mail an den Benutzer, Berichte als CSV/XML
- Sicherung: Active Directory aus der Oberfläche heraus zurückspielen, Bandlaufwerke, `.bkf`-Dateien
- Schattenkopien von Ordnern in eigenen btrfs-Untervolumes (dort liegen Ordner mit harter Grenze)
- Gruppenrichtlinienverwaltung: Richtlinienergebnisse (Abfrage des Clients über WMI)
- Original-Banner der 2003-Anmeldung
- der ice2k-Desktop liest `/etc/ice2k/edition` mit, kennt aber nur das Aussehen von 2000, XP und 2003; eine Auswahl des Benutzers in `~/.foxrc/Desktop` geht vor

- Exchange 2003 (Schalter `exchange=2003`): Outlook Web Access 2003,
  Absender-/Empfänger-/Verbindungsfilter, abfragebasierte Verteilergruppen und
  Warteschlangen an einer Stelle sind da. Geprüft mit Postfix 3.8, Dovecot 2.3
  und Samba-AD, nicht mit Debian 13 (Postfix 3.10, Dovecot 2.4). Grenzwerte,
  Weiterleitung, Senden im Auftrag, Spamfilter am Inhalt und DKIM (beides mit
  rspamd) sind da. Es fehlen Übermittlungsbeschränkungen je Postfach, Lesezugriff
  auf fremde Postfächer und Nachrichtenverfolgung; Rest siehe [`owa/README.md`](owa/README.md)

### 4. Ab Windows Server 2008

- **Server-Manager mit Rollen und Features** ([`servermgr/`](servermgr/README.md)): lokaler Katalog, Paketstatus, geprüfte APT-Pläne, Rollendienste, Erstkonfiguration und Verweise auf Fachprogramme; Remote-Installation und Offline-Images offen
- Remotedesktopdienste als vollständige Rolle; der RemoteApp-Manager ist der
  vorgezogene Anfang
- **Hyper-V-Manager** ([`hvmgr/`](hvmgr/README.md)), vorgezogen und benutzbar.
  Es fehlt:
  - Prüfung an einem echten Proxmox-Cluster (Einstellungen, neue Computer,
    Konsole, Verschieben, Klonen)
  - Texte und Symbole des Originals
- **Windows Admin Center** (seit 2018, als Browseroberfläche): begonnen, siehe
  [`wac/`](wac/README.md). Es löst die MMC teilweise ab und baut nicht auf ihr
  auf; hier setzt es auf Cockpit auf. Offen:
  - Werkzeug für RemoteApp; virtuelle Computer anlegen und einstellen
  - Active Directory: Organisationseinheiten, Verschieben, weitere Angaben
  - Netzwerkadapter und Partitionen ändern; Firewall, Zertifikate
  - Englisch, dunkle Darstellung, Texte und Symbole des Originals

### 5. Eingebaut, aber noch nicht am echten Dienst geprüft

Entwickelt wird in einer Umgebung ohne systemd und ohne Debian 13.
Rückmeldungen von echten Servern sind hier besonders nützlich.

| Programm | Ungeprüft |
|---|---|
| alle | Dienste starten/beenden über ein laufendes systemd |
| Andere Server | bisher nur ein Testserver ohne systemd (Ubuntu 24.04); Anmeldung mit Kerberos |
| Terminaldiensteverwaltung | xrdp 0.10 (Debian 13), Konsolen- und SSH-Sitzungen über logind, Abmelden von RemoteApp-Sitzungen |
| RemoteApp-Manager | Einrichtung unter Debian 13, Web Access |
| Outlook Web Access 2003 | Regeln mit Dovecot 2.4 (Debian 13), Aufgaben mit SOGo, Umleitung auf HTTPS durch Apache |
| Ressourcen-Manager für Dateiserver | harte Grenzen auf ext4 und XFS (nur mit nachgestellten Befehlen), Timer unter laufendem systemd, E-Mail über einen echten Mailserver, sehr große Dateibestände |
| Internetauthentifizierungsdienst | echte Zugangspunkte und Switches, Windows-Clients, Mitgliedsserver |
| Hyper-V-Manager | mit KVM (bisher nur Emulation), Windows als Gast, echte Bridges, echter Proxmox-Knoten |
| Druckserver | echte Drucker, Windows-Clients, Netzwerksuche |
| Systemmonitor | Protokolle nach Zeitplan und über einen Neustart hinweg, Größenbegrenzung |
| AD-Benutzer und -Computer | Konto zurücksetzen, Verschieben, Kontakte löschen |
| DNS | Zone neu laden, Serverdatendateien aktualisieren |
| Computerverwaltung | Gruppen umbenennen, "Alle Sitzungen trennen" |
| Ereignisanzeige | Protokoll leeren mit vorherigem Speichern |
| Datenträgerverwaltung | LVM-Volumes (nur Befehlsvorschau) |
| DFS | Windows-Clients auf domänenbasierten Stämmen (geprüft mit `smbclient` und zwei Domänencontrollern), Syncthing als Dienst unter systemd und in der Fassung von Debian 13, große Bestände |
| Schattenkopien | FSRVP/Snapper (Windows-Backupsoftware), LVM-Thin-Pool (nur mit nachgestellten LVM-Befehlen), Zeitplan unter laufendem systemd, Windows-Explorer (geprüft mit `smbclient`), Freigaben auf einem Domänencontroller |

## Gemeinsame Bausteine

Unter [`common/`](common/) liegt Code, den mehrere Programme
gemeinsam benutzen, statt ihn doppelt zu pflegen:

| Ordner | Inhalt | benutzt von |
|---|---|---|
| [`common/mmc/`](common/mmc/) | Rahmen der Management-Konsole: sortierbare Liste, Menüs "Vorgang" und "Ansicht", Kontextmenüs, Werkzeugleiste, Verlauf, Tastatur (F5, F2, Entf, Alt+Eingabe, Rücktaste, Strg+W), Spaltenwahl, Listenexport, neues Fenster; Texte aus `mmcndmgr.dll`, mit Test (`test_mmc`) | alle Konsolen |
| [`common/svc/`](common/svc/) | Dienstverwaltung: GUI-freier systemd-Kern (`svccore`) plus fertige Ansicht als FOX-Widget (`svcpanel`) | `services`, `compmgmt` |
| [`common/evt/`](common/evt/) | Ereignisse: GUI-freier Kern (`evtcore`, Journal bzw. /var/log) plus Ereignisliste mit Eigenschaften und Filter (`evtpanel`) | `eventvwr`, `compmgmt` |
| [`common/disk/`](common/disk/) | Datenträger: GUI-freier Kern (`diskcore`: lsblk, parted, blkid, LVM), geplante Änderungen mit Sicherheitsprüfungen (`diskops`), Unit-Test (`test_diskcore`) plus Volumeliste, grafische Ansicht, Assistenten und Eigenschaften (`diskpanel`) | `diskmgmt`, `compmgmt` |
| [`common/shadow/`](common/shadow/README.md) | Schattenkopien: GUI-freier Kern (`shadowcore`), Serverskript (`shadowscript.h`), Register (`shadowpanel`), Tests (`test_shadowcore`, `test_shadow.sh`) | `diskmgmt`, `compmgmt` |
| [`common/ui/`](common/ui/) | Meldungsfenster mit deutscher Beschriftung ("Ja", "Nein", "Abbrechen") samt eigenen Symbolen -- Ersatz für `FXMessageBox`, dessen Knöpfe fest englisch sind | alle |
| [`common/ui/dlg.h`](common/ui/dlg.h), `wizard2k.h`, `certdlg.h`, `hours.h` | Dialoge mit Schaltflächen, Tastatur und Fehlermeldung, Assistent im Stil von Windows 2000, Zertifikatauswahl, Stundenraster | `inetmgr`, `ias`, `printmgr` |
| [`common/ui/wizard08.h`](common/ui/wizard08.h) | Assistent im Stil von Server 2008: Schritte links, "Fertig stellen" jederzeit | `hvmgr` |
| [`common/mmc3/`](common/mmc3/) | Konsole im Aufbau der MMC 3.0 (ab Server 2008): Baum, Liste oder Übersichtsseite, Bereich "Aktionen"; Abfragen und Berichte (`mmc3.h`), Aufruf der Python-Worker über JSON, auch auf einem anderen Server (`worker.h`), Symbole aus den DLLs von 2008 R2 | `servermgr`, `clustermgr`, `rdgateway`, `adfs`, `ipamgr`, `sysvolmgr`, `common/haops` |
| [`common/haops/`](common/haops/SMB.md) | SMB-Einstellungen ([SMB.md](common/haops/SMB.md)) und Speicherreplikat ([DRBD.md](common/haops/DRBD.md)): Fenster (`console.cpp`) und Python-Worker, auch für das Admin Center | `compmgmt`, `diskmgmt`, `cli`, `wac` |
| [`common/remote/`](common/remote/) | Anderen Server verwalten: Befehle, Dateien und Root-Rechte über SSH (`remote.h`, GUI-frei), Computerauswahl und Kennwortfragen (`connect.h`), mit Test (`test_remote`) | alle Konsolen außer AD und Exchange |
| [`common/sysrun/`](common/sysrun/) | Befehle als Benutzer oder root ausführen | `inetmgr`, `ias`, `printmgr` |
| [`common/ui/wizard03.h`](common/ui/wizard03.h) | Bausteine für Fenster und Assistenten im Stil von Server 2003: Kopfleiste, Verweise, Überschriften, laufender Balken | `srvcfg`, `dcpromo` |
| [`common/exchange/`](common/exchange/) | Exchange-Daten im AD: Proxyadressen (`SMTP:`, `XMPP:`), Empfängerrichtlinien samt Adressvorlagen, virtuelle IM-Server -- GUI-frei, header-only | `exadmin`, `dsadmin` |
| [`common/edition/`](common/edition/) | Versionsschalter Windows 2000 bis Server 2025 (`/etc/ice2k/edition`) -- header-only, mit Test | `logon`, `dnsmgr`, `srvcfg`, `dcpromo` |
| [`common/svcprobe/`](common/svcprobe/) | Prüfung, ob der verwaltete Dienst läuft, samt einheitlichem Meldungstext (`svcprobe`); Rückfrage "installieren?" bzw. "starten?", wenn er fehlt oder steht (`svcprompt`) | `dnsmgr`, `dhcpmgr`, `compmgmt`, `rras` |

Alle Programme teilen sich denselben Grundaufbau:
- Admin Center: Dienste, Ereignisse, geplante Aufgaben und Updates mit echtem
  systemd; Verhalten nach Cockpit-Updates (geprüft mit Cockpit 314)
- **FOX-Toolkit** für die GUI (Fenster/Menü/Toolbar/Baum-/Listenansicht
  im MMC-Look, Original-Icons aus `mmc/devmgmt`)
- **Root-Rechte via `i2ksudo`** (GUI-Passwortabfrage im Win2k-Stil, wie
  bei `sysdm`/`timedate` im ice2k-Repo) -- keine der GUIs läuft selbst
  als root, nur einzelne privilegierte Dateizugriffe/Befehle
- Root-Rechte werden beim Programmstart einmal angefragt; dank
  sudo-Timestamp-Caching reicht das i. d. R. für die ganze Sitzung
- **Hinweis, wenn der verwaltete Dienst nicht läuft**: Die Programme
  arbeiten über Konfigurationsdateien und Kommandozeilenwerkzeuge, die
  auch bei gestopptem Dienst noch Daten liefern. Damit die Anzeige nicht
  stillschweigend einen Zustand zeigt, den der Dienst gar nicht kennt,
  prüfen sie ihn aktiv (BIND über `rndc status`, Kea, Samba und der
  Verzeichnisdienst über ihre Unit bzw. eine LDAP-Abfrage) und melden
  den Ausfall in der Statuszeile. Dabei unterscheiden sie "nicht
  installiert" (bieten `apt-get install` an) und "installiert, aber
  gestoppt/fehlgeschlagen/maskiert" (bieten `systemctl enable --now`
  an) -- einmal pro Sitzung, "Aktualisieren" fragt erneut. DNS: BIND
  bzw. im Win2000-kompatiblen AD-Modus `samba-ad-dc`; DHCP: Kea;
  Computerverwaltung: `smbd` bzw. `samba-ad-dc` (bei den
  Samba-Ansichten); Routing und RAS: der Dienst des eingerichteten
  VPN-Servers, dazu fehlende Pakete (`wireguard-tools`, `openvpn`,
  strongSwan, `nftables`) beim Einrichten

## Texte und Symbole des Originals

Wo es geht, sind Beschriftungen, Meldungen, Dialogaufbau und Symbole
wortgleich aus den Ressourcen der deutschen Windows-2000-Server-DLLs
(SP4) übernommen -- etwa `dsprop.dll`, `mprsnap.dll`, `dmdskres.dll`,
`certmmc.dll`, `dfsgui.dll`, `domadmin.dll`, `els.dll`, `srvwiz.dll`, `exadmin.dll` (Exchange 2000).
Für die Programme ab Server 2008 stammen sie aus Windows Server 2008 R2
(`ServerManager.msc`, `CluAdmin.msc`, `dhcpsnap.dll` und weitere).
Die jeweilige README eines Programms nennt, was woher stammt, und wo
eigene Beschriftungen stehen, weil die passende Datei nicht vorlag. Die
DLLs selbst liegen **nicht** im Repository; übernommen sind nur einzelne
Texte und Symbole.

Unter [`docs/`](docs/) liegen Bildschirmfotos einiger Programme.

## Bauen

```sh
cd dnsmgr && make && ./dnsmgr
cd dhcpmgr && make && ./dhcpmgr
cd compmgmt && make && ./compmgmt
cd dcpromo && make && ./dcpromo
cd dsadmin && make && ./dsadmin
cd termsvc && make && ./termsvc
cd services && make && ./services
cd secpol && make && ./secpol --domain
cd gpmc && make && ./gpmc
cd rras && make && ./rras
cd srvcfg && make && ./srvcfg
cd servermgr && make && ./servermgr
cd eventvwr && make && ./eventvwr
cd dfs && make && ./dfs
cd fsrm && make && ./fsrm
cd ntbackup && make && ./ntbackup
cd dssite && make && ./dssite
cd certsrv && make && ./certsrv
cd domadmin && make && ./domadmin
# separat: cd adfs && make && sudo make install
cd diskmgmt && make && ./diskmgmt
cd exadmin && make && ./exadmin
cd tsadmin && make && ./tsadmin
cd remoteapp && make && ./remoteapp
cd inetmgr && make && ./inetmgr
cd ias && make && ./ias
cd printmgr && make && ./printmgr
cd perfmon && make && ./perfmon
cd logon && make && ./ice2k-logon --demo
```

Voraussetzung: ein ice2k-Debian-13-System (stellt `fox-config`,
`reswrap` und `i2ksudo` bereit). Zur Laufzeit braucht jedes Programm die
Werkzeuge seines Backends; die wichtigsten Pakete:

| Programm | Pakete |
|---|---|
| ipamgr | `python3`, `python3-ipalib`, `python3-ipaclient`, `python3-gssapi`, `krb5-user`; separat: eingerichteter FreeIPA-Server und Client |
| adfs | `python3`, `openssl`, `ca-certificates`; separat: Keycloak mit PostgreSQL |
| servermgr | `python3`, `apt`, `dpkg`, `bind9-dnsutils` (IPAM); Änderungen über i2ksudo |
| dsadmin, secpol, gpmc, domadmin, dssite, dcpromo | `samba`, `ldb-tools`, `ldap-utils` |
| dnsmgr | `bind9`, `bind9-utils` |
| dhcpmgr | `kea-dhcp4-server` |
| diskmgmt, compmgmt | `parted`, `util-linux`, `lvm2`, `e2fsprogs`, `dosfstools` (optional `xfsprogs`, `btrfs-progs`, `ntfs-3g`) |
| rras | `iproute2`, `nftables`, `wireguard-tools` (optional `openvpn`, `strongswan`), `openssl` |
| certsrv | `openssl` |
| exadmin | `prosody`, `lua-ldap`, `postfix`, `dovecot-imapd`, `dovecot-pop3d`, `dovecot-lmtpd`, `dovecot-ldap`, `ldap-utils`, `ldb-tools`, `openssl` |
| dfs | `samba`, für die Replikation `syncthing`, für mehrere Server `openssh-client` |
| fsrm | `python3`, `samba`; für harte Grenzen `btrfs-progs` bzw. `quota` und `e2fsprogs` |
| ntbackup | `restic` (am besten ab 0.17), `python3`; für ASR `rear`, für Windows-Freigaben `cifs-utils` |
| termsvc, tsadmin | `xrdp`, `iproute2` |
| inetmgr | `apache2`, `openssl` (optional `libapache2-mod-authnz-external`, `pwauth`); für FTP `proftpd-core`, `proftpd-mod-crypto`, `proftpd-mod-vroot` |
| ias | `freeradius`, `openssl`; für Domänenkonten `winbind`, `libpam-winbind`, `libnss-winbind` |
| printmgr | `cups`, `cups-client`, `cups-filters`, für Windows-Freigaben `samba`; zum Bauen `libcups2-dev` |
| remoteapp | `git`, `iproute2`; alles Weitere holt die Einrichtung |
| logon | `lightdm`, `polkitd`, `liblightdm-gobject-dev` (zum Bauen); für die Original-Banner `icoutils`, `imagemagick` |

Startmenü: [`menu/`](menu/) enthält für jedes Programm eine
`.desktop`-Datei samt Symbol des Originals (Kategorie
`X-Ice2k-AdminTools`); ice2k zeigt sie unter "Programme > Verwaltung"
(englisch/deutsch nach Sitzungssprache). Bei "make install" der
Programme: `sudo make -C menu install`; die Pakete bringen sie mit.

Debian-Pakete (je Programm ein `ice2k-<programm>`, dazu das Metapaket
`ice2k-server-tools`) und den Index für ein eigenes APT-Repository baut
`packaging/build-debs.sh -r` -- siehe [`packaging/README.md`](packaging/README.md).

Die Unit-Tests der GUI-freien Kerne laufen ohne Oberfläche, z.B.
`cd common/disk && g++ -std=c++17 test_diskcore.cpp diskcore.cpp diskops.cpp -o test_diskcore && ./test_diskcore`.
