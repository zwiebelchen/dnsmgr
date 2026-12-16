#!/usr/bin/env python3
"""Ende-zu-Ende-Test für mod_msnp: ein nachgebildeter MSN Messenger 2.2
(MSNP2) und ein XMPP-Client (slixmpp) gegen ein laufendes Prosody.

    python3 test_msnp.py [msn-host] [msn-port] [domäne]

Erwartet die Konten alice (Messenger-Kennwort "geheim") und bob
(XMPP-Kennwort "bobpw") auf der Domäne (Vorgabe test.local).
"""
import asyncio, hashlib, sys, logging
import slixmpp

HOST = sys.argv[1] if len(sys.argv) > 1 else "127.0.0.1"
PORT = int(sys.argv[2]) if len(sys.argv) > 2 else 1863
DOMAIN = sys.argv[3] if len(sys.argv) > 3 else "test.local"
ALICE, BOB = f"alice@{DOMAIN}", f"bob@{DOMAIN}"


class MSN:
    """Minimaler MSNP-Client wie MSN Messenger 2.2."""
    def __init__(self, name):
        self.name, self.trid = name, 0

    async def connect(self, host, port):
        self.r, self.w = await asyncio.open_connection(host, port)

    def send(self, line, payload=None):
        self.trid += 1
        line = line.replace("#", str(self.trid))
        print(f"  {self.name} >> {line}")
        self.w.write(line.encode() + b"\r\n" + (payload or b""))
        return str(self.trid)

    async def recv(self, timeout=5):
        line = (await asyncio.wait_for(self.r.readline(), timeout)).decode().rstrip("\r\n")
        print(f"  {self.name} << {line}")
        parts = line.split()
        if parts and parts[0] == "MSG":
            body = await self.r.readexactly(int(parts[-1]))
            print(f"     {body!r}")
            return parts, body
        return parts, None

    async def expect(self, cmd, timeout=5):
        while True:
            parts, body = await self.recv(timeout)
            if parts and parts[0] == cmd:
                return parts, body


async def msn_login(password):
    m = MSN("msn")
    await m.connect(HOST, PORT)
    m.send("VER # MSNP3 MSNP2 CVR0")
    p, _ = await m.expect("VER"); assert p[2] == "MSNP2", p
    m.send("INF #")
    p, _ = await m.expect("INF"); assert p[2] == "MD5", p
    m.send(f"USR # MD5 I {ALICE}")
    p, _ = await m.recv(); assert p[:3] == ["USR", "3", "MD5"], p
    resp = hashlib.md5((p[4] + password).encode()).hexdigest()
    m.send(f"USR # MD5 S {resp}")
    p, _ = await m.recv()
    return m, p


class Bob(slixmpp.ClientXMPP):
    def __init__(self):
        super().__init__(BOB, "bobpw")
        self.msgs = asyncio.Queue()
        self.subs = asyncio.Queue()
        self.pres = asyncio.Queue()
        self.add_event_handler("session_start", self.start)
        self.add_event_handler("message", lambda m: self.msgs.put_nowait(m))
        self.add_event_handler("presence_subscribe", lambda p: self.subs.put_nowait(p))
        self.add_event_handler("presence_available", lambda p: self.pres.put_nowait(p))
        self.add_event_handler("presence_unavailable", lambda p: self.pres.put_nowait(p))
        self.add_event_handler("changed_status", lambda p: self.pres.put_nowait(p))
        self.auto_authorize = None
        self.auto_subscribe = False
        self.ready = asyncio.Event()

    async def start(self, _):
        self.send_presence()
        await self.get_roster()
        self.ready.set()


