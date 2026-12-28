# dnsmgr -- DNS-Manager für ice2k

Ein Nachbau des Windows-2000-DNS-Manager-Snapins (MMC) für
[ice2k](https://github.com/comdlg32/ice2k), gebaut mit demselben
FOX-Toolkit-Muster wie `mmc/devmgmt` im ice2k-Repo.

![DNS-Manager im Win2k-Look](../docs/dnsmgr/screenshots/screenshot-demo-geschrieben.png)

## Funktionsumfang
- Fenster/Menü/Toolbar im MMC-Look, mit Original-Icons aus `mmc/devmgmt`
- Baumansicht: DNS -> Hostname -> Forward-/Reverse-Lookupzonen -> Zonen
- Record-Typ-Bezeichnungen exakt wie im Original ("Autoritätsursprung",
  "Namenserver", "Host", "Alias", "Mailaustausch", "Zeiger" -- ohne
  technische Abkürzungen in Klammern)
- Liest echte BIND9-Zonen aus `/etc/bind/named.conf.local` + Zonendateien
  (SOA, NS, A, CNAME, MX, PTR)
- Root-Rechte beim Start über `i2ksudo` (GUI-Passwortabfrage im
  Win2k-Look, wie bei `sysdm`/`timedate` im ice2k-Repo). Dank
  sudo-Timestamp-Caching i. d. R. nur einmal pro Sitzung nötig.
- Legt automatisch eine Demo-Zone `zwiebelchen.org` unter `/etc/bind/`
  an, falls `named.conf.local` fehlt oder keine Zone enthält
- **Zonen-Assistent** ("Neue Zone..."): Auswahl Forward-/
  Reverse-Lookupzone mit Live-Vorschau des berechneten
  `in-addr.arpa`-Namens, Button "Fertig stellen" wie im Original
- **Neuer-Host-, Neuer-Alias- (CNAME), Neuer-Mailserver- (MX) und
  Neuer-Zeiger-Dialog (PTR)**: legen Einträge per "... hinzufügen"
  sofort an und bleiben für weitere offen (mit Erfolgsmeldung,
  Felder-Reset), "Fertig stellen" schließt sie -- genauso wie im
  Original-Assistenten. Beim PTR-Dialog wird das Netzwerk-Präfix aus
  dem Zonennamen berechnet und vorangestellt, es muss nur noch das
  letzte Oktett eingegeben werden.
- **"Andere neue Datensätze..."**: Typauswahl-Dialog für Namenserver
  (NS), Text (TXT), Dienst (SRV) und IPv6-Host (AAAA), danach klassisches
  OK/Abbrechen (wie im Original -- nur der Host-Assistent legt mehrere
  nacheinander an)
- Kontextmenüs wie im Original:
  - Rechtsklick auf "Forward-/Reverse-Lookupzonen" -> **Neue Zone...** /
    **Aktualisieren**
  - Rechtsklick auf eine Forward-Zone -> **Neuer Host (A)...** / **Neuer
    Alias (CNAME)...** / **Neuer Mailserver (MX)...** / **Andere neue
    Datensätze...** / **Aktualisieren** / **Eigenschaften** / **Löschen**
  - Rechtsklick auf eine Reverse-Zone -> **Neuer Zeiger (PTR)...** /
    **Andere neue Datensätze...** / **Aktualisieren** / **Eigenschaften**
    / **Löschen**
  - Rechtsklick auf einen Eintrag in der Listenansicht -> **Eigenschaften**
    (alle Typen außer SOA) / **Löschen**
- **Eigenschaften-Dialoge** für alle Record-Typen außer SOA (auch für
  Mehrfeld-Typen wie MX und SRV, mit automatischem Auftrennen/
  Zusammensetzen der Anzeigewerte)
- **Zonen-Eigenschaften**: zeigen Zonenname/-typ/-datei und die rohen
  SOA-Werte (Serial/Refresh/Retry/Expire/Minimum); bei Reverse-Zonen
  zusätzlich die berechnete Netzwerk-ID (z.B. `10.10.10.0/24`)
- Toolbar "Löschen"/"Eigenschaften" wirken auf den markierten Eintrag
- Doppelklick auf einen Host-(A)-Eintrag öffnet den Eigenschaften-Dialog;
  IP-Änderungen werden in die Zonendatei geschrieben, `rndc reload`

Alle privilegierten Schreib-/Löschaktionen laufen über `i2ksudo`
(den Runner bekommt `dnscore` übergeben) -- es läuft nie die
komplette GUI als root, nur die einzelnen Dateizugriffe.


## Unterdomänen, Delegierungen, Alterung

- **Neue Domäne** und **Neue Delegierung** (mit Adressen der Namenserver)
  in Datei- und AD-Zonen; Unterdomänen stehen als Ordner im Baum und lassen
  sich samt Inhalt löschen. Die von Active Directory benötigten
  (`_tcp`, `_sites`, `DomainDnsZones` ...) sind geschützt.
- **Neu laden** und **Serverdatendatei(en) aktualisieren** über `rndc`.
- **Alterung/Aufräumvorgang** je AD-Zone oder für alle: Samba räumt nur auf,
  wenn `dns zone scavenging = yes` in der `smb.conf` steht; das Programm
  bietet an, es einzutragen. `_msdcs` nimmt Samba davon aus.
- **Filter** (Menü "Ansicht"): nur Namen mit einem bestimmten Anfang oder
  Bestandteil zeigen.

## Weiterleitungen, sekundäre Zonen, Stubzonen

Der Funktionsumfang richtet sich nach dem Versionsschalter
[`common/edition/`](../common/edition/) (`/etc/ice2k/edition`, `tools=`
bzw. `windows=`):

| | Windows 2000 | ab Server 2003 |
|---|---|---|
| Rechtsklick auf den Server → **Eigenschaften** → *Weiterleitungen* | eine Liste für alles | je DNS-Domäne eine Liste (**bedingte Weiterleitung**), "Alle anderen DNS-Domänen" |
| **Neue Zone** | AD-integriert, Primär, Sekundär | Primär, Sekundär, **Stubzone**; "Zone in Active Directory speichern" |
| Replikation einer AD-Zone | Domäne | Domäne oder **Gesamtstruktur**, sichtbar in den Zoneneigenschaften |

![Bedingte Weiterleitung](../docs/dnsmgr/screenshots/srv03-weiterleitungen.png)

- Weiterleitungen stehen in `named.conf.options` (`forwarders`,
  `forward`), bedingte als `type forward` in `named.conf.local`. Auf
  einem Domänencontroller im Windows-2000-kompatiblen Modus gibt Sambas
  DNS-Server fremde Anfragen an BIND weiter, sie gelten dort also auch.
- Interne Namen hinter einer bedingten Weiterleitung oder Stubzone
  würden an `dnssec-validation auto` scheitern (SERVFAIL). Der
  DNS-Manager führt sie deshalb in `validate-except`; eigene Einträge
  dort bleiben stehen.
- Vor jeder Übernahme prüft `named-checkconf` die Konfiguration. Lehnt
  es ab, wird der alte Stand wiederhergestellt.
- Kopien (sekundär, Stub) sind nur lesbar; "Übertragung vom Master" holt
  sie neu, die Masterserver stehen in den Zoneneigenschaften.

## Aufbau

`dnsmgr.cpp` ist nur die FOX-Oberfläche. Alles, was BIND und Samba
betrifft, steht ohne FOX in `dnscore.cpp`; root-Zugriffe laufen über
einen übergebenen Runner. `make test` prüft den Kern ohne BIND und ohne
root.

## Active Directory-integrierte Zonen

Auf einem Domänencontroller liegt die AD-Zone nicht in einer Zonendatei,
sondern in der Samba-Datenbank -- im Windows-2000-kompatiblen Modus
bedient sie Sambas eigener DNS-Server, im modernen Modus BIND über DLZ.
dnsmgr zeigt diese Zonen deshalb zusätzlich zu den Dateizonen aus
`named.conf.local` an und verwaltet sie über `samba-tool dns` (als root
mit dem Maschinenkonto, `-P`, ohne Kennwortabfrage):

- Anzeige aller Einträge samt SOA, Namenserver, Hosts, Mailaustausch,
  Diensten. Unterdomänen wie `_tcp`, `_sites`, `DomainDnsZones` stehen
  wie im Original als Ordner im Baum (jede Ebene wird erst beim Öffnen
  geladen); ein Doppelklick auf eine Unterdomäne in der Liste öffnet sie.
- Hosts, Aliasse, Mailaustausch, Zeiger und die übrigen Typen anlegen
  -- dieselben Dialoge wie bei Dateizonen; ein PTR-Eintrag landet auf
  Wunsch in einer passenden AD-Reverse-Zone.
- Einträge aller Typen bearbeiten (`samba-tool dns update` tauscht alten
  und neuen Wert in einem Schritt) und löschen. Neue Einträge landen in
  der gerade gewählten Unterdomäne.
- Neue Zonen schlägt dnsmgr auf einem Domänencontroller als
  AD-integrierte Zone vor (`zonecreate`), wie im Original. Die Domänenzone und
  `_msdcs.<Domäne>` lassen sich nicht löschen.
- Zoneneigenschaften zeigen "Active Directory-integriert" und die
  SOA-Werte aus der Datenbank.

**Windows-2000-kompatibler Modus:** Dort liegen die Zonen wie bei Windows 2000
in der Domäne selbst (`CN=MicrosoftDNS,CN=System`). `samba-tool dns` sucht nur
in den Partitionen von Windows Server 2003 und meldet
`WERR_DNS_ERROR_DS_UNAVAILABLE`. dnsmgr erkennt das und arbeitet dann mit
`legacydns.h`: Das Skript liest und schreibt die Einträge mit Sambas eigenen
Python-Modulen direkt in der Datenbank, in einer Transaktion und mit neuer
Seriennummer. Sambas DNS-Server antwortet sofort mit dem neuen Stand.

**Verdeckte Dateizonen:** Beantwortet Samba selbst Port 53, fragt es BIND nie
nach Namen, für die es zuständig ist. Eine Dateizone mit dem Namen der Domäne
oder darunter wäre wirkungslos; dnsmgr legt sie deshalb nicht an und bietet
an, vorhandene zu löschen.

**Fehler:** Übernimmt der laufende BIND eine Änderung nicht oder lassen sich
die AD-Zonen nicht lesen, zeigt dnsmgr die Meldung des Dienstes.

**Dienstprüfung passend zum Modus:** Im Windows-2000-kompatiblen Modus
beantwortet Sambas eigener DNS-Server die AD-Zonen; geprüft wird dann
`samba-ad-dc` (bzw. der laufende `samba`-Prozess), und ein gestopptes
BIND erscheint nur als Hinweis in der Statuszeile, weil es lediglich die
Dateizonen und die Weiterleitung betrifft. Im modernen Modus (DLZ) und
ohne Domänencontroller bleibt BIND der maßgebliche Dienst.

**Wichtig:** Früher schrieb dnsmgr eine Beispielzone nach
`/etc/bind/named.conf.local`, wenn die Datei kein `zone` enthielt -- auf
einem Domänencontroller im modernen Modus hätte das die DLZ-Einbindung
von Samba überschrieben. Heute wird die Beispielzone nur noch angelegt,
wenn die Datei gar nicht existiert und kein Domänencontroller vorhanden
ist; Beispieldaten im Speicher sind im Baum als "(Beispieldaten)"
gekennzeichnet.

## Bauen
Voraussetzung: ein ice2k-Debian-13-System (stellt `fox-config`, `reswrap`
und `i2ksudo` bereit, siehe [ice2k](https://github.com/comdlg32/ice2k)).

```sh
make
./dnsmgr
```

## Bekannte Grenzen / mögliche nächste Schritte
- "Neue Zone"/"Zone löschen" rufen `rndc reconfig` auf -- bei BIND9 mit
  AppArmor muss der Zonendatei-Ordner im `named`-Profil freigegeben sein.
- Zeiger (PTR) werden beim Anlegen und Ändern eines Hosts nur in
  klassischen `/24`-Reverse-Zonen (`c.b.a.in-addr.arpa`) mitgeführt; beim
  Löschen eines Hosts bleibt der Zeiger stehen.
- CNAME/MX-Zielhosts werden beim Speichern nicht auf Gültigkeit
  geprüft (keine FQDN-Validierung).
- Zonen-Eigenschaften sind nur eine Anzeige (SOA-Werte lassen sich noch
  nicht direkt darin bearbeiten).
- Kein Undo für Löschaktionen.
- Offen aus Windows 2000: Zonenübertragungen
  einschränken, Registerkarten "Schnittstellen", "Erweitert",
  "Hinweise auf das Stammverzeichnis".
- Sekundäre Zonen und Stubzonen lassen sich nicht in Active Directory
  speichern (kann Samba nicht); die Replikation einer bestehenden AD-Zone
  lässt sich nicht ändern.
- Eine Zeitbegrenzung je Weiterleitung wie im Original kennt BIND nicht.
