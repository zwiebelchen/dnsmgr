# gpmc -- Gruppenrichtlinienverwaltung

Nachbau der "Gruppenrichtlinien-Verwaltungskonsole" (GPMC), die Microsoft für
Windows Server 2003 nachreichte und die seit 2008 zum System gehört. Gleiche
Quelle wie [`dsadmin`](../dsadmin/README.md) (Fenster in `../dsadmin/gpmc.h`), weil beide
denselben Editor benutzen.

| Bereich | Umfang |
|---|---|
| Baum | Domäne, Organisationseinheiten mit ihren Verknüpfungen, Gruppenrichtlinienobjekte, Standorte |
| Verknüpfungen | anlegen, löschen, aktivieren, erzwingen, Reihenfolge; Vererbung deaktivieren |
| Gruppenrichtlinienvererbung | alle wirksamen Objekte eines Containers in der Reihenfolge ihres Vorrangs |
| Bereich | wo ein Objekt verknüpft ist; Sicherheitsfilterung |
| Details | Besitzer, Zeiten, Versionen, Objektstatus |
| Einstellungen | alles, was im Objekt festgelegt ist, auch als HTML-Bericht |
| Delegierung | am Objekt: Lesen, Bearbeiten, Vollzugriff je Konto; an Domäne, OU und Standort: wer Verknüpfungen ändern darf |
| WMI-Filter | anlegen, bearbeiten, löschen, einem Objekt zuweisen |
| Gruppenrichtlinienmodellierung | berechnet für Benutzer, Computer und Standort, welche Objekte und Einstellungen gelten, mit Grund der Ablehnung |
| Objekte | anlegen, bearbeiten, umbenennen, kopieren, sichern, wiederherstellen, Einstellungen importieren, löschen |

## Sicherungen

Vorgabe `/var/lib/ice2k/gpo-sicherung`, je Sicherung ein Ordner `<Zeit>_<GUID>`:

- `gpo.txt`: Name, eindeutige ID, Zeit, Beschreibung
- `sysvol/`: die Dateien samt Rechten (NT-ACL als erweiterte Attribute)
- `ad.ldif`: das Objekt im Verzeichnis samt verteilter Software und Berechtigungen

Ein gelöschtes Objekt entsteht mit derselben ID neu, Verknüpfungen aber nicht.
Die Version wird immer erhöht, damit Clients das Objekt neu lesen. Das Format ist
nicht mit dem des Originals austauschbar. Kern: `common/ad/gpobackup.h` (mit Test).

## Sicherheitsfilterung

"Entfernen" entzieht nur das Recht "Gruppenrichtlinie übernehmen". Das Leserecht
bleibt, weil seit dem Update MS16-072 der Computer die Richtlinien des Benutzers
lädt. Danach gleicht `samba-tool ntacl sysvolreset` die Rechte im SYSVOL an.

## Modellierung

Berücksichtigt Vererbung, Erzwingen, Standort, Objektstatus, Sicherheitsfilterung
(auch Verweigern), Leserecht des Computers und Loopbackverarbeitung. WMI-Filter
gelten als erfüllt, denn auswerten kann sie nur der Computer selbst. Linux-Clients
mit `samba-gpupdate` beachten sie nicht. Kern: `common/ad/wmifilter.h` (mit Test)
und `dsadmin/gpmcmodel.h`.

## Was fehlt

- Gruppenrichtlinienergebnisse, also das tatsächliche Ergebnis eines Clients: Das
  Original fragt ihn über WMI ab. Auf dem Client geht `gpresult /h`.
- Modellierung für eine OU statt eines Kontos und mit gedachten Gruppen; Suche,
  Starter-GPOs (2008)
- Sicherungen aus anderen Domänen (Migrationstabellen), Sicherungen einzeln löschen
- GPOs an Standorten in der Anzeige der Vererbung

Geprüft gegen Samba-AD 4.19: sichern, in vorhandene, gelöschte und halb gelöschte
Objekte wiederherstellen, kopieren, filtern (`samba-tool gpo aclcheck` ohne Befund),
Verknüpfungen, Vererbung, Bericht, Delegierung (Anmeldung als berechtigter Benutzer),
WMI-Filter, Modellierung samt Loopback. Nicht geprüft: Wirkung auf echten Windows-Clients.


## privacyIDEA-Pilot / privacyIDEA pilot

Das vorhandene GPO-Startskript-Frontend kann das von `adfs` exportierte,
rechnerspezifische **GPO-MSI-Pilot (.cmd)** übernehmen. Neues unverknüpftes
GPO anlegen, Computer → Windows-Einstellungen → Skripts → Starten →
Hinzufügen → Durchsuchen, Datei in SYSVOL kopieren lassen; keine Parameter.
Nur isolierte Pilot-OU verknüpfen, niemals Domänenstamm oder DCs. Signierter
MSI, SHA-256 und optionaler Credential Provider (Filter aus) vorbereitet in
adfs. Keine automatische Verknüpfung oder MFA-Erzwingung. Siehe
[adfs-README](../adfs/README.md).

English: create an unlinked GPO, use Computer Configuration / Windows Settings /
Scripts / Startup / Add / Browse to copy the generated pilot CMD to SYSVOL,
no parameters. Link only to an isolated test OU. No domain-wide installation,
automatic GPO linking or enforced MFA; see the linked adfs instructions.
