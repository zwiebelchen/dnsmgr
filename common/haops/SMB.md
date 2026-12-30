# SMB-Einstellungen und Dateiservercluster

Computerverwaltung > Freigegebene Ordner > `SMB-Einstellungen...` (ab
`tools=srv12`), auch im Kontextmenü jeder Freigabe, im Server-Manager und im Admin
Center. Oberfläche: `console.cpp` (FOX), Arbeit: `smb_worker.py`/`smb_core.py` aus
`ice2k-cli`, auch auf einem anderen Computer. Domänencontroller werden nicht geändert.

> **CTDB auf OCFS2/O2CB ist gesperrt.** CTDB hält seinen Cluster-Lock mit
> POSIX-Sperren (`fcntl`). OCFS2 gibt sie mit dem Stack O2CB nur auf dem
> eigenen Knoten weiter; clusterweit sind dort allein `flock`-Sperren. Zwei
> getrennte Knoten könnten den Lock also gleichzeitig halten (Split-Brain).
> Assistent, Worker und Admin Center richten deshalb weder O2CB noch CTDB
> noch die davon abhängige Continuous Availability ein und starten CTDB
> nicht. Status, Vorschau und Beenden gehen weiter. Frei wird die Sperre nur
> mit dem Cluster-Stack `pcmk` (Pacemaker/DLM) in
> `/sys/fs/ocfs2/cluster_stack`; den richtet ice2k noch nicht ein. Belege:
> [ocfs2-users 2011](https://oss.oracle.com/pipermail/ocfs2-users/2011-January/004911.html),
> [ocfs2-devel 2013](https://oss.oracle.com/pipermail/ocfs2-devel/2013-August/009270.html).

## Einstellungen

- **Server:** Verschlüsselung, Multichannel, nur SMB 3.0 und neuer.
- **Freigaben:** Verschlüsselung je Freigabe.
- Samba wird dafür nach Rückfrage kurz beendet. `testparm` prüft die neue
  `smb.conf` vorher; die alte bleibt als `smb.conf.ice2k-*.bak`. Dateien mit
  `include`, Registry-Freigaben oder doppelten Einträgen ändert das Programm nicht.
- **Samba 4.25** kommt aus den schon eingerichteten Quellen (trixie-backports).
  Quellen legt das Programm nicht an.

## Kontinuierliche Verfügbarkeit (Versuch)

Offene Dateien sollen den Ausfall eines Knotens überstehen. Nötig sind Samba 4.25
mit `persistent handles`, ein eingerichteter Dateiservercluster und eine Freigabe
in einem Unterordner des OCFS2-Dateisystems, auf die nur SMB zugreift. Gesetzt
werden `kernel oplocks`, `kernel share modes` und `posix locking` auf `no`,
`durable handles` auf `yes`. Beim Ausschalten bleiben diese vier Werte stehen.

## Dateiservercluster

`Konfiguration anzeigen...` zeigt, was geschrieben würde. Der Rest ist gesperrt, bis
OCFS2 mit dem Stack `pcmk` läuft. Dann gilt: OCFS2 selbst einrichten und auf allen
Knoten einhängen, Sperren zwischen den Knoten testen (`ping_pong`), alle Knoten in
dieselbe Domäne aufnehmen, Samba überall beenden. `CTDB einrichten...` schreibt
nur neue oder unveränderte Paketdateien und bindet CTDB und smbd an das
Dateisystem mit der angegebenen UUID. Danach CTDB auf jedem Knoten starten, den
Status prüfen und die Freigaben einschalten. Formatiert wird nichts, zwischen den
Knoten abgeglichen auch nicht.

## Tests

Kern und Sperre sind mit nachgebildeten Antworten getestet, Einstellungen je
Freigabe mit echtem `testparm` (Samba 4.19). Offen: Samba 4.25, Multichannel mit
Windows, OCFS2, CTDB und Ausfall. Abnahme: `docs/ha-plan-de.md`.

## English

> **CTDB on OCFS2/O2CB is blocked.** CTDB holds its cluster lock with POSIX
> locks (`fcntl`). With the O2CB stack, OCFS2 honours them on the local node
> only; just `flock` is cluster-wide. Two partitioned nodes could hold the
> lock at once (split brain). Wizard, worker and Admin Center therefore do not
> configure O2CB, CTDB or dependent continuous availability and do not start
> CTDB. Status, preview and stop still work. Only the `pcmk` stack
> (Pacemaker/DLM) in `/sys/fs/ocfs2/cluster_stack` lifts the block; ice2k does
> not set it up yet. Sources:
> [ocfs2-users 2011](https://oss.oracle.com/pipermail/ocfs2-users/2011-January/004911.html),
> [ocfs2-devel 2013](https://oss.oracle.com/pipermail/ocfs2-devel/2013-August/009270.html).

SMB settings live in Computer Management (from Server 2012) and in the Admin Center:
encryption for the server or a share, multichannel, and SMB 3.0 as minimum. Samba is
stopped briefly after confirmation, `testparm` validates the new file and the old
one is kept. Continuous availability is experimental and needs Samba 4.25 and a
file server cluster. Domain controllers are not modified. Tested with simulated
answers and real `testparm`; see `docs/ha-plan-en.md` for acceptance criteria.
