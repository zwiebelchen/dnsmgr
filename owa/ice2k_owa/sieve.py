"""Regeln, Abwesenheits-Assistent und Junk-E-Mail-Listen als Sieve-Skript.

Exchange führt Regeln auf dem Server aus, auch wenn niemand angemeldet
ist. Dasselbe leistet Sieve bei der Zustellung durch Dovecot. Die
Weboberfläche liest und schreibt ein einziges Skript ("outlook-web-access")
über ManageSieve (RFC 5804), mit dem Konto des Benutzers.

Die Einstellungen stehen zusätzlich als JSON in einem Kommentar am Anfang
des Skripts; daraus wird die Oberfläche gefüllt. War vorher ein anderes
Skript aktiv (z.B. aus Thunderbird), wird es eingebunden, nicht gelöscht.
"""
import base64
import json
import re
import socket

NAME = "outlook-web-access"
MARK = "# ice2k-owa: "

RULE_DEFAULTS = {"name": "", "enabled": True, "from": "", "subject": "", "importance": "", "to": "",
                 "only_me": False, "action": "move", "folder": "", "forward": "", "keep": True}
DEFAULTS = {"rules": [], "oof": {"on": False, "text": "", "since": ""},
            "junk": {"on": False, "safe": [], "recipients": [], "blocked": [], "trust_contacts": False,
                     "contacts": []},
            "include": ""}


class SieveError(Exception):
    pass


# ---------------------------------------------------------------------
# ManageSieve
# ---------------------------------------------------------------------
class Client:
    def __init__(self, cfg, user, password):
        try:
            self.sock = socket.create_connection((cfg["sieve_host"], int(cfg["sieve_port"])), timeout=15)
        except OSError as e:
            raise SieveError("Der Regeldienst (ManageSieve) ist nicht erreichbar: %s" % e)
        self.f = self.sock.makefile("rb")
        self._response()
        token = base64.b64encode(("\0%s\0%s" % (user, password)).encode("utf-8")).decode()
        self.command('AUTHENTICATE "PLAIN" "%s"' % token)

    def close(self):
        try:
            self.sock.sendall(b"LOGOUT\r\n")
        except OSError:
            pass
        self.f.close()
        self.sock.close()

    def _tokens(self):
        """Eine Antwortzeile als Liste; Zeichenketten als bytes, Wörter als str."""
        out = []
        line = self.f.readline()
        if not line:
            raise SieveError("Der Regeldienst hat die Verbindung beendet.")
        while True:
            m = re.search(rb"\{(\d+)\+?\}\r\n$", line)
            head = line[:m.start()] if m else line
            for q, w in re.findall(rb'"((?:[^"\\]|\\.)*)"|([^\s"]+)', head):
                out.append(w.decode("utf-8", "replace") if w else re.sub(rb"\\(.)", rb"\1", q))
            if not m:
                return out
            out.append(self.f.read(int(m.group(1))))
            line = self.f.readline()

    def _response(self):
        rows = []
        while True:
            t = self._tokens()
            if t and isinstance(t[0], str) and t[0].upper() in ("OK", "NO", "BYE"):
                if t[0].upper() != "OK":
                    text = b" ".join(x for x in t[1:] if isinstance(x, bytes)).decode("utf-8", "replace")
                    raise SieveError(text or "Der Regeldienst hat den Befehl abgelehnt.")
                return rows
            rows.append(t)

    def command(self, line, literal=None):
        data = line.encode("utf-8")
        if literal is not None:
            data += b" {%d+}\r\n" % len(literal) + literal
        self.sock.sendall(data + b"\r\n")
        return self._response()

    def scripts(self):
        """(Name, aktiv) aller Skripte"""
        return [(r[0].decode("utf-8", "replace"), len(r) > 1 and str(r[1]).upper() == "ACTIVE")
                for r in self.command("LISTSCRIPTS") if r and isinstance(r[0], bytes)]

    def get(self, name):
        rows = self.command('GETSCRIPT "%s"' % _esc(name))
        return rows[0][0].decode("utf-8", "replace") if rows and rows[0] else ""

    def put(self, name, text):
        self.command('PUTSCRIPT "%s"' % _esc(name), text.encode("utf-8"))

    def activate(self, name):
        self.command('SETACTIVE "%s"' % _esc(name))


# ---------------------------------------------------------------------
# Einstellungen <-> Skript
# ---------------------------------------------------------------------
def _esc(s):
    return str(s).replace("\\", "\\\\").replace('"', '\\"').replace("\r", "").replace("\n", " ")


def _q(s):
    return '"%s"' % _esc(s)


def _list(items):
    return "[%s]" % ", ".join(_q(i) for i in items)


def split(text):
    return [x.strip() for x in re.split(r"[;\n]", text or "") if x.strip()]


def merged(data):
    out = json.loads(json.dumps(DEFAULTS))
    for k in out:
        if k not in data:
            continue
        if isinstance(out[k], dict):
            out[k].update(data[k])
        else:
            out[k] = data[k]
    out["rules"] = [dict(RULE_DEFAULTS, **r) for r in out["rules"]]
    return out


def read_data(script):
    for line in script.splitlines():
        if line.startswith(MARK):
            try:
                return merged(json.loads(base64.b64decode(line[len(MARK):]).decode("utf-8")))
            except (ValueError, UnicodeDecodeError):
                break
    return merged({})


def rule_name(r):
    """Name, wenn keiner eingegeben wurde -- wie das Original aus den Bedingungen."""
    if r.get("name"):
        return r["name"]
    parts = [r["from"], r["subject"], r["to"], "nur an mich" if r["only_me"] else "",
             {"high": "Wichtigkeit: Hoch", "normal": "Wichtigkeit: Normal", "low": "Wichtigkeit: Niedrig"}.get(
                 r["importance"], "")]
    return ", ".join(p for p in parts if p) or "Alle Nachrichten"


