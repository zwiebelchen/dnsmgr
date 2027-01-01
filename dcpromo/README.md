# dcpromo -- Assistent zum Installieren von Active Directory für ice2k

Ein Nachbau des Windows-2000-`dcpromo`-Assistenten für
[ice2k](https://github.com/comdlg32/ice2k). Gebaut mit demselben
FOX-Toolkit-Muster wie `dnsmgr`/`dhcpmgr`/`compmgmt`. Backend: **Samba
als AD-Domain-Controller** (`samba-tool domain provision`).

![Willkommen-Seite](../docs/dcpromo/screenshots/screenshot-willkommen.png)

## Umfang

Der Assistent legt eine neue Domäne in einer neuen Gesamtstruktur an.
Alternativ nimmt er den Server als **zusätzlichen schreibbaren
Domänencontroller** über Samba DRS in eine bestehende Domäne auf, auch in eine
Windows-2000-kompatible.
Neue Unterdomänen und weitere Domänen innerhalb einer Gesamtstruktur werden
nicht unterstützt. Gesamtstruktur-Vertrauensstellungen zwischen unabhängigen
Forests verwaltet [domadmin](../domadmin/README.md).

### Zusätzlichen DC einrichten

1. Einen frischen, eigenständigen Server mit eindeutiger kurzer Rechnerkennung
   (maximal 15 Zeichen), statischer IPv4-Adresse und eigenem FQDN vorbereiten.
   Der eigene FQDN muss auf diese lokale Adresse zeigen, nicht auf Loopback.
   Vorhandene Dateifreigaben werden nicht übernommen; bestehende AD- oder
   Mitgliedsserver sind nicht geeignet.
2. DNS auf einen funktionierenden DC der Zieldomäne einstellen, die Zeit
   synchronisieren und eine geprüfte Sicherung der Domäne erstellen. Die
   Zieldomäne braucht AD-integriertes DNS. Ein isoliertes Test-/Wartungsfenster vorsehen.
3. In `dcpromo` (ab `tools=srv03` auf der DC-Typseite, sonst auf der ersten
   Seite) **Bestehender Domäne beitreten...** wählen. Die Seiten fragen Konto,
   Kennwort und Domäne ab, dann den Quell-DC (Vorschlag aus dem DNS) und ab
   2008 den schreibgeschützten Typ (RODC). Das Kennwort wird über
   eine temporäre Datei mit Modus 0600 übergeben, nicht in der Prozessliste.
4. Die Prüfung kontrolliert die lokale IPv4-Auflösung, den Standalone-Status,
   den Quell-DC und einen eindeutigen AD-Computernamen. Danach sichert sie
   `smb.conf`, führt `samba-tool domain join ... DC --dns-backend=BIND9_DLZ`
   aus und richtet BIND, Kerberos, NTP und die Samba-Dienste ein.
   Der bestehende AD-DNS-Resolver bleibt vorerst bestehen. Den ersten Abgleich
   stößt er in beide Richtungen selbst an: Der Quell-DC stellt erst Tickets für
   den neuen aus, wenn er dessen SPNs kennt.
5. Protokoll und Replikation an **beiden** DCs prüfen:
   `samba-tool drs showrepl`, `samba-tool drs showrepl --summary` und
   `samba-tool dbcheck`. Die neue lokale DNS-Zone, SRV-Records, Kerberos
   und Anmeldung müssen separat geprüft werden.

**Wichtig:** AD-Datenbank und AD-integrierte DNS-Partitionen können über DRS
repliziert werden. Samba besitzt aber keine automatische DFS-R-/FRS-
SYSVOL-Replikation. Über **SYSVOL verwalten...** auf der Statusseite
(paketiert als `ice2k-sysvol`) lässt sich die einseitige Datei-Synchronisation
vom PDC-Emulator einschließlich ACLs einrichten. Siehe
[`sysvol/README.md`](../sysvol/README.md) für Quellfreigabe, SSH-Schlüssel,
Vorschau, Timer, Konfliktschutz und Recovery. Ohne erfolgreiche Übernahme
und Zwei-DC-/Client-Prüfung ist der DC nicht für den produktiven Client-Betrieb
freizugeben. Geprüft am 30.12.2026 mit zwei Samba-Servern (4.19, Funktionsebenen 2000 und 2003) in einer Testumgebung
ohne echtes systemd; Windows-Clients stehen noch aus.

**Windows-2000-kompatible Domäne** (Funktionsebene 2000, am Quell-DC erkannt):
`--dns-backend=SAMBA_INTERNAL`, BIND auf Port 5353, dieselben Ausnahmen für
Windows-2000-Clients wie beim ersten DC. `samba-tool domain join` lässt auf
dieser Ebene `msDS-hasMasterNCs` und `msDS-Behavior-Version` weg; der Assistent
trägt sie nach, sonst zeigt `drs showrepl` nichts an und die Domäne ließe sich
später nicht heraufstufen. **Windows-2000-Kompatibilität aufheben** ist
gesperrt, solange es weitere DCs gibt.

**Virtuelle Netzwerkkarten:** Ohne Vorgabe trägt Samba auch die Adressen von
`virbr0`, `docker0` usw. ins DNS ein, auf VM-Hosts mitunter nur diese
(`192.168.122.1`). Clients finden den DC dann nicht. `dcpromo` setzt deshalb
`--host-ip` und `interfaces` in `smb.conf`, sobald solche Karten vorhanden
sind (`vmbr0`, `br0` gelten als echte Karten). Auf einem bestehenden DC bietet
die Statusseite die Berichtigung samt Löschen der falschen Einträge an. Im
Windows-2000-Modus kommt `bind interfaces only = yes` dazu: Sambas DNS-Server
scheiterte sonst an libvirts dnsmasq auf 192.168.122.1:53 und `samba-ad-dc`
startete gar nicht.

Bei einem abgebrochenen oder teilweise erfolgreichen Beitritt bleiben
die Daten, die Sicherung und der Marker
`/var/lib/samba/ice2k-replica-join` erhalten. Nicht blind erneut beitreten,
Daten löschen oder den Zustand per VM-Snapshot zurückdrehen. Erst die
AD-Metadaten an den Partner-DCs und lokale Dienste prüfen; falls nötig
regulär mit `samba-tool domain demote` und anschließendem kontrolliertem
Neuaufsetzen arbeiten. Der folgende Assistent ist ausschließlich für nachweisbar
gesund beigetretene zusätzliche DCs vorgesehen.

Ebenfalls weggelassen: individuelle Pfade für Datenbank/Protokolldatei/
SYSVOL (Windows-NTFS-Pfade wie `C:\WINNT\NTDS` ergeben unter Linux
keinen Sinn -- Samba nutzt seine eigenen sinnvollen Standardpfade) und
ein separates DSRM-Kennwort (Samba hat kein echtes Äquivalent zum
Verzeichnisdienste-Wiederherstellungsmodus).

## Zusätzlichen DC regulär herabstufen

Nur für einen mit diesem Assistenten beigetretenen schreibbaren Samba-DC mit
ursprünglicher Standalone-Konfiguration in einer Gesamtstruktur
mit genau einer Domäne. Kein letzter DC, kein RODC, kein ausgefallener DC
(dafür der nächste Abschnitt), keine automatische Umwandlung zum Mitgliedsserver.

1. Im Wartungsfenster externe, getestete AD-Sicherung und lokale Anmeldung
   sicherstellen. Alle FSMO-Rollen müssen auf anderen DCs liegen.
   Einen gesunden verbleibenden schreibbaren Global Catalog mit DNS, SYSVOL
   und NETLOGON prüfen; Replikation in beide Richtungen kontrollieren.
   DNS-Auflösung des lokalen Servers ausschließlich über die IPv4-Adresse
   dieses Partners konfigurieren. SYSVOL-Quelle und Timer auf dem zu
   entfernenden DC deaktivieren; gegebenenfalls PDC/Quelle, Empfänger und
   SSH-Schlüssel geordnet umstellen. Keine parallelen Verwaltungsänderungen.
2. Auf der Statusseite **Active Directory entfernen...** wählen. Der Assistent
   liest die verbleibenden Domänencontroller aus dem Verzeichnis. Konto,
   Kennwort und Partner angeben, in der Zusammenfassung **Nur prüfen**
   ankreuzen und das Protokoll lesen.
3. Den Assistenten ohne **Nur prüfen** noch einmal durchlaufen und die
   getestete Sicherung bestätigen.
4. Der Helfer repliziert alle AD- und DNS-Partitionen zum Partner, prüft
   erneut und führt regulär `samba-tool domain demote --server=...` aus.
   Er verifiziert am Partner die entfernten NTDS-Metadaten und das
   zurückgestufte Computerkonto. Das Computerkonto bleibt in AD.
   Lokale Samba- und BIND-Dienste werden gestoppt; die ursprüngliche
   Standalone-Konfiguration wird wiederhergestellt, nur die erzeugten
   DLZ-Einträge aus BIND entfernt. Andere BIND-Zonen bleiben bestehen.
5. Mit `samba-tool drs showrepl`, `samba-tool fsmo show`,
   `samba-tool ntacl sysvolcheck`, DNS-SRV, Client-Anmeldung und
   Gruppenrichtlinien auf dem verbleibenden DC prüfen. Auf dem ehemaligen
   DC PAM/NSS/Kerberos/NTP, lokale Anmeldung, Freigaben und DNS prüfen;
   nur die benötigten Standalone-Dienste bewusst wieder starten.

Der root-geschützte Ordner `/var/lib/samba/ice2k-demotion` enthält
`state.json`, Konfigurationskopien und unter `retired-data` die alten
AD-Daten. Er ist **kein konsistentes AD-Backup**. Persistente systemd-Sperren
verhindern den Wiederanlauf des alten DCs; bei einem unvollständigen Vorgang
(Pending-Marker) ist auch BIND gesperrt. Bei Fehlern den Zustand auf beiden
DCs prüfen, den Alt-DC bei Unsicherheit isolieren und nicht blind erneut
herabstufen oder die alte AD-Datenbank starten. Wiederverwendung des Hosts
erfordert kontrollierte Bereinigung oder Neuinstallation; kein automatischer
Domänenbeitritt. Geprüft am 30.12.2026 mit zwei Samba-Servern (4.19, Funktionsebenen 2000 und 2003) in einer Testumgebung ohne echtes systemd; Windows-Clients stehen noch aus.

## Ausgefallenen DC austragen

**Ausgefallenen DC austragen...** auf der Statusseite eines verbleibenden
schreibbaren DCs (`demotion/removedead.py`, auch direkt aufrufbar):

```
removedead.py list                       # andere DCs und ihre Rollen
removedead.py check --host dc02.example.org
removedead.py apply --host dc02.example.org --confirm-host dc02.example.org --verified-backup
```

- Weigert sich, solange der andere auf 389, 445, 88 oder 135 antwortet.
- Übernimmt seine Betriebsmasterrollen (`fsmo seize --force`). Scheitert das,
  wird nichts entfernt.
- `samba-tool domain demote --remove-other-dead-server`, danach Kontrolle von
  NTDS-Objekt, Computerkonto und DNS.
- Funktionsebene 2000: Samba (4.19) stürzt in `linked_attributes.c` ab, wenn es
  ein Computerkonto löscht, auf das ein Serverobjekt per `serverReference`
  zeigt. Der Helfer löst den Verweis vorher; das reguläre Herabstufen löscht
  aus demselben Grund das leere Serverobjekt.
- Beide Helfer löschen auch das BIND-Dienstkonto `dns-<Server>`. Bliebe es
  stehen, scheiterte ein Neubeitritt unter demselben Namen am SPN `DNS/<FQDN>`.

Geprüft am 30.12.2026 auf den Funktionsebenen 2000 und 2003, mit und ohne
Rollen auf dem ausgefallenen Server, samt Neubeitritt unter demselben Namen.
Ab Funktionsebene 2003 meldet `samba-tool dbcheck --cross-ncs` danach je
entferntem DC zwei verwaiste Verweise (`msDS-NC-Replica-Locations` der
DNS-Partitionen). Samba lässt sie auch beim regulären Herabstufen stehen; sie
stören nicht, `samba-tool dbcheck --cross-ncs --fix` entfernt sie.
Nicht geprüft: mehr als zwei DCs und ausgefallene RODCs.

## Der Kompromiss: Windows-2000-kompatibel vs. moderne AD-Integration

Windows 2000 selbst kannte das AD-integrierte DNS-Speichermodell
("DomainDnsZones"-Partition), das für die direkte BIND9-DLZ-
Integration nötig ist, noch nicht -- das kam erst mit Windows Server
2003. Der Assistent bietet deshalb zwei Wege an:

| | Windows-2000-kompatibel | Moderne AD-Integration |
|---|---|---|
| Funktionsebene | 2000 | 2003 |
| DNS-Backend | Sambas eigener Server (`SAMBA_INTERNAL`) | BIND9 via DLZ-Modul |
| Vorauswahl | nein | ja |
| Wer hat Port 53? | Samba (Pflicht für AD-Clients) | BIND9 |
| `dnsmgr`s andere Zonen | über `dns forwarder` (BIND9 auf Port 5353) | BIND9 bleibt alleiniger Port-53-Server |

Im Windows-2000-kompatiblen Modus beantwortet Samba alles unter dem Namen der
Domäne selbst. Einträge dafür gehören in die AD-Zone, nicht in eine Dateizone
gleichen Namens; `dnsmgr` achtet darauf.

Beide Wege wurden Ende-zu-Ende getestet und funktionieren
nebeneinander mit den von `dnsmgr` verwalteten Zonen.

## Active Directory entfernen

Genau wie im Original: `dcpromo` auf einem bestehenden Domänencontroller
noch einmal auszuführen bietet an, Active Directory wieder zu entfernen
und den Server zu einem eigenständigen Server zu machen. Ob es der letzte
Domänencontroller ist, liest der Assistent aus dem Verzeichnis. Gibt es weitere
schreibbare, stuft er den Server herab (voriger Abschnitt). Bleiben nur
schreibgeschützte übrig, lehnt er ab: Sie können die Domäne nicht weiterführen.
Beim letzten löst er die Domäne auf; bei Fehlern oder einem
Replikat-Beitrittsmarker sperrt er das.

Der Button **"Active Directory entfernen..."** auf der Status-Seite
warnt deutlich (alle Domänendaten gehen verloren, nicht rückgängig
machbar) und macht dann:
1. `samba-ad-dc`/`bind9` stoppen
2. AD-Datenbank entfernen (`/var/lib/samba/private`, `sysvol`,
   `bind-dns`)
3. Ursprüngliche `smb.conf`/`named.conf.local`/`named.conf.options`
   wiederherstellen (oder ersatzlos entfernen, falls es vorher keine
   gab)
4. `bind9`/`smbd`/`nmbd` neu starten, `samba-ad-dc` deaktivieren

Getestet: kompletter Zyklus (provisionieren -> entfernen) -- danach
ist `named.conf.local` byte-identisch mit dem ursprünglichen,
`dnsmgr`-verwalteten Zustand, und der Assistent zeigt beim nächsten
Start wieder die normale Willkommen-Seite.

## Migration: "Windows-2000-Kompatibilität aufheben"

Wurde die Domäne Windows-2000-kompatibel angelegt, lässt sich später
per Knopfdruck auf die moderne AD-Integration wechseln (**nicht
umgekehrt** -- dieser Schritt ist einseitig, wie im Original das
Anheben einer Funktionsebene):
1. `samba-tool domain level raise --domain-level=2003 --forest-level=2003`
2. `samba_upgradedns --dns-backend=BIND9_DLZ`
3. `smb.conf`: `dns forwarder` entfernen, `server services` ohne `dns`
4. BIND9 auf die DLZ-Integration umstellen (Port 53, Keytab, passendes
   `dlz_bind9_XX.so` für die installierte BIND-Version)

Der Assistent erkennt beim Start automatisch, ob schon eine Domäne
existiert (liest `smb.conf`), und zeigt dann eine Status-Seite mit
diesem Migrations-Knopf statt erneut zu provisionieren.

## Fehlende Pakete

Bevor provisioniert oder migriert wird, prüft der Assistent, ob
`samba`, `samba-common-bin`, `samba-ad-provision`,
`samba-dsdb-modules`, `samba-vfs-modules`, `winbind`,
`libpam-winbind`, `libnss-winbind` und `bind9` installiert sind. Fehlt etwas, fragt ein Dialog nach, ob es per
`apt-get` nachinstalliert werden soll -- nicht-interaktiv und mit
`--force-confold`, damit ein Konfigurationsdatei-Konflikt (z.B. bei
`named.conf.local`, das `dnsmgr` ja schon verwaltet) nicht hängen
bleibt, sondern die bestehende Datei automatisch behält.

## Zeitdienst

Ein Domänencontroller muss Zeitgeber sein. Windows-Clients holen ihre
Uhr beim DC, und Kerberos lässt nur fünf Minuten Abweichung zu --
darüber hinaus schlägt schon das Anfordern des Computer-Tokens fehl
(`SEC_E_TIME_SKEW`, 0x80090324). Auf dem Client sieht man davon nichts
Verwertbares: dort steht nur Userenv-Ereignis 1000, "Die Abfrage der
Liste der Gruppenrichtlinienobjekte ist fehlgeschlagen". Alles aus
Gruppenrichtlinien bleibt damit wirkungslos, und die Fehlersuche läuft
in eine völlig falsche Richtung. Genau so ist es in der Praxis
aufgetreten -- bei knapp zwei Stunden Versatz.

Der Assistent installiert deshalb `chrony` mit. `boot/zeitdienst`
(installiert als `/usr/lib/ice2k/dcpromo/zeitdienst`) schreibt
`/etc/chrony/conf.d/ice2k-ad.conf` mit `allow`, `ntpsigndsocket` und
`local stratum 10` und gibt der Gruppe `_chrony` Zugriff auf
`/var/lib/samba/ntp_signd`. Das Paket holt das auf bestehenden
Domänencontrollern nach.

Bis zum 1.1.2027 stand hier `ntpsec`. Das beantwortet mit `mssntp` gar
keine Anfrage ("Der Computer wurde nicht synchronisiert, da keine
Zeitdaten verfügbar waren"); `python3 boot/test_zeitdienst.py
SERVER 'COMPUTER$'` fragt als Windows-Client und prüft die Signatur.

## Legacy-Ausnahmen für Windows 2000

Im Windows-2000-kompatiblen Modus setzt der Assistent in `[global]`:

| Parameter | Wert | Grund |
|---|---|---|
| `server min protocol` | `NT1` | Windows 2000 kann nur SMB1 |
| `ntlm auth` | `ntlmv1-permitted` | kein NTLMv2 |
| `reject md5 clients` | `no` | Netlogon-Kanal nur mit MD5, kein AES |
| `server schannel require seal` | `no` | Windows 2000 verschlüsselt den Netlogon-Kanal nicht |

Die letzten beiden gehören zusammen -- beide stammen aus der Absicherung
gegen CVE-2022-38023. Fehlt nur `server schannel require seal = no`,
tritt der Client der Domäne zwar bei, kann danach aber **die Liste der
Gruppenrichtlinienobjekte nicht abfragen**. Auf dem Client sieht man
dann lediglich Userenv-Ereignis 1000, im Samba-Log
`dcesrv_netr_ServerAuthenticate3_check_downgrade`. Softwareinstallation,
Skripte und alles andere aus Gruppenrichtlinien bleiben wirkungslos,
ohne dass irgendwo ein passender Fehler auftaucht.

Achtung bei der Schreibweise: `server reject md5 schannel = no` ohne
Kontonamen ist **kein** gültiger globaler Parameter -- Samba meldet ihn
als "Unknown parameter" und ignoriert ihn stillschweigend. Global heißt
der Schalter `reject md5 clients`; die Form mit `:KONTONAME$` existiert
nur als Ausnahme für ein einzelnes Computerkonto.

Beim Heraufstufen auf die moderne AD-Integration werden alle vier
Parameter wieder entfernt: dort gibt es keine Windows-2000-Clients mehr,
und die Aufweichungen sollen nicht unbemerkt bestehen bleiben.

## DNS-Weiterleitung

Im Windows-2000-kompatiblen Modus weicht BIND9 auf Port 5353 aus und
Samba leitet mit `dns forwarder = 127.0.0.1:5353` alles dorthin weiter,
was nicht zur AD-Zone gehört. Damit BIND9 seinerseits nach außen kommt,
trägt der Assistent dort eine Weiterleitung ein: er liest den
DNS-Server, den das System vor der Heraufstufung benutzt hat (aus
`/etc/resolv.conf` bzw. dem vorher angelegten Backup, da
`/etc/resolv.conf` anschließend auf 127.0.0.1 zeigt) und schreibt ihn
als `forwarders { ... }; forward only;` in `named.conf.options`.

Ohne diesen Schritt löst BIND9 selbst ab den Root-Servern auf. Wo das
Netz das nicht zulässt, antwortet BIND9 auf alles Externe mit SERVFAIL
-- und weil Samba genau dorthin weiterleitet, steht der
Domänencontroller ohne funktionierendes Internet-DNS da, während die
AD-Zone selbst einwandfrei arbeitet. Genau so ist es in der Praxis
aufgetreten.

Steht in `named.conf.options` bereits eine `forwarders`-Anweisung,
bleibt sie unverändert -- sie gehört dem Nutzer, und eine zweite wäre
ein Syntaxfehler. Findet sich kein vorheriger DNS-Server, wird nichts
eingetragen und das Protokoll weist darauf hin. In der DLZ-Variante
passiert dasselbe, dort ist BIND9 der einzige DNS-Server und braucht
die Weiterleitung genauso.

## Windows Server 2003

Ab Version 2003 ([Versionsschalter](../README.md#versionsschalter)) folgt der
Assistent dem Original von 2003: Betriebssystemkompatibilität, Typ des
Domänencontrollers, Domänentyp, DNS-Name, NetBIOS-Name, Ordner, SYSVOL,
DNS-Registrierungsdiagnose, Berechtigungen, Kennwort, Zusammenfassung.

![Willkommen](../docs/dcpromo/screenshots/srv03-willkommen.png)
![DNS-Registrierungsdiagnose](../docs/dcpromo/screenshots/srv03-dns-diagnose.png)

- Bei einer Neuanlage entsteht eine Domäne mit Funktionsebene 2003 und BIND9-DLZ. Für
  Windows-2000-Clients (SMB1, NTLMv1) vorher `tools=2k` einstellen.
- Optionen, die Samba nicht kann oder die noch fehlen (untergeordnete
  Domäne, anonymer Lesezugriff), sind
  ausgegraut und begründet; die Ordner legt Samba fest.
- Statt des Kennworts für "Verzeichnisdienste wiederherstellen" fragt der
  Assistent das Administratorkennwort der neuen Domäne ab -- diesen Modus
  gibt es bei Samba nicht.

## Bauen
```sh
cd dcpromo
make
./dcpromo
```
Voraussetzung: `samba`, `samba-ad-provision`, `samba-dsdb-modules`,
`samba-vfs-modules`, `winbind`, `libpam-winbind`, `libnss-winbind` und
`bind9` installiert (fehlende installiert der Assistent nach).

## Anmeldung mit Domänenkonten am Server

Wie unter Windows 2000 können sich Domänenkonten am Domänencontroller
selbst anmelden (Anmeldebildschirm aus `logon/`, Konsole, SSH). Dafür
richtet der Assistent beim Heraufstufen ein:
- `winbind` in den Zeilen `passwd:` und `group:` von `/etc/nsswitch.conf`,
- die PAM-Profile `winbind` und `mkhomedir` (`pam-auth-update`),
- in `smb.conf`: `template shell = /bin/bash` (Sambas Vorgabe
  `/bin/false` beendet jede Sitzung sofort) und
  `template homedir = /home/%D/%U` -- getrennt von gleichnamigen lokalen
  Konten; `/home/<DOMÄNE>` legt der Assistent an.

Außerdem trägt er den eigenen Namen mit der echten Netzwerkadresse in
`/etc/hosts` ein (Debian setzt ihn bei der Installation auf
`127.0.1.1` -- dann meldet jede Domänenanmeldung "No logon servers")
und übernimmt Sambas `krb5.conf` nach `/etc/krb5.conf`. "Active
Directory entfernen" stellt beide Dateien wieder her.

Der Computername darf höchstens 15 Zeichen haben (NetBIOS); längere
lehnt der Assistent auf der ersten Seite ab, weil Samba sie sonst kürzt
und der DC unter dem gekürzten Namen im DNS steht.

Samba bindet als DC Kerberos, LDAP und DNS an die IP-Adressen, die beim
Start auf den Netzwerkkarten liegen. Mit DHCP und `allow-hotplug` (so
richtet der Debian-Installer die Karte ein) gilt das Netz für systemd
schon vor der ersten Adresse als "online" -- Samba lauschte dann nur auf
127.0.0.1, und nach jedem Neustart scheiterte jede Domänenanmeldung mit
"No logon servers", bis Samba von Hand neu gestartet wurde. Das Paket
`ice2k-dcpromo` (bzw. `make install`) bringt dafür mit (`boot/`):

- `ice2k-wait-own-ip` vor samba-ad-dc (Drop-in
  `samba-ad-dc.service.d/ice2k-wait-ip.conf`): wartet höchstens 90 s auf
  eine Netzwerkadresse und zieht den eigenen Eintrag in `/etc/hosts` auf
  die aktuelle Adresse nach -- bekommt der DC per DHCP eine andere
  Adresse als beim Heraufstufen, suchte winbind ihn sonst unter der
  alten. Die DNS-Einträge des DC aktualisiert Samba danach selbst
  (`samba_dnsupdate`);
- `ice2k-wait-dc` vor LightDM (Drop-in
  `lightdm.service.d/ice2k-wait-dc.conf`): der Anmeldebildschirm
  erscheint erst, wenn winbind die Domäne erreicht und der KDC auf der
  eigenen Adresse lauscht. Lauscht Samba dort nicht, obwohl die Adresse
  da ist, wird samba-ad-dc einmal neu gestartet.

Beide prüfen zuerst, ob der Rechner ein DC ist
(`/var/lib/samba/private/sam.ldb`), und tun sonst nichts -- sie wirken
also auch auf schon heraufgestuften DCs, sobald das Paket installiert
ist. Eine feste Adresse (statisch oder DHCP-Reservierung) ist für einen
DC trotzdem ratsam: Clients, die den DC per DNS suchen, sehen eine neue
Adresse erst nach Sambas DNS-Aktualisierung.

Die Seite mit den Domänennamen prüft vor dem Provisionieren, was
`samba-tool` sonst erst danach ablehnt: Der DNS-Name muss aus mindestens
zwei Teilen bestehen (z.B. `ad.beispiel.de`; ein einteiliger Name wie
`zwiebelchen` ergäbe als Realm denselben Namen wie die NetBIOS-Domäne --
"Realm must not be equal to short domain name"), die Teile nur
a-z/0-9/"-" enthalten; der NetBIOS-Name höchstens 15 Zeichen ohne
Punkte haben und sich vom Computernamen unterscheiden. Scheitert
`samba-tool domain provision` trotzdem, legt der Assistent die zuvor
gesicherte `smb.conf` und `/etc/hosts` zurück.

## Bekannte Grenzen
- Kein echtes Fortschritts-Streaming während `samba-tool domain
  provision` läuft (kann je nach System spürbar dauern) -- das
  Protokoll erscheint erst, wenn der Befehl fertig ist. Die GUI selbst
  blockiert währenddessen aber nicht mehr (läuft in einem
  Hintergrund-Thread) und zeigt eine hochzählende "Verstrichene
  Zeit"-Anzeige, damit klar ist, dass der Assistent noch lebt.
- Dienste-Neustart über `systemctl` -- auf Systemen ohne systemd
  (z.B. reine Testcontainer) muss man `bind9`/`samba-ad-dc` danach
  manuell starten.


## Schreibgeschützter Domänencontroller (RODC, ab 2008) / Read-only DC

Ab `tools=srv08` im bisherigen Beitrittsassistenten **Schreibgeschützter
Domänencontroller (RODC)** wählen. Der Quell-DC muss authentifiziert
schreibbar sein; der Assistent verlangt für diesen konservativen
Samba-BIND9-DLZ-Pfad mindestens 2008 für Gesamtstruktur, Domäne und
niedrigste DC-Funktionsebene. Keine automatische Anhebung. Kerberos,
DNS, Zeit und eindeutiger Rechnername müssen bereits funktionieren.
Optional vorhandenen AD-Standort angeben (vorher über dssite einrichten);
leer verwendet Sambas Standortwahl. Der Assistent prüft Standort und
Quelle vor Änderungen, nutzt `samba-tool domain join … RODC` und verifiziert
den realen lokalen Datenbanktyp. Der AD-Dienst bleibt bis zur
Konfigurationsprüfung gesperrt. SYSVOL und NETLOGON werden
schreibgeschützt konfiguriert; anschließend im vorhandenen sysvolmgr
als Empfänger vom PDC einrichten. Der bisherige AD-DNS bleibt als
Resolver erhalten. Keine lokale Linux-Domänenanmeldung eingerichtet.

Kennwortreplikationsrichtlinie (PRP) **auf dem schreibbaren DC** in
dsadmin → Domäne/Domain Controllers → Vorgang → RODC-Kennwortreplikation.
Die Verwaltungsprogramme dsadmin, gpmc, secpol, domadmin, dssite und
dnsmgr blockieren privilegierte lokale Verwaltung auf einem RODC.
Andere administrative Werkzeuge nicht für lokale AD-/SYSVOL-Änderungen
am RODC benutzen. Kein RODC-Demotion-/Staging-Assistent, keine delegierte
Filialadministration oder Kennwort-Vorabladung. Der bisherige
Beitritts-/Sicherungsmarker bleibt bestehen; bei Fehlern nicht blind
erneut beitreten. Keine behauptete vollständige Windows-RODC-Parität.

English: select **Read-only domain controller (RODC)** in the existing
join assistant (2008+ profile). This conservative BIND9-DLZ workflow
requires forest/domain/lowest DC level 2008+, a Kerberos-authenticated
writable source and an optional existing site. No automatic functional
level raise. Native Samba join, real local role verification and
read-only SYSVOL/NETLOGON before service start; use sysvolmgr as a PDC
receiver. The upstream AD resolver is retained. No local Linux domain
login setup. Manage PRP on a writable DC in dsadmin. Local privileged
directory/DNS policy consoles listed above are blocked on an RODC.
No RODC demotion, prestaging, delegated administration or password
preload. Model tests passed; full FOX build and real multi-DC/Windows
acceptance remain outstanding.
