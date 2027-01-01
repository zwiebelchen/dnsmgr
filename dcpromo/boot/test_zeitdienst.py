#!/usr/bin/python3
"""Fragt einen Domänencontroller nach der Zeit wie ein Windows-Mitglied.

Aufruf als root auf dem DC: test_zeitdienst.py ADRESSE 'COMPUTER$'
Prüft die Signatur mit dem Kennworthash des Computerkontos (MS-SNTP 2.2.2).
"""
import hashlib, socket, struct, sys, time
from samba.auth import system_session
from samba.dcerpc import security
from samba.ndr import ndr_unpack
from samba.param import LoadParm
from samba.samdb import SamDB

host, account = sys.argv[1:3]
lp = LoadParm()
lp.load_default()
entry = SamDB(lp=lp, session_info=system_session()).search(
    expression="(sAMAccountName=%s)" % account, attrs=["unicodePwd", "objectSid"])[0]
nthash = bytes(entry["unicodePwd"][0])
rid = int(str(ndr_unpack(security.dom_sid, entry["objectSid"][0])).split("-")[-1])

packet = bytearray(48)
packet[0] = 0xDB  # LI 3, Version 3, Client
struct.pack_into(">II", packet, 40, int(time.time()) + 2208988800, 12345)
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.settimeout(3)
s.sendto(bytes(packet) + struct.pack("<I", rid) + bytes(16), (host, 123))
try:
    r = s.recv(1000)
except OSError:
    sys.exit("KEINE ANTWORT auf die signierte Anfrage")
if len(r) != 68 or hashlib.md5(nthash + r[:48]).digest() != r[52:]:
    sys.exit("Antwort ohne gültige Signatur")
if r[0] >> 6 == 3 or r[1] in (0, 16):
    sys.exit("Der Server hat selbst keine gültige Zeit")
print("in Ordnung: Signatur gültig, Stratum %d" % r[1])
