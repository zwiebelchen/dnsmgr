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

## Was fehlt

- Gruppenrichtlinienergebnisse und -modellierung (auf dem Client: `gpresult /h`)
- Register "Delegierung", WMI-Filter, Suche, Starter-GPOs (2008)
- Sicherungen aus anderen Domänen (Migrationstabellen), Sicherungen einzeln löschen
- GPOs an Standorten in der Anzeige der Vererbung

Geprüft gegen Samba-AD 4.19: sichern, in vorhandene, gelöschte und halb gelöschte
Objekte wiederherstellen, kopieren, filtern (`samba-tool gpo aclcheck` ohne Befund),
Verknüpfungen, Vererbung, Bericht. Nicht geprüft: Wirkung auf echten Windows-Clients.
