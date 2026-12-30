# SYSVOL-Replikation

Samba repliziert die Active Directory-Datenbank, aber nicht den Ordner SYSVOL
mit Gruppenrichtlinien und Anmeldeskripts. `sysvolmgr` holt ihn vom PDC-Emulator
auf die anderen Domänencontroller. In Windows machen das FRS oder die
DFS-Replikation; Begriffe und Aufbau folgen der DFS-Verwaltung, das Protokoll
nicht. Das Programm ist in C++/FOX geschrieben und öffnet sich auch aus
`dssite` (Replikation, SYSVOL verwalten) und `dcpromo`.

    make && sudo make install
    sysvolmgr
    sysvolmgr --computer=admin@dc2

Die Übertragung geht nur in eine Richtung: **Ändern Sie Gruppenrichtlinien und
Skripte nur auf dem PDC-Emulator.** `sysvolmgr.cpp` ist die Oberfläche,
`worker.py` ruft `ctl.py` auf (als Befehl: `sysvolctl`), `core.py` vergleicht und
überträgt die Dateien.

## Einrichten

1. Auf beiden Domänencontrollern `ice2k-sysvol` installieren. Mit
   `samba-tool drs showrepl` prüfen, ob das Active Directory repliziert, und eine
   Sicherung haben.
2. Auf dem PDC-Emulator muss OpenSSH auf Anschluss 22 laufen, einen
   Ed25519-Hostschlüssel haben und root mit Schlüssel und festem Befehl zulassen
   (`PermitRootLogin forced-commands-only`). Die SSH-Konfiguration ändert das
   Programm nicht.
3. Auf dem Empfänger in `smb.conf` bei `[sysvol]` und `[netlogon]`
   `read only = yes` setzen, mit `testparm` prüfen, Samba neu laden.
4. PDC-Emulator: `Quelle freigeben...`, dann `Hostschlüssel dieses Servers...` und den
   Schlüssel auf einem vertrauenswürdigen Weg zum Empfänger bringen.
5. Empfänger: `Quelle angeben...` mit Namen und Hostschlüssel. Danach zeigt das
   Programm den Schlüssel dieses Servers.
6. PDC-Emulator: `Mitgliedschaften > Mitglied hinzufügen...` mit diesem Schlüssel. Er
   erlaubt nur das Lesen von SYSVOL. In `/root/.ssh/authorized_keys` ändert das
   Programm nur seine eigenen Zeilen (`ice2k-sysvol:NAME`).
7. Empfänger: `Nach Änderungen suchen...`, Liste ansehen, `Änderungen übernehmen...`.
8. `samba-tool ntacl sysvolcheck` und die Gruppenrichtlinien mit einem Testclient
   prüfen, dann `Zeitplan einschalten...` (fünf Minuten nach jedem Lauf).

Wechselt der PDC-Emulator: alte Quelle sperren, auf dem neuen die Freigaben
beschreibbar machen und die Quelle freigeben, dann ab Schritt 4 wiederholen.

## Was geprüft wird

- Domäne, SID, PDC-Emulator und die Versionen aller Gruppenrichtlinien müssen
  auf beiden Seiten übereinstimmen, `GPT.INI` und Active Directory auch.
- Linux-IDs unterscheiden sich je Domänencontroller. Der Empfänger übersetzt sie
  über die SIDs, lässt Samba die Berechtigungen setzen und vergleicht sie.
  `idmap.ldb` bleibt unverändert.
- Alle Dateien haben SHA-256-Prüfsummen; ändert sich die Quelle während der
  Übertragung, wird abgebrochen.
- SYSVOL wird in einem Schritt ausgetauscht. Der vorige Stand bleibt unter
  `/var/lib/samba/.ice2k-sysvol-*`. Schlägt die Prüfung danach fehl, kommt er zurück.
- Die erste Übernahme und jede Löschung müssen Sie bestätigen. Wurde SYSVOL auf
  dem Empfänger geändert, überschreibt das Programm nichts.

Nicht unterstützt: SYSVOL an anderer Stelle, eigene Dateisysteme oder Links
darin, Berechtigungen in eigenen Datenbanken, mehr als 512 MB oder 20.000
Dateien. Jeder Lauf überträgt alles, nicht nur Unterschiede.

## Wenn etwas nicht klappt

Der letzte Fehler steht auf der Startseite, mehr zeigt
`journalctl -u ice2k-sysvol.service`.

- **Konflikt:** Zeitplan ausschalten. Die Änderung auf dem PDC-Emulator nachtragen,
  den letzten Stand des Empfängers aus der Sicherung zurückholen, neu suchen.
  Nicht `baseline.json` löschen.
- **Unterbrochene Übernahme:** `Unterbrochene Übernahme wiederherstellen...` geht nur,
  wenn seitdem nichts geändert wurde. Sonst `pending.json` in
  `/var/lib/ice2k/sysvol` und die dort genannte Sicherung aufheben und von Hand
  entscheiden.
- **Berechtigungen:** nie `sysvolreset` auf Verdacht ausführen oder `idmap.ldb`
  kopieren.

Beim Entfernen des Pakets bleiben Schlüssel, SSH-Einträge und Sicherungen
erhalten. Vorher Mitglieder löschen und die Quelle sperren.

## Befehl

```
sysvolctl source-enable                  # nur PDC-Emulator
sysvolctl authorize dc2 'ssh-ed25519 AAAA...'  # PDC-Emulator: geprüfter Schlüssel des Mitglieds
sysvolctl configure dc1.firma.example 'ssh-ed25519 AAAA...' # Empfänger: Hostschlüssel der Quelle
sysvolctl preview                        # Empfänger: Änderungen und Freigabecode
sysvolctl apply <approval aus preview>  # Empfänger: übernehmen
sysvolctl enable                         # Zeitplan, nach der ersten Übernahme
sysvolctl disable                        # Zeitplan aus
sysvolctl revoke dc2                     # PDC-Emulator
sysvolctl source-disable                 # PDC-Emulator
sysvolctl recover                        # Empfänger: nach einer Unterbrechung
```

## Tests

`make test` prüft Vergleich, Austausch, Rückweg und ID-Übersetzung mit echten
Ordnern und nachgebildetem Active Directory. Am 30. Dezember 2026 zwischen zwei
Domänencontrollern mit Samba 4.19 und verschiedenen IDs erprobt: Export,
erste Übernahme, gleiche Berechtigungen, `sysvolcheck`, Lesen und abgelehntes
Schreiben über SMB, automatische Aktualisierung, bestätigte Löschung und
Ablehnung nach einer lokalen Änderung. Die neue Oberfläche ist nur mit
nachgebildeten Daten durchgespielt. Offen: Gruppenrichtlinien am Client und der
Zeitplan unter laufendem systemd.

## English

One-way synchronization of SYSVOL from the PDC emulator to other Samba domain
controllers over a restricted SSH key; not FRS or DFS-R. The interface is German.
Edit Group Policy and logon scripts on the PDC emulator only. The first import
and every deletion need confirmation, local edits are never overwritten, and the
previous tree is kept. `docs/handbuch/manual-en.pdf` has the setup steps.
