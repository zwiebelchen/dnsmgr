# Linux-Identitätsverwaltung (FreeIPA)

Zusatz ohne direktes Vorbild in Windows: Benutzer, Gruppen, Anmelderechte und
sudo-Regeln einer FreeIPA-Domäne, in C++/FOX und im Aufbau der Konsolen ab 2008.
FreeIPA ist eine eigene Domäne für Linux-Computer. Windows-Computer,
Gruppenrichtlinien und Freigaben bleiben im Active Directory.

    make && sudo make install
    ipamgr                               # als normaler Benutzer, nicht als root
    ipamgr --setup                       # gleich mit der Einrichtung eines Servers
    ipamgr --computer=benutzer@srv2

| Zweig | Inhalt |
|---|---|
| Benutzer, Gruppen | suchen, anlegen, Mitgliedschaften ändern |
| Computer, Anmelderechte, sudo-Regeln, Vertrauensstellungen | ansehen und suchen; ändern in der Webverwaltung |
| Einmalkennwörter | Token ansehen, Code zusätzlich erlauben oder verlangen |
| Vertrauensstellung einrichten | acht Schritte über SSH für Samba AD und FreeIPA |
| FreeIPA-Server | FreeIPA in einem Podman-Container auf diesem Computer |

`ipamgr.cpp` ist die Oberfläche, `worker.py` startet je Anfrage einen kurzen Prozess
und spricht über die FreeIPA-Bibliothek mit dem Server, `core.py` lässt nur die oben
genannten Vorgänge zu. Der Computer muss zur FreeIPA-Domäne gehören
(`ipa-client-install`). `Anmelden...` holt mit `kinit` ein Kerberos-Ticket; ein
vorhandenes Ticket verwendet das Programm von selbst. Kennwörter und
Token-Schlüssel speichert oder zeigt es nicht. Wechselt die Anmeldung unterwegs,
werden Änderungen abgelehnt.

Ihr eigenes Konto, `admin` und die eingebauten Gruppen lassen sich hier nicht
ändern, löschen lässt sich nichts. Neue Benutzer haben noch kein Kennwort.

## Einmalkennwörter

1. Einen Testbenutzer wählen, `Einmalkennwort erlauben...`. Das Kennwort allein
   genügt weiter.
2. Der Benutzer registriert sein Token in der Webverwaltung und testet die
   Anmeldung mit Kennwort und angehängtem Code.
3. `Einmalkennwort verlangen...` geht nur mit gültigem Token. Vorher muss ein
   anderer Administrator das Konto wiederherstellen können.
4. Prüfen, dass das Kennwort allein abgelehnt wird, auch bei LDAP. Dort hängt es
   von der Einstellung `EnforceLDAPOTP` ab, die das Programm nicht ändert.
   Vorhandene Tickets gelten bis zum Ablauf.

Das gilt nur für Konten der FreeIPA-Domäne, nicht für AD-Benutzer über eine
Vertrauensstellung und nicht für die Windows-Anmeldung; dafür siehe
[adfs](../adfs/README.md).

## FreeIPA-Server im Container

Debian 13 hat kein Serverpaket. Der Assistent verwendet deshalb den offiziellen
[Container](https://github.com/freeipa/freeipa-container) (AlmaLinux 9) mit Podman
und einer systemd-Quadlet-Datei. Nötig sind eine eigene IP-Adresse des Servers, ein
DNS-Name mit A- und PTR-Eintrag, eine IPA-Domäne, die sich nicht mit der
AD-Domäne überschneidet, und eine abgeglichene Uhr. Daten liegen unter
`/var/lib/ice2k/identity/freeipa`; bei beendetem Dienst sichern. Die erste
Einrichtung dauert einige Minuten, der Status zeigt, wann der Server bereit ist.
Danach löscht das Programm die Datei mit den Startkennwörtern.

Der Container öffnet nicht die Anschlüsse, die eine Vertrauensstellung mit AD
braucht. Dafür ist ein eigener Server vorgesehen.

## Vertrauensstellung mit Samba AD

FreeIPA vertraut dem Active Directory, nicht umgekehrt. Nötig sind ein eigener
Server mit RPM-Distribution (z.B. AlmaLinux), der Domänencontroller der
Stammdomäne (Samba 4.25 als Testgrundlage), Namensauflösung in beide Richtungen,
offene Anschlüsse für DNS, Kerberos, LDAP, SMB und RPC, gleiche Uhrzeit,
geprüfte Einträge in `known_hosts` und Sicherungen.

Jeder Schritt zeigt zuerst seine Befehle und läuft dann in einem Terminal
(`x-terminal-emulator`) über SSH. Ändernde Schritte verlangen den Namen des
Servers. Kennwörter fragt nur das Terminal ab. Die Schritte prüfen, ob sie auf
dem richtigen Server laufen, und brechen beim ersten Fehler ab. Rückgängig
machen sie nichts: Nach einem Abbruch beide Seiten ansehen, nicht blind
wiederholen. Danach noch nötig: externe Gruppen und Anmelderechte in der
Webverwaltung und ein Test mit einem erlaubten und einem unerlaubten Benutzer.

## Tests

`make test` prüft die erlaubten Vorgänge, Einmalkennwörter, die Schritte der
Vertrauensstellung und die Einrichtung mit nachgebildeten Antworten. Die
Oberfläche ist mit nachgebildeten Daten durchgespielt. Offen: echter
FreeIPA-Server, Container, Einmalkennwörter und Vertrauensstellung.

Zum Nachlesen: [FreeIPA-API](https://freeipa.readthedocs.io/en/latest/api/basic_usage.html),
[Vertrauensstellungen](https://www.freeipa.org/page/Active_Directory_trust_setup.html),
[Windows und FreeIPA](https://www.freeipa.org/page/Windows_authentication_against_FreeIPA).

## English

Console for a FreeIPA domain (users, groups, host access rules, sudo rules, one-time
passwords); the interface is German. Run it as a normal user on an enrolled
FreeIPA client; it uses Kerberos and stores no passwords. It can deploy FreeIPA
in a Podman container and guide you through a one-way trust with Samba AD in
eight reviewed SSH steps. One-time passwords apply to FreeIPA accounts only,
not to Windows logons or trusted AD users. Not yet tested against a live server.
See `docs/handbuch/manual-en.pdf`.
