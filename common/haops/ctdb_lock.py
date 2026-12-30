#!/usr/bin/python3 -I
"""Sperrhelfer für CTDB ("cluster lock = !.../ctdb_lock.py DATEI SEKUNDEN").

CTDBs eigener Helfer sperrt mit fcntl(). OCFS2 gibt fcntl-Sperren mit dem Stack
O2CB nur auf dem eigenen Knoten weiter, flock-Sperren dagegen clusterweit (Kernel:
fs/ocfs2/locks.c, ocfs2_do_flock). Dieser Helfer verwendet deshalb flock().

Fällt der Knoten mit der Sperre aus, merkt CTDB das meist früher als O2CB. Die Sperre
ist dann noch belegt, und bei einer Absage würde sich der gesunde Knoten selbst
sperren (RecoveryBanPeriod). Deshalb wartet der Helfer SEKUNDEN lang auf die Freigabe.
CTDB bricht nach 120 Sekunden ab.

Nicht warten darf er, wenn der Hauptprozess (ctdbd) ihn startet: Der prüft am Ende jeder
Wiederherstellung nur, ob die Sperre wirklich belegt ist (ctdb_control_set_recmode).

Ablauf nach ctdb/doc/cluster_mutex_helper.txt: ein Zeichen auf die Standardausgabe
(0 Sperre gehalten, 1 belegt, 3 Fehler), dann halten, bis CTDB den Helfer beendet
oder selbst verschwindet."""
import fcntl
import os
import re
import signal
import sys
import time

def answer(code, text=""):
    os.write(1, code.encode())
    if text: print(text, file=sys.stderr)
    if code != "0": sys.exit(0)

def mounted(path):
    """Dateisystem und Optionen des Einhängepunkts, in dem path liegt."""
    best = ("", "", "")
    with open("/proc/self/mounts") as f:
        for line in f:
            _, where, kind, options = line.split()[:4]
            where = re.sub(r"\\([0-7]{3})", lambda m: chr(int(m[1], 8)), where)
            if (path == where or path.startswith(where.rstrip("/") + "/")) and len(where) >= len(best[0]):
                best = (where, kind, options)
    return best

def caller(pid):
    try:
        with open(f"/proc/{pid}/comm") as f: return f.read().strip()
    except OSError: return ""

def main():
    if len(sys.argv) != 3 or not sys.argv[2].isdigit(): answer("3", "Aufruf: ctdb_lock.py DATEI SEKUNDEN")
    path = os.path.realpath(sys.argv[1])
    parent = os.getppid()
    if parent == 1: answer("3", "CTDB läuft nicht mehr.")
    end = time.monotonic() + (min(int(sys.argv[2]), 110) if caller(parent) == "ctdb_recoverd" else 0)
    for s in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP): signal.signal(s, lambda *_: os._exit(0))
    try:
        _, kind, options = mounted(path)
        if kind != "ocfs2" or "localflocks" in options.split(","):
            answer("3", f"{path} liegt nicht auf OCFS2 mit clusterweiten Sperren ({kind or 'unbekannt'}).")
        fd = os.open(path, os.O_RDWR | os.O_CREAT | os.O_NOFOLLOW | os.O_CLOEXEC, 0o600)
        while True:
            try: fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB); break
            except BlockingIOError:
                if time.monotonic() >= end or os.getppid() != parent: answer("1")
                time.sleep(0.5)
        own = os.fstat(fd)
    except OSError as e: answer("3", f"{path}: {e.strerror}")
    answer("0")
    # Halten. Ist CTDB weg oder die Datei ersetzt, die Sperre freigeben.
    while True:
        time.sleep(5)
        try:
            if os.getppid() != parent: os._exit(0)
            now = os.stat(path)
        except OSError: os._exit(0)
        if (now.st_dev, now.st_ino) != (own.st_dev, own.st_ino): os._exit(0)

if __name__ == "__main__": main()
