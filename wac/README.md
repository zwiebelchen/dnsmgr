# Admin Center

Server im Browser verwalten, im Aussehen des Windows Admin Center (seit 2018).
Darunter arbeitet [Cockpit](https://cockpit-project.org): Es liefert Webserver,
Anmeldung, Administratorzugriff und den Kanal zum Server. Die Oberfläche ist ein
eigenes Cockpit-Paket und ersetzt Cockpits Hülle; es entsteht kein weiterer
Dienst mit Root-Rechten.

## Einrichten

    apt install cockpit-ws cockpit-bridge cockpit-system
    make install
    ice2k-wac-setup on

Danach: `https://server:9090`. `ice2k-wac-setup off` bringt Cockpits eigene
Oberfläche zurück. Auf weiteren Servern genügen SSH und `cockpit-bridge`, für DNS, DHCP
und virtuelle Computer dazu `ice2k-cli`.

## Werkzeuge

| Werkzeug | Inhalt |
| --- | --- |
| Alle Verbindungen | mehrere Server; beim ersten Verbinden Fingerabdruck bestätigen, Anmeldung mit Kennwort oder SSH-Schlüssel |
| Übersicht | Eckdaten, Verlauf von CPU, Arbeitsspeicher, Netz, Datenträgern; Neu starten, Herunterfahren |
| Active Directory | Benutzer und Gruppen anlegen und löschen, Kennwort zurücksetzen, Mitgliedschaften, Konten aktivieren und deaktivieren (nur auf einem Domänencontroller) |
| DNS | Zonen und Einträge, BIND-Dateien und Active Directory (Paket `ice2k-cli`) |
| DHCP | Bereiche, Adressleases, Reservierungen von Kea (Paket `ice2k-cli`) |
| Virtuelle Computer | starten, herunterfahren, anhalten, speichern, Snapshots; QEMU/KVM und Proxmox (Paket `ice2k-cli`) |
| Dateien und Dateifreigabe | blättern, hoch- und herunterladen (bis 64 MB), umbenennen, löschen; Samba-Freigaben anlegen, ändern, beenden |
| Lokale Benutzer und Gruppen | anlegen (mit Samba-Konto), Kennwort, Gruppen, deaktivieren, löschen |
| Dienste | starten, beenden, Starttyp, letzte Meldungen |
| Ereignisse | systemd-Journal mit Ebene, Zeitraum, Suche und CSV-Export |
| Geplante Aufgaben | systemd-Timer: ausführen, deaktivieren |
| Installierte Apps, Updates | Pakete entfernen mit Vorschau, Updates suchen und installieren; läuft weiter, wenn der Browser geschlossen wird |
| Netzwerke, Prozesse, Speicher | ansehen, Task beenden |
| Failover-Cluster | Quorum, Zeuge, Knoten, Ressourcen, Fencing, Constraints; Standby / Unstandby, Aktivieren / Deaktivieren einfacher Ressourcen |
| Dateien und Dateifreigabe → SMB3 / Datei-HA | Samba-Version, effektive Policy, Freigaben, CTDB/IP, OCFS2/O2CB; lokaler CTDB-Start / SMB-CTDB-Stopp nur für Assistent-Konfiguration |
| Speicher → Speicherreplikat | Kernel-/Utilities-Version, Disk-State, Quorum, Replikation und Out-of-sync (nur Status) |
| Container | Engine installieren, Docker/Podman-Container, Images, Volumes, Netzwerke und verwaltete Docker-Compose-Projekte |
| RemoteApp / RD-Gateway | xrdp/Weston-Systemdienste, Broker-Benutzerdienste des angemeldeten Benutzers, Gateway-Containerinventar |
| Terminal | Cockpits Terminal, auch für andere Server |

## Cluster, Dateiserver, Speicher und Container (DE)

Auf **dem jeweils ausgewählten Server** die Fachpakete `ice2k-clustermgr` und
`ice2k-cli` installieren. Die neuen Seiten verwenden
deren installierte Worker über Cockpit mit zwingendem Administratorzugriff,
nicht eine eigene API oder Shell. Fehlende Pakete, Rechte oder unbekannte
Antworten werden als nicht verfügbar angezeigt. Kein automatischer Verbindungs-
oder Installationsversuch. Clusteraktionen erfordern real getestetes Fencing,
Quorum, bestätigte Abhängigkeiten und Eingabe der ID; die Backend-Prüfungen
bleiben maßgeblich. CTDB-Start/-Stopp ist auf Assistent-Konfigurationen
beschränkt und bestätigt den Zielserver. Keine Browser-Promotion von DRBD,
keine automatische Initial-Synchronisation, Mounts oder LUN-Änderung.
Container: Im Server-Manager ab Profil 2016 das Feature Container hinzufügen
und Admin Center nach Rückfrage öffnen. Auf dem Zielserver unter Container >
Container-Host Docker/Compose bzw. Podman aus Debian-APT-Quellen installieren:
Vorschau, exakte Gruppenbestätigung, Wartungsfenster; Docker-Dienst separat
starten, falls nötig. Docker und Podman sind lokal/systemweit (rootful).
Images aus explizitem Registry-Pfad laden; benannte lokale Volumes oder
Bridge-Netzwerke anlegen. Container erstellen mit lokalem Image, optional
Volume und expliziter IPv4-Portbindung (Standard Loopback), Vorschau und
Namensbestätigung. LAN-Freigabe ausdrücklich bestätigen. Protokoll,
Start/Stopp/Neustart und Entfernen beendeter Container ohne Volumelöschung.
Docker Compose: vorhandene Projekte nur als Inventar; verwaltete Projekte aus
Formularen (gleicher Projektname für mehrere Dienste), Vorschau und Namens-
bestätigung. Up ohne Build/Pull/erzwungene Neuerstellung, Stop und Down ohne
Volumelöschung; vor Dienst-Ergänzung Down. Keine beliebige Compose-YAML,
privilegierten Container, Host-Bind-Mounts, Rootless-Verwaltung oder
Socket-Freigabe. Podman Compose installierbar, verwaltete Compose-Projekte
nur mit Docker. Keine Orchestrierung, kein LXC. Änderungen und Images zuerst
im Testnetz prüfen. RemoteApp/RD-Gateway: Inventar, keine RDP-, TLS-,
OIDC- oder Broker-Ende-zu-Ende-Prüfung. Browseroberfläche weiterhin Deutsch.

## Cluster, file server, storage and containers (EN)

Install `ice2k-clustermgr` and `ice2k-cli` on the
**currently selected server**. The new pages call their installed workers
via Cockpit with required administrator authorization, not a separate API
or shell. Missing packages, authorization or unknown responses are shown as
unavailable. No automatic connection or installation. Cluster actions
require actual fence tests, quorum, confirmed dependencies and typed ID;
backend checks remain authoritative. CTDB start/stop is restricted to
wizard-managed configurations and typed target server. No browser DRBD
promotion, initial synchronization, mount or LUN modification. Container
management: from Server Manager profile 2016 add the Containers feature
and open Admin Center after confirmation. On the selected server, Container >
Container-Host installs Docker/Compose or Podman from Debian APT sources:
review plan, enter group and confirm maintenance window; explicitly start
Docker if needed. Local system-wide/rootful engines only. Pull explicit
registry images; create named local volumes and bridge networks. Create
containers from local images, optional named volume and explicit IPv4 port
binding (loopback by default); review plan, confirm name and LAN exposure.
View logs, start/stop/restart or remove stopped containers without deleting
volumes. Compose lists existing projects; managed projects are built from
forms (same project name for multiple services), review and type name.
Up without build/pull/forced recreation, Stop, Down without deleting volumes;
Down before adding a service. No arbitrary Compose YAML, privileged
containers, host binds, rootless management or exposed Docker socket.
Podman Compose provider installation only; managed projects use Docker.
No orchestration or LXC. Test images and changes in a lab first. RemoteApp/RD Gateway is inventory only, not an end-to-end
RDP/TLS/OIDC/broker test. Interface remains German. Real multi-host
Cockpit + cluster/storage/service integration acceptance still outstanding.

## Aufbau

- `ice2k-wac/core.js`: wertet Befehlsausgaben aus, ohne Oberfläche; Tests mit `make check` (Parser und HA-Worker/UI-Mocks)
- `ui.js`: Listen, Bereiche, Diagramme; `tools.js`: die Werkzeuge; `ha.js`: HA/Container/RemoteApp; `app.js`: Rahmen
- `remote.js`: andere Server. Seiten im Rahmen stammen immer von hier, nie vom
  anderen Server. Ein übernommener Server kann so keinen Code im Browser ausführen.

## Was noch fehlt

- RemoteApp-/RD-Gateway-Einrichtungsassistent im Browser; DNS: Weiterleitungen, sekundäre Zonen, Alterung; DHCP: Ausschlüsse
- Active Directory: Organisationseinheiten anlegen, Objekte verschieben, weitere
  Angaben zum Benutzer
- Virtuelle Computer: Einstellungen, neue Computer, Bildschirm
- Netzwerkadapter einstellen; Partitionen ändern
- Firewall, Zertifikate, Geräte, Leistungsmonitor des Originals
- Oberfläche auf Englisch; dunkle Darstellung
- Symbole und genaue Texte des Originals (Bildschirmfotos fehlen)
- Pakete nur mit APT (Debian, Ubuntu), nicht mit DNF

Geprüft mit Cockpit 314 und echter SSH-Verbindung unter Ubuntu 24.04. Ohne
systemd, deshalb liefen Dienste, Ereignisse, Aufgaben und der Paketdienst nur
gegen Nachbildungen von `systemctl`, `journalctl` und `systemd-run`.

## Befristete lokale Admin-Aufgaben (DE)

Ab Server-Manager-Profil 2016 das Feature **Befristete Administration
(lokal)** hinzufügen. Im Admin Center auf dem ausgewählten Server unter
**Lokale Benutzer und Gruppen → Zeitlich begrenzte Rechte** sudo/visudo
bei Bedarf nach APT-Vorschau installieren. Lokales interaktives Konto,
einen vordefinierten Dienst, Aufgabe (Status, letzte 100 Journal-Einträge,
Neustart) und 5–120 Minuten wählen, Vorschau und exakten Kontonamen
bestätigen. Der Administrator bestätigt auch Log-Vertraulichkeit, vertrauens-
würdige Dienstkonfiguration und Auswirkungen. Nur diese Aufgabe kann der
Benutzer anschließend unter **Meine Admin-Aufgaben** per sudo ohne erneute
Kennwortabfrage ausführen; kein allgemeiner Root-Shell-Zugriff. Neustarts auf
HA-konfigurierten Hosts werden blockiert. Das sudoers-Drop-in wird mit visudo
geprüft, Ablauf in UTC durch NOTBEFORE/NOTAFTER sowie im Worker erzwungen.
Accountname, UID, lokaler Shadow-Status, Regel und Frist werden bei jeder
Ausführung geprüft. Entzug nach ID; ein bereits gestarteter Prozess läuft
ggf. weiter. Rechnerzeit/NTP und Audit-Journal (ice2k-jit) überwachen.
Die minimale Lease-Metadatei (Konto, UID, Aufgabe, Zeit, ID, keine
Kennwörter oder Gründe) unter /var/lib/ice2k-jit ist für lokale Benutzer
lesbar. Abgelaufene Einträge explizit entfernen. Vor Konto-Löschung oder
Wiederverwendung von Name/UID Rechte entziehen. Kein AD-TTL, Bastion-Forest,
MIM, MFA- oder zentrale Genehmigungsworkflow-Integration; keine bestehenden
Rechte entziehen. Echter sudo/visudo-/Cockpit-Test steht aus.

## Time-limited local admin tasks (EN)

From Server Manager profile 2016 add **Time-limited administration (local)**.
In Admin Center on the selected server, **Local users and groups → Zeitlich
begrenzte Rechte**, install sudo/visudo if needed after APT preview. Choose
a local interactive account, predefined service, task (status, last 100
journal entries, restart) and 5–120 minutes; review the plan and type exact
account name. Administrator attests log confidentiality, trusted service
configuration and impact. The grantee runs only that task under **Meine
Admin-Aufgaben** using sudo without another password prompt, not a general
root shell. Restarts are blocked on HA-configured hosts. The sudoers drop-in
is validated with visudo; UTC NOTBEFORE/NOTAFTER and worker enforce expiry.
Account name, UID, local shadow status, rule and expiry are checked per
execution. Revoke by ID; already started tasks may continue. Monitor host
time/NTP and audit journal tag ice2k-jit. Minimal lease metadata (account,
UID, task, time, ID, no passwords or reasons) in /var/lib/ice2k-jit is
readable locally. Remove expired entries explicitly; revoke before deleting
or recycling an account name/UID. No AD TTL membership, bastion forest,
MIM, MFA or centralized approval workflow integration; existing grants
are unchanged. Live sudo/visudo and Cockpit tests outstanding.

## Speichermigration (DE)

Ab Server-Manager-Profil 2019 Speichermigrationsdienst hinzufügen; im
bestehenden Admin Center **Dateien und Dateifreigabe → Speichermigration**
verwenden. Ziel- und Quellserver nacheinander auswählen. Auf beiden mit
APT-Vorschau die entsprechenden Pakete installieren (rsync, OpenSSH).
Installation von openssh-server kann SSH starten; Firewall und Root-SSH-
Policy vorher prüfen, keine automatische Änderung der SSH-Konfiguration.
1. Am Ziel dedizierten Ed25519-Schlüssel erzeugen, öffentlichen Schlüssel
   inklusive Fingerabdruck übernehmen. Privater Schlüssel bleibt root-
   geschützt auf Zielserver.
2. Quelle auswählen, Freigabepfad im vorhandenen Dateifreigaben-Register
   prüfen. Auf der Quelle ausschließlich den geprüften Zielschlüssel mit
   rrsync -ro für genau dieses Daten-Unterverzeichnis autorisieren.
   Der Root-Key ist auf lesendes rsync eingeschränkt (SSH restrict, forced
   command); kein Shell-Zugriff. SSH muss die Anmeldung mit erzwungenem
   Befehl für root erlauben. Quell-Hostkey und Fingerabdruck am Quellserver
   anzeigen/prüfen, übernehmen. Kein Abschalten der Hostkey-Prüfung.
3. Am Ziel Jobname, Quellhost/Port, geprüften Hostkey und Fingerabdruck
   sowie ein vorhandenes root-geschütztes Daten-Elternverzeichnis angeben.
   Vorschau inventarisiert die Änderung per rsync dry-run; privater Hostkey
   wird pro Job gepinnt. Kapazität, identische UID/GID-/ACL-Zuordnung und
   Quelldaten prüfen. Jobname bestätigen. Übertragung ausschließlich in
   neues bzw. diesem Job zugeordnetes privates ice2k-migrate-JOB/data.
4. Übertragung kann wiederholt werden. Daten, Hardlinks, ACLs und xattrs
   werden soweit Dateisystem und Rechte dies zulassen übertragen, unsichere
   Symlinks/Geräte/Specials übersprungen; Datei-setuid/setgid und
   security.capability nicht übernommen. Kein echtes --delete. Quelle
   bleibt unverändert. Root-geschütztes Staging nicht gleichzeitig freigeben.
5. Schreibzugriff auf Quelle für finalen Vergleich quiescen; erneute
   Übertragung und Checksum-Vergleich (dry-run mit Anzeige zusätzlicher
   Zieldateien, keine Löschung) ausführen. Abweichungen, ACLs/NTACL, IDs,
   Eigentümer und ausgelassene Dateien prüfen. Anschließend Quellschlüssel
   im Assistenten entziehen. Freigabekonfiguration, DNS, Servername und
   Identität getrennt nach Datenprüfung manuell umstellen.

Laufende Transfers können bei Verbindungsfehler abbrechen; Staging und
Job bleiben wiederverwendbar. Kein automatischer Cutover, keine Kopie eines
Windows-Servers per SMB, kein garantierter Anwendungs-konsistenter Snapshot.
Echte SSH-/rrsync-/ACL- und große Transfers im Testnetz abnehmen.

## Storage migration (EN)

From Server Manager profile 2019 add Storage Migration Service; use the
existing Admin Center **Files and file sharing → Speichermigration**.
Select target and source servers in turn. Install matching packages on
each after APT preview (rsync, OpenSSH). Installing openssh-server may
start SSH; verify firewall and root SSH policy first; SSH configuration
is not changed automatically.
1. On target generate a dedicated Ed25519 key; copy public key and
   fingerprint. Private key remains root-protected on target.
2. Select source and review shared directory in the existing shares tab.
   Authorize only the verified target key with rrsync -ro for the chosen
   data subtree. Root SSH key is restricted to read-only rsync with
   restrict/forced command; no shell. SSH must allow forced-command root
   authentication. Display and verify source SSH host key/fingerprint
   on source; copy to target. Host-key verification is never disabled.
3. On target enter job name, source host/port, verified public host key
   and fingerprint, and an existing root-protected data parent. Dry-run
   inventories changes; host key pinned per job. Check capacity, numeric
   UID/GID and ACL mapping, data and scope. Type job name to transfer to
   the new or job-associated private ice2k-migrate-JOB/data staging only.
4. Transfers may be repeated. Data, hard links, ACLs and xattrs preserved
   where rights/filesystem allow; unsafe symlinks, devices/specials
   skipped, file setuid/setgid and security.capability not copied. No
   real --delete. Source unchanged. Do not publish private staging yet.
5. Quiesce source writes for final pass and checksum compare (dry-run
   reports extra destination files; no deletion). Inspect differences,
   ACLs/NTACL, numeric IDs, owners and skipped files. Revoke source key
   via wizard. Share configuration, DNS, server name and identity are
   switched separately by administrator after validation.

Interrupted transfers retain staging and job for retry. No automatic
cutover, native SMB transfer from Windows server or guaranteed
application-consistent snapshot. Live SSH/rrsync/ACL and large transfer
acceptance outstanding.

**SAN / NVMe-oF:** Register im vorhandenen Speicher-Werkzeug zeigt Multipath, iSCSI-Sitzungen, NVMe-Subsysteme/ANA, Namespace-Inventar und Kernel-Multipath auf dem gewählten Server. Nur Status; Discovery/Verbindung und Schutz in diskmgmt/compmgmt. / Existing Storage tab provides selected-server read-only DM-multipath, iSCSI, NVMe subsystem/ANA, namespace and kernel multipath inventory. Configure connections in diskmgmt/compmgmt.
