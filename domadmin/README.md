# domadmin -- Active Directory-Domänen und -Vertrauensstellungen

Nachbau des gleichnamigen Snap-Ins aus Windows 2000 Server.

## Aufbau

Links "Active Directory-Domänen und -Vertrauensstellungen" mit der
Domäne darunter, rechts die Liste mit Name und Typ. Das Kontextmenü der
Wurzel bietet "Betriebsmaster..." und "Eigenschaften" (UPN-Suffixe), das
der Domäne "Verwalten" (startet dsadmin) und "Eigenschaften".

## Was umgesetzt ist

- **Eigenschaften der Domäne**, Reiter "Allgemein": Domänenname
  (Windows NT 3.5x/4.0), Beschreibung (änderbar), Betriebsmodus.
- Reiter **"Vertrauensstellungen"**: "Domänen, denen diese Domäne
  vertraut" und "Domänen, die dieser Domäne vertrauen", je mit
  Hinzufügen, Bearbeiten und Entfernen. Bearbeiten zeigt Typ, Richtung
  und Transitivität, "Überprüfen" (`samba-tool domain trust validate`)
  und "Vertrauensstellung aufheben".
- **UPN-Suffixe**: alternative Suffixe hinzufügen und entfernen
  (Attribut `uPNSuffixes` an `CN=Partitions`). Sie erscheinen in dsadmin
  in der Auswahl beim Benutzeranmeldenamen, wie im Original.
- **Betriebsmaster**: zeigt den Domänennamen-Betriebsmaster
  (`samba-tool fsmo show`) und überträgt die Funktion
  (`samba-tool fsmo transfer --role=naming`).

## Abgleich mit dem Original

Texte und Dialoge stammen aus `domadmin.dll` (Wurzel, Spalten, Befehle
"Verwalten" und "Betriebsmaster...", UPN-Suffixe samt Meldungen, Dialog
"Betriebsmaster ändern" mit seinen Meldungen) und `dsprop.dll`
(Eigenschaftenseiten "Allgemein" und "Vertrauensstellungen", Dialoge
"Vertraute/Vertrauende Domäne hinzufügen", Eigenschaften einer
Vertrauensstellung, Anmeldung an der anderen Domäne). Die Symbole liegen
unter `res/domadmin`. Beide DLLs (deutsch, Windows 2000 SP4) liegen
nicht im Repository.

## Abweichungen vom Original

- **Domänenmodus**: Samba kennt keinen gemischten Modus und setzt
  mindestens Funktionsebene 2003 voraus. Die Seite zeigt deshalb
  "Einheitlicher Modus" mit der tatsächlichen Funktionsebene;
  "Modus wechseln" ist gesperrt.
- **Vertrauensstellung hinzufügen**: Windows 2000 verlangt ein
  gemeinsames Vertrauenskennwort auf beiden Seiten. `samba-tool domain
  trust create` meldet sich stattdessen mit einem Administratorkonto der
  anderen Domäne an -- der Dialog fragt deshalb Benutzername und
  Kennwort ab (wie der Anmeldedialog des Originals, Dialog 334).
  Im Modus `tools=2k` werden externe Vertrauensstellungen angelegt, auch
  beidseitig: Samba kennt je Partner nur einen Eintrag, beide Richtungen
  nacheinander anzulegen wie im Original geht nicht.
- Ab `tools=srv03` kann im Dialog auch eine transitive Gesamtstruktur-Vertrauensstellung
  ausgewählt werden, wenn die lokale Domäne laut LDAP die Stammdomäne ist und
  die Gesamtstruktur mindestens auf Funktionsebene 2003 arbeitet.
  Der Partnername muss dann ebenfalls die DNS-Stammdomäne der anderen,
  eigenständigen Gesamtstruktur sein. Ein- und ausgehende sowie beidseitige
  Trusts werden mit `samba-tool domain trust create --type=forest
  --direction=... --create-location=both` eingerichtet. Beide Gesamtstrukturen
  müssen DNS-seitig erreichbar sein, die erforderlichen Funktionsebenen
  und Rechte unterstützen; Samba validiert die Verbindung beim Anlegen.
- Das Partnerkonto wird als UPN oder `NETBIOS\Benutzer` eingegeben; ein einfacher
  Benutzername wird als UPN der Partnerdomäne ergänzt. Der Kennworttransport
  erfolgt über eine temporäre Datei mit Modus 0600 (`-A`), die nach dem
  Befehl entfernt wird; keine Kennwörter in Prozessargumenten.