async def main():
    # falsches Kennwort
    m, p = await msn_login("falsch")
    assert p[0] == "911", p
    m.w.close()

    bob = Bob()
    bob.enable_direct_tls = False
    import ssl
    bob.ssl_context.check_hostname = False
    bob.ssl_context.verify_mode = ssl.CERT_NONE
    bob.connect(HOST, 5222)
    await asyncio.wait_for(bob.ready.wait(), 10)

    m, p = await msn_login("geheim")
    assert p[:4] == ["USR", "4", "OK", ALICE], p
    m.send("SYN # 0")
    p, _ = await m.expect("SYN")
    while True:
        p, _ = await m.recv()
        if p[0] == "LST" and p[2] == "RL":
            break
    m.send("CHG # NLN")
    await m.expect("CHG")

    print("== alice nimmt bob in die Kontaktliste auf")
    m.send(f"ADD # FL {BOB} Bob")
    p, _ = await m.expect("ADD"); assert p[2] == "FL" and p[4] == BOB, p
    sub = await asyncio.wait_for(bob.subs.get(), 5)
    assert sub["from"].bare == ALICE
    bob.send_presence(pto=ALICE, ptype="subscribed")
    bob.send_presence(pto=ALICE, ptype="subscribe")
    # MSN: alice sieht bob online und wird gefragt (RL)
    seen_nln = seen_rl = False
    while not (seen_nln and seen_rl):
        p, _ = await m.recv()
        if p[0] in ("NLN", "ILN") and BOB in p:
            seen_nln = True
        if p[:3] == ["ADD", "0", "RL"] and p[4] == BOB:
            seen_rl = True
    m.send(f"ADD # AL {BOB} Bob")
    p, _ = await m.expect("ADD"); assert p[2] == "AL", p
    # bob sieht alice online
    while True:
        pr = await asyncio.wait_for(bob.pres.get(), 5)
        if pr["from"].bare == ALICE and pr["type"] == "available":
            break
    print("== bob schreibt alice -> RNG")
    bob.send_message(mto=ALICE, mbody="Hallo Alice, grüß dich!\nZweite Zeile", mtype="chat")
    p, _ = await m.expect("RNG")
    sessid, addr, cookie, caller = p[1], p[2], p[4], p[5]
    assert caller == BOB, p
    sb = MSN("sb1")
    h, port = addr.rsplit(":", 1)
    await sb.connect(h, int(port))
    sb.send(f"ANS # {ALICE} {cookie} {sessid}")
    p, _ = await sb.expect("IRO"); assert p[4] == BOB, p
    await sb.expect("ANS")
    p, body = await sb.expect("MSG")
    assert p[1] == BOB and "grüß dich!\r\nZweite Zeile".encode() in body, body

    print("== alice antwortet im selben Fenster")
    text = "Hallo Bob! Schöne Grüße aus Windows 2000".encode()
    payload = b"MIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\nX-MMS-IM-Format: FN=MS%20Sans%20Serif; EF=; CO=0; CS=0; PF=0\r\n\r\n" + text
    sb.send(f"MSG # A {len(payload)}", payload)
    await sb.expect("ACK")
    msg = await asyncio.wait_for(bob.msgs.get(), 5)
    assert msg["from"].bare == ALICE and msg["body"] == text.decode(), msg

    print("== alice öffnet ein neues Fenster (XFR SB / CAL)")
    m.send("XFR # SB")
    p, _ = await m.expect("XFR")
    sb2 = MSN("sb2")
    h, port = p[3].rsplit(":", 1)
    await sb2.connect(h, int(port))
    sb2.send(f"USR # {ALICE} {p[5]}")
    p, _ = await sb2.expect("USR"); assert p[2] == "OK", p
    sb2.send(f"CAL # {BOB}")
    await sb2.expect("CAL")
    await sb2.expect("JOI")
    typing = f"MIME-Version: 1.0\r\nContent-Type: text/x-msmsgscontrol\r\nTypingUser: {ALICE}\r\n\r\n\r\n".encode()
    sb2.send(f"MSG # U {len(typing)}", typing)
    payload = b"MIME-Version: 1.0\r\nContent-Type: text/plain; charset=UTF-8\r\n\r\nNeues Fenster"
    sb2.send(f"MSG # N {len(payload)}", payload)
    while True:
        msg = await asyncio.wait_for(bob.msgs.get(), 5)
        if msg["body"]:
            break
    assert msg["body"] == "Neues Fenster", msg

    print("== Status: Beschäftigt, Spitzname")
    m.send("CHG # BSY")
    await m.expect("CHG")
    while True:
        pr = await asyncio.wait_for(bob.pres.get(), 5)
        if pr["from"].bare == ALICE and pr["show"] == "dnd":
            break
    m.send(f"REA # {ALICE} Alice%20im%20B%C3%BCro")
    p, _ = await m.expect("REA"); assert p[4] == "Alice%20im%20B%C3%BCro", p
    bob.send_presence(pshow="away", pstatus="Telefoniere")
    p, _ = await m.expect("NLN"); assert p[1] == "PHN", p

    print("== Abmelden")
    m.send("OUT")
    await m.expect("OUT")
    while True:
        pr = await asyncio.wait_for(bob.pres.get(), 5)
        if pr["from"].bare == ALICE and pr["type"] == "unavailable":
            break

    print("== Liste beim nächsten Anmelden")
    m, p = await msn_login("geheim")
    m.send("SYN # 0")
    lists = {}
    while True:
        p, _ = await m.recv()
        if p[0] == "LST":
            lists.setdefault(p[2], []).append(p[6] if len(p) > 6 else None)
            if p[2] == "RL" and (p[4] == p[5]):
                break
    print("  ", lists)
    assert BOB in lists["FL"] and BOB in lists["AL"] and BOB in lists["RL"]
    m.send(f"REM # FL {BOB}")
    p, _ = await m.expect("REM"); assert p[2] == "FL", p
    m.send("OUT")
    bob.disconnect()
    print("\nALLE TESTS BESTANDEN")


asyncio.run(main())