def _address_tests(header, entries):
    addrs = [e.lower() for e in entries if "@" in e.strip("@")]
    domains = [e.strip("@").lower() for e in entries if "@" not in e.strip("@") and e.strip("@")]
    return ('address :is %s %s' % (header, _list(addrs)) if addrs else "",
            'address :domain :is %s %s' % (header, _list(domains)) if domains else "")


def _any(tests):
    tests = [t for t in tests if t]
    return tests[0] if len(tests) == 1 else "anyof (%s)" % ",\n         ".join(tests) if tests else ""


def _rule(r, mine, trash):
    tests = []
    if split(r["from"]):
        tests.append('header :contains "from" %s' % _list(split(r["from"])))
    if r["subject"]:
        tests.append('header :contains "subject" %s' % _list(split(r["subject"])))
    if split(r["to"]):
        tests.append('header :contains ["to", "cc"] %s' % _list(split(r["to"])))
    if r["importance"] == "high":
        tests.append('anyof (header :is "importance" "high", header :matches "x-priority" ["1*", "2*"])')
    elif r["importance"] == "low":
        tests.append('anyof (header :is "importance" "low", header :matches "x-priority" ["4*", "5*"])')
    elif r["importance"] == "normal":
        tests.append('not anyof (header :is "importance" ["high", "low"], '
                     'header :matches "x-priority" ["1*", "2*", "4*", "5*"])')
    if r["only_me"]:
        tests += ['address :is "to" %s' % _list(mine), 'not header :matches "to" "*,*"', 'not exists "cc"']
    act = r["action"]
    if act == "move":
        body = 'fileinto :create %s;' % _q(r["folder"])
    elif act == "copy":
        body = 'fileinto :copy :create %s;' % _q(r["folder"])
    elif act == "forward":
        body = "\n  ".join("redirect %s%s;" % (":copy " if r["keep"] else "", _q(a)) for a in split(r["forward"]))
    else:
        body = "fileinto :create %s;" % _q(trash)
    cond = "true" if not tests else tests[0] if len(tests) == 1 else "allof (%s)" % ",\n         ".join(tests)
    return "# %s\nif %s {\n  %s\n}\n" % (_esc(rule_name(r)), cond, body)


def render(data, mine, trash, junk):
    """Das vollständige Skript. mine: eigene Adressen; trash/junk: Ordnernamen."""
    d = merged(data)
    out = [MARK + base64.b64encode(json.dumps(d, ensure_ascii=False).encode("utf-8")).decode(),
           "# Erzeugt von Outlook Web Access; Änderungen von Hand gehen beim nächsten Speichern verloren.",
           'require ["fileinto", "copy", "mailbox", "vacation"%s];' % (', "include"' if d["include"] else ""), ""]
    j = d["junk"]
    if j["on"]:
        safe_a, safe_d = _address_tests('"from"', j["safe"] + (j["contacts"] if j["trust_contacts"] else []))
        rcp = _any(_address_tests('["to", "cc"]', j["recipients"]))
        bad_a, bad_d = _address_tests('"from"', j["blocked"])
        # Eine Adresse geht vor einer Domäne, "sicher" geht vor "blockiert"
        spam = 'header :contains "x-spam-flag" "yes",\n         header :contains "x-spam" "yes"'
        good = _any([safe_a, rcp])
        domain_good = safe_d
        out.append("# Junk-E-Mail")
        out.append("if %s {\n  # vertrauenswürdig\n}" % (good or "false"))
        if bad_a:
            out.append("elsif %s {\n  fileinto :create %s;\n  stop;\n}" % (bad_a, _q(junk)))
        if domain_good:
            out.append("elsif %s {\n  # vertrauenswürdige Domäne\n}" % domain_good)
        out.append("elsif %s {\n  fileinto :create %s;\n  stop;\n}\n" % (
            "anyof (%s%s)" % (bad_d + ",\n         " if bad_d else "", spam), _q(junk)))
    o = d["oof"]
    if o["on"]:
        out.append("# Abwesenheits-Assistent: jeder Absender bekommt eine Antwort")
        out.append("vacation :days 60 :handle %s%s\n  :subject %s\n  %s;\n" % (
            _q("oof-" + (o["since"] or "1")), " :addresses " + _list(mine) if mine else "",
            _q("Abwesenheitsnotiz"), _text(o["text"])))
    for r in d["rules"]:
        if r["enabled"]:
            out.append(_rule(r, mine or [""], trash))
    if d["include"]:
        out.append("# vorher aktives Skript\ninclude :personal %s;" % _q(d["include"]))
    return "\n".join(out) + "\n"


def _text(s):
    lines = (s or "").replace("\r\n", "\n").split("\n")
    return "text:\n%s\n.\n" % "\n".join("." + x if x.startswith(".") else x for x in lines)


def load(cfg, user, password):
    c = Client(cfg, user, password)
    try:
        scripts = c.scripts()
        data = read_data(c.get(NAME)) if NAME in [n for n, _a in scripts] else merged({})
        active = [n for n, a in scripts if a]
        if active and active[0] != NAME:
            data["include"] = active[0]
        return data
    finally:
        c.close()


def save(cfg, user, password, data, mine, trash, junk):
    text = render(data, mine, trash, junk)
    c = Client(cfg, user, password)
    try:
        c.put(NAME, text)
        c.activate(NAME)
    finally:
        c.close()