- Bei beidseitigen Trusts prüft die Konsole beide Seiten mit erneuter
  Anmeldung am Partner; bei ausgehenden Trusts lokal. Nur eingehende Trusts
  werden auf der Partnerseite geprüft. Das Entfernen arbeitet mit
  Administrator-Anmeldung gezielt auf beiden Seiten. Bei Fehlern den Zustand
  beider Partner kontrollieren (ein teilweiser Vorgang ist möglich).
- Für Forest Trusts zeigt „Namensräume prüfen...“ die Samba-Ausgabe von
  `domain trust namespaces --refresh=check` (keine Änderung). Manuelle
  Namenssuffix-Routing-Regeln und die Bereinigung verwaister Trust-Objekte
  sind noch nicht in der Oberfläche implementiert.
- Der Assistent erstellt keine untergeordneten AD-Domänen. Eine
  Gesamtstruktur-Vertrauensstellung ist kein Ersatz für mehrere Domänen
  innerhalb einer Gesamtstruktur. Die Unterstützung der Anwendungen
  (Kerberos, SMB, Gruppen und Zugriffskontrolle) ist separat zu testen.
  Geprüft am 30.12.2026 mit Samba 4.19 zwischen zwei Gesamtstrukturen
  (beidseitig, ein- und ausgehend) und extern mit einer Windows-2000-kompatiblen
  Domäne: SMB-Anmeldung mit Kerberos und NTLM in der erlaubten Richtung,
  Ablehnung in der anderen. Samba↔Windows noch nicht.
- Eigenheiten von `samba-tool`, die der Dialog einordnet (`trustcore.h`):
  Einseitige Gesamtstruktur-Trusts meldet es immer als Fehler
  (`netr_DsRGetForestTrustInformation`), obwohl sie funktionieren; maßgeblich
  ist die Prüfung auf der vertrauenden Seite. Nach dem Entfernen hält winbind
  den alten Kanal bis zum Neustart (`WERR_ACCOUNT_DISABLED`,
  `WERR_NO_SUCH_DOMAIN`); der Dialog bietet Neustart und Neuanlage an.
- Mehrere Domänen einer Gesamtstruktur werden angezeigt, soweit sie im
  Konfigurationsteil stehen; getestet ist nur die Einzeldomäne.
- "Verbindung mit Domänencontroller herstellen..." fehlt.

## Bauen

```sh
cd domadmin && make && ./domadmin
```

## AD-Schema und Funktionsebenen / AD schema and functional levels

Im Menü **Vorgang** (Aufbau nach `domadmin.dll` und `schmmgmt.dll` aus
Server 2008 R2):

- an der Domäne **Domänenfunktionsebene heraufstufen...**
- an der Wurzel **Gesamtstrukturfunktionsebene heraufstufen...**
- an der Wurzel **Active Directory vorbereiten (Adprep)...** (ab
  `tools=srv12`): Ebene des lokalen DC, Schema, Forest- und Domain-Prep mit
  Stand und zuständigem Server
- an der Wurzel **Active Directory-Schema**: alle Klassen und Attribute mit
  Eigenschaften und Suche, nur lesend

Keine beliebigen LDIF-Importe, OID-Erstellung oder Schema-Objektänderungen.

Der Schreibassistent ist auf den vorhandenen Versionsschalter und die
in Samba 4.25 verifizierten nativen Möglichkeiten begrenzt:

| Aktion | Ziele |
|---|---|
| Lokale DC-Fähigkeit, DFL und FFL | 2003, 2008, 2008 R2, 2012, 2012 R2, 2016, nur aufwärts |
| Schema-Upgrade | 2012 (56), 2012 R2 (69), 2016 (87), 2019 (88) |
| Forest-/Domain-Prep | 2012, 2012 R2, 2016, separat |

2000-/Mixed-Modus zuerst über dcpromo modernisieren. Keine Ebenen 2019,
2022 oder 2025 und kein Schema 2025 vortäuschen. Samba-4.25-Quellen:
`python/samba/netcmd/domain/level.py`, `schemaupgrade.py`,
`functional_prep.py`, `python/samba/schema.py`.

### Beispiel: auf 2016 anheben

1. Geprüfte AD-/SYSVOL-Sicherung (ntbackup) und einen getesteten
   Wiederherstellungsplan vorhalten, Kompatibilität der Anwendungen und
   aller DCs prüfen. Wartungsfenster; pro Schritt nur ein Administrator.
2. Auf jedem DC einzeln die gewünschte lokale DC-Fähigkeit auswählen.
   Ist sie schon eingestellt/veröffentlicht, ist keine Änderung nötig.
   Der Assistent sichert eine eindeutige normale smb.conf, prüft die
   Kandidatendatei mit testparm und startet ausschließlich den lokalen
   samba-ad-dc neu. Domänen- und Gesamtstrukturebene bleiben unverändert.
   Keine automatischen Änderungen entfernter DCs. Replikation abwarten.
3. Am Schema-Betriebsmaster Schema auf 2019 anheben (falls noch niedriger).
   Nach erfolgreicher Replikation Forest-Prep 2016 am Schema-Master,
   danach Domain-Prep 2016 am Infrastruktur-Master durchführen, jeweils
   als getrennte, nachprüfbare Aktion. Schon vollständige Vorbereitung
   wird nicht wiederholt.
4. Am PDC-Emulator die Domänenfunktionsebene auf 2016 anheben; erst
   danach am Domänennamen-Master die Gesamtstrukturebene auf 2016 anheben.
   Vor jeden Schritt und nach der Replikation den Status erneut prüfen.

Vorprüfung: Root, Samba ab 4.25, eine einzige Domäne in der
Gesamtstruktur, maximal 32 eindeutig identifizierte schreibbare DCs
(RODCs sind in diesem ersten Schreibworkflow ausdrücklich gesperrt),
aktuelle übereinstimmende AD-Ansichten aller DCs via Kerberos-geschützter
Maschinenkonto-Verbindung, DRS-JSON-Prüfung aller DCs und Partitionen,
lokaler `dbcheck --cross-ncs` ohne Reparatur, passende FSMO-Rolle,
Schema, Ebenen und erforderliche native Prep-Prüfungen. Nicht jedes
Netzwerk/AD-ACL ist damit automatisch als produktionsreif nachgewiesen.
Externe smb.conf-Includes/Registry-Konfiguration werden nicht bearbeitet.
Der Assistent verlangt eine bestätigte Sicherung und bindet jede Änderung an
den lokalen DC. Er prüft erneut, ob sich der Zustand seit der Vorprüfung geändert
hat, und führt genau eine native Aktion aus. Das kann Minuten dauern.
Nachkontrolle des lokalen Sollzustands, keine automatische Replikation
oder voreilige Erfolgsmeldung für entfernte DCs.

Bei Fehlern bleibt `/var/lib/samba/ice2k-adlevels-pending.json` erhalten;
keine weiteren Assistentenänderungen. Bei DC-Konfigurationsänderungen
liegt dort zusätzlich eine root-geschützte smb.conf-Sicherung mit
Zeitkennung. Dienst/AD-Zustand, Replikation und Sicherung prüfen;
Marker erst nach fachlicher Klärung entfernen, keinesfalls blind
wiederholen oder isoliert eine alte AD-Datenbank starten.
Keine automatische Rückstufung, FSMO-Übertragung oder Zurücksetzung.
Modelltests und Paket-Helferinstallation geprüft; Anzeige an
einem Samba-4.19-DC geprüft; Live-Abnahme der Änderungen mit Samba 4.25, mehreren DCs und Windows-Clients offen.

English: the **Vorgang** (Action) menu of domadmin raises the levels, runs
Adprep and opens the schema window.
View schema, classes/attributes, levels, DC features, preparation
revisions and FSMO owners. Native Samba 4.25 supports DC/domain/forest
levels up to 2016 and schema upgrades through 2019; no arbitrary schema
editing or downgrade. For a 2016 upgrade, verify backup and recovery,
raise each DC's local capability separately (only local smb.conf and
service restart; verify replication), upgrade schema to 2019 on schema
master, perform separate forest prep and domain prep on schema and
infrastructure masters, raise DFL at PDC, then FFL at naming master.
Every action requires a fresh preflight, typed DC hostname, confirmed
backup and local readback. Write workflow restricted to a healthy,
single-domain forest with up to 32 writable DCs visible with matching
metadata via sealed Kerberos machine authentication and DRS checks.
No RODCs, multi-domain writes, remote restarts, forced replication,
arbitrary LDIF import or rollback. Retain the pending marker and config
backup on failure until reviewed. Model and helper packaging tests
passed; GUI/live acceptance remains pending.
