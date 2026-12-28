"""Postfach über IMAP (Dovecot) -- Ordner, Listen, Nachrichten.

Die Oberfläche zeigt die Ordner mit den deutschen Namen von Exchange
2000. Gefunden werden die Sonderordner über SPECIAL-USE (RFC 6154), sonst
über gängige Namen; fehlen sie, werden sie mit dem deutschen Namen
angelegt.
"""
import base64
import email
import email.policy
import email.utils
import imaplib
import re
from email.header import decode_header, make_header

# ---------------------------------------------------------------------
# Modified UTF-7 (RFC 3501, 5.1.3)
# ---------------------------------------------------------------------


def utf7_encode(s):
    out, buf = [], ""

    def flush():
        nonlocal buf
        if buf:
            b = base64.b64encode(buf.encode("utf-16-be")).decode().rstrip("=").replace("/", ",")
            out.append("&" + b + "-")
            buf = ""

    for ch in s:
        if 0x20 <= ord(ch) <= 0x7E:
            flush()
            out.append("&-" if ch == "&" else ch)
        else:
            buf += ch
    flush()
    return "".join(out)


def utf7_decode(s):
    out, i = [], 0
    while i < len(s):
        ch = s[i]
        if ch == "&":
            j = s.find("-", i)
            if j < 0:
                out.append(s[i:])
                break
            if j == i + 1:
                out.append("&")
            else:
                b = s[i + 1:j].replace(",", "/")
                b += "=" * (-len(b) % 4)
                try:
                    out.append(base64.b64decode(b).decode("utf-16-be"))
                except Exception:
                    out.append(s[i:j + 1])
            i = j + 1
        else:
            out.append(ch)
            i += 1
    return "".join(out)


# Farbige Kennzeichnungen (Exchange 2003). IMAP kennt nur "gekennzeichnet";
# die Farbe steht wie bei Apple Mail in drei Schlüsselwörtern, damit andere
# Programme dieselbe Farbe zeigen.
FLAG_BITS = {"red": 0, "orange": 1, "yellow": 2, "green": 3, "blue": 4, "purple": 5}
FLAG_NAMES = [("red", "Rote Kennzeichnung"), ("blue", "Blaue Kennzeichnung"), ("yellow", "Gelbe Kennzeichnung"),
              ("green", "Grüne Kennzeichnung"), ("orange", "Orange Kennzeichnung"), ("purple", "Lila Kennzeichnung")]
FLAG_DONE = "$FlagComplete"


def flag_color(flags):
    """"" (keine), eine Farbe oder "complete" """
    low = [f.lower() for f in flags]
    if "\\flagged" in low:
        n = sum(1 << i for i in range(3) if "$mailflagbit%d" % i in low)
        return next((c for c, b in FLAG_BITS.items() if b == n), "red")
    return "complete" if FLAG_DONE.lower() in low else ""


def _q(name):
    return '"' + name.replace("\\", "\\\\").replace('"', '\\"') + '"'


# ---------------------------------------------------------------------
# Sonderordner
# ---------------------------------------------------------------------
SPECIAL = {
    "inbox": ("Posteingang", None, ("INBOX",)),
    "drafts": ("Entwürfe", "\\Drafts", ("Entwürfe", "Drafts", "Entwurf")),
    "sent": ("Gesendete Objekte", "\\Sent", ("Gesendete Objekte", "Sent", "Sent Items", "Sent Messages", "Gesendet")),
    "trash": ("Gelöschte Objekte", "\\Trash", ("Gelöschte Objekte", "Trash", "Deleted Items", "Papierkorb")),
    "junk": ("Junk-E-Mail", "\\Junk", ("Junk-E-Mail", "Junk", "Spam")),
    "outbox": ("Postausgang", None, ("Postausgang", "Outbox")),
}
# Symbole im Ordnerbaum und in der Titelzeile
ICONS = {
    "inbox": ("tree-inbox.gif", "icon-folder-inbox.gif"),
    "drafts": ("tree-folder.gif", "icon-folder-drafts.gif"),
    "sent": ("tree-sent_itm.gif", "icon-folder.gif"),
    "trash": ("tree-deleted.gif", "icon-folder-deleted.gif"),
    "junk": ("tree-folder.gif", "icon-folder.gif"),
    "outbox": ("tree-outbox.gif", "icon-folder-outbox.gif"),
    "": ("tree-folder.gif", "icon-folder.gif"),
}
# Exchange 2003 hat eigene Symbole für Entwürfe und Junk-E-Mail
ICONS03 = {"drafts": "drafts.gif", "junk": "junkemail.gif", "inbox": "inbox.gif", "sent": "sent-items.gif",
           "trash": "deleted.gif", "outbox": "outbox.gif", "": "icon-folder.gif"}


class Folder:
    def __init__(self, raw, flags, delim):
        self.raw = raw                       # Name auf dem Server (UTF-7)
        self.name = utf7_decode(raw)
        self.flags = flags
        self.delim = delim or "/"
        self.role = ""
        self.unseen = 0

    @property
    def display(self):
        if self.role in SPECIAL:
            return SPECIAL[self.role][0]
        return self.name.split(self.delim)[-1]

    @property
    def depth(self):
        return self.name.count(self.delim)

    @property
    def tree_icon(self):
        return ICONS.get(self.role, ICONS[""])[0]

    @property
    def icon03(self):
        return ICONS03.get(self.role, ICONS03[""])

    @property
    def title_icon(self):
        return ICONS.get(self.role, ICONS[""])[1]


class LoginFailed(Exception):
    pass


class Mailbox:
    def __init__(self, cfg, user, password):
        self.cfg = cfg
        try:
            self.imap = imaplib.IMAP4(cfg["imap_host"], int(cfg["imap_port"]))
        except OSError as e:
            raise ConnectionError("IMAP-Server nicht erreichbar: %s" % e)
        try:
            self.imap.login(user, password)
        except imaplib.IMAP4.error:
            raise LoginFailed()
        self._folders = None
        self.selected = None

    def close(self):
        try:
            self.imap.logout()
        except Exception:
            pass

    # Ordner -----------------------------------------------------------
    def folders(self, refresh=False):
        if self._folders is not None and not refresh:
            return self._folders
        typ, data = self.imap._simple_command("LIST", '""', '"*"', "RETURN", "(SPECIAL-USE)")
        typ, data = self.imap._untagged_response(typ, data, "LIST")
        if typ != "OK" or not data or data == [None]:
            typ, data = self.imap.list()
        out = []
        for item in data or []:
            if item is None:
                continue
            if isinstance(item, tuple):          # Name als Literal
                head, lit = item
                line = head.decode("utf-8", "replace")
                name = lit.decode("utf-8", "replace")
                m = re.match(r'\((.*?)\) (NIL|"(?:[^"\\]|\\.)*") ', line)
            else:
                line = item.decode("utf-8", "replace")
                m = re.match(r'\((.*?)\) (NIL|"(?:[^"\\]|\\.)*") (.*)$', line)
                if not m:
                    continue
                name = m.group(3)
                if name.startswith('"'):
                    name = name[1:-1].replace('\\"', '"').replace("\\\\", "\\")
            if not m:
                continue
            flags = m.group(1).split()
            delim = None if m.group(2) == "NIL" else m.group(2)[1:-1].replace("\\\\", "\\")
            if "\\Noselect" in flags or "\\NonExistent" in flags:
                continue
            out.append(Folder(name, flags, delim))
        # Rollen
        taken = set()
        for role, (_disp, flag, names) in SPECIAL.items():
            hit = None
            for f in out:
                if f.role:
                    continue
                if role == "inbox" and f.raw.upper() == "INBOX":
                    hit = f
                elif flag and flag in f.flags:
                    hit = f
                if hit:
                    break
            if not hit:
                for n in names[1:] if role != "inbox" else ():
                    for f in out:
                        if not f.role and f.name.lower() == n.lower():
                            hit = f
                            break
                    if hit:
                        break
            if hit:
                hit.role = role
                taken.add(role)
        order = ["inbox", "drafts", "sent", "trash", "junk", "outbox"]
        out.sort(key=lambda f: (order.index(f.role) if f.role in order else 99, f.name.lower()))
        self._folders = out
        return out

    def folder(self, raw):
        for f in self.folders():
            if f.raw == raw:
                return f
        return None

    def special(self, role, create=True):
        for f in self.folders():
            if f.role == role:
                return f
        if not create:
            return None
        raw = utf7_encode(SPECIAL[role][0])
        self.imap.create(_q(raw))
        self.imap.subscribe(_q(raw))
        self.folders(refresh=True)
        f = self.folder(raw)
        if f:
            f.role = role
        return f

    def create_folder(self, parent_raw, name):
        parent = self.folder(parent_raw) if parent_raw else None
        if parent and parent.raw.upper() != "INBOX":
            raw = parent.raw + parent.delim + utf7_encode(name)
        else:
            raw = utf7_encode(name)
        typ, data = self.imap.create(_q(raw))
        if typ != "OK":
            raise RuntimeError(data[0].decode("utf-8", "replace") if data else "Fehler")
        self.imap.subscribe(_q(raw))
        self.folders(refresh=True)

    def unseen_counts(self):
        for f in self.folders():
            try:
                typ, data = self.imap.status(_q(f.raw), "(UNSEEN)")
                m = re.search(rb"UNSEEN (\d+)", data[0] or b"")
                f.unseen = int(m.group(1)) if m else 0
            except Exception:
                f.unseen = 0

    def select(self, raw, readonly=False):
        if self.selected != (raw, readonly):
            typ, data = self.imap.select(_q(raw), readonly=readonly)
            if typ != "OK":
                raise KeyError(raw)
            self.selected = (raw, readonly)

    # Listen -----------------------------------------------------------
    def uids(self, raw, sort="date", reverse=True):
        self.select(raw, readonly=True)
        crit = {"date": "ARRIVAL", "from": "FROM", "subject": "SUBJECT", "size": "SIZE"}.get(sort, "ARRIVAL")
        try:
            typ, data = self.imap.uid("SORT", "(%s%s)" % ("REVERSE " if reverse else "", crit), "UTF-8", "ALL")
            if typ == "OK":
                return [int(x) for x in (data[0] or b"").split()]
        except imaplib.IMAP4.error:
            pass
        typ, data = self.imap.uid("SEARCH", None, "ALL")
        u = [int(x) for x in (data[0] or b"").split()]
        return list(reversed(u)) if reverse else u

    def summaries(self, raw, uids):
        if not uids:
            return []
        self.select(raw, readonly=True)
        typ, data = self.imap.uid(
            "FETCH", ",".join(str(u) for u in uids),
            "(UID FLAGS RFC822.SIZE INTERNALDATE BODY.PEEK[HEADER.FIELDS (FROM TO CC SUBJECT DATE "
            "X-PRIORITY IMPORTANCE CONTENT-TYPE)])")
        found = {}
        for item in data or []:
            if not isinstance(item, tuple):
                continue
            meta = item[0].decode("utf-8", "replace")
            m = re.search(r"UID (\d+)", meta)
            if not m:
                continue
            uid = int(m.group(1))
            flags = re.search(r"FLAGS \((.*?)\)", meta)
            size = re.search(r"RFC822\.SIZE (\d+)", meta)
            idate = re.search(r'INTERNALDATE "([^"]+)"', meta)
            msg = email.message_from_bytes(item[1], policy=email.policy.compat32)
            found[uid] = Summary(uid, msg, flags.group(1).split() if flags else [],
                                 int(size.group(1)) if size else 0, idate.group(1) if idate else "")
        return [found[u] for u in uids if u in found]

    # Einzelne Nachricht ----------------------------------------------
    def fetch(self, raw, uid, mark_seen=True):
        self.select(raw)
        typ, data = self.imap.uid("FETCH", str(uid), "(FLAGS BODY.PEEK[])")
        body = None
        flags = []
        for item in data or []:
            if isinstance(item, tuple):
                body = item[1]
                fm = re.search(r"FLAGS \((.*?)\)", item[0].decode("utf-8", "replace"))
                flags = fm.group(1).split() if fm else []
        if body is None:
            raise KeyError(uid)
        if mark_seen and "\\Seen" not in flags:
            self.imap.uid("STORE", str(uid), "+FLAGS", "(\\Seen)")
        return email.message_from_bytes(body, policy=email.policy.default), flags

    def set_flag(self, raw, uids, flag, on=True):
        if not uids:
            return
        self.select(raw)
        self.imap.uid("STORE", ",".join(str(u) for u in uids), "+FLAGS" if on else "-FLAGS", "(%s)" % flag)

    def set_color(self, raw, uids, color):
        """Kennzeichnung setzen: Farbe, "complete" oder "" (löschen)."""
        if not uids:
            return
        self.select(raw)
        s = ",".join(str(u) for u in uids)
        bits = FLAG_BITS.get(color)
        self.imap.uid("STORE", s, "-FLAGS", "(\\Flagged $MailFlagBit0 $MailFlagBit1 $MailFlagBit2 %s)" % FLAG_DONE)
        if color == "complete":
            self.imap.uid("STORE", s, "+FLAGS", "(%s)" % FLAG_DONE)
        elif bits is not None:
            self.imap.uid("STORE", s, "+FLAGS", "(%s)" % " ".join(
                ["\\Flagged"] + ["$MailFlagBit%d" % i for i in range(3) if bits & (1 << i)]))

    def search(self, raw, sender="", to="", subject="", body=False):
        """Erweiterte Suche: alle angegebenen Merkmale müssen zutreffen."""
        self.select(raw, readonly=True)
        crit, args = [], []

        def lit(key, text):
            crit.append(key)
            args.append(text.encode("utf-8"))
        if sender:
            lit("FROM", sender)
        if to:
            crit.append("OR")
            lit("TO", to)
            lit("CC", to)
        for w in subject.split():
            if body:
                crit.append("OR")
                lit("SUBJECT", w)
                lit("BODY", w)
            else:
                lit("SUBJECT", w)
        # Literale statt Zeichenketten in Anführungszeichen: beliebiger Text
        line, rest = "CHARSET UTF-8", list(args)
        parts = []
        for c in crit:
            line += " " + c
            if c != "OR":
                t = rest.pop(0)
                parts.append((line, t))
                line = ""
        if not parts:
            return []
        typ, data = _literal_search(self.imap, parts)
        return [int(x) for x in (data[0] or b"").split()] if typ == "OK" and data else []

    def move(self, raw, uids, target_raw):
        if not uids or raw == target_raw:
            return
        self.select(raw)
        s = ",".join(str(u) for u in uids)
        typ, _ = self.imap.uid("MOVE", s, _q(target_raw))
        if typ != "OK":
            self.imap.uid("COPY", s, _q(target_raw))
            self.imap.uid("STORE", s, "+FLAGS", "(\\Deleted)")
            self.imap.expunge()

    def copy(self, raw, uids, target_raw):
        if not uids:
            return
        self.select(raw)
        self.imap.uid("COPY", ",".join(str(u) for u in uids), _q(target_raw))

    def delete(self, raw, uids):
        """Wie Outlook: in "Gelöschte Objekte"; dort endgültig."""
        trash = self.special("trash")
        if trash and trash.raw != raw:
            self.move(raw, uids, trash.raw)
            return
        self.select(raw)
        self.imap.uid("STORE", ",".join(str(u) for u in uids), "+FLAGS", "(\\Deleted)")
        self.imap.expunge()

    def expunge(self, raw, uids):
        """Endgültig löschen (Umschalt+Löschen)"""
        if not uids:
            return
        self.select(raw)
        s = ",".join(str(u) for u in uids)
        self.imap.uid("STORE", s, "+FLAGS", "(\\Deleted)")
        self.imap.uid("EXPUNGE", s)

    def empty(self, raw):
        self.select(raw)
        self.imap.store("1:*", "+FLAGS", "(\\Deleted)")
        self.imap.expunge()

    def append(self, raw, msg_bytes, flags="(\\Seen)"):
        typ, data = self.imap.append(_q(raw), flags, imaplib.Time2Internaldate(__import__("time").time()), msg_bytes)
        if typ != "OK":
            raise RuntimeError("Speichern im Ordner fehlgeschlagen")


def _literal_search(imap, parts):
    """UID SEARCH mit Literalen; imaplib kann je Befehl nur eines."""
    tag = imap._new_tag()
    imap.tagged_commands[tag] = None
    imap.untagged_responses.pop("SEARCH", None)
    first = True
    for head, text in parts:
        imap.send((tag + b" UID SEARCH " if first else b"") + head.encode() + b" {%d}\r\n" % len(text))
        first = False
        while imap._get_response():              # bis zur Aufforderung "+"
            if imap.tagged_commands.get(tag):
                imap.tagged_commands.pop(tag)
                return "NO", []
        imap.send(text)
    imap.send(b"\r\n")
    typ, data = imap._command_complete("UID", tag)
    return imap._untagged_response(typ, data, "SEARCH")


def decode(value):
    if not value:
        return ""
    try:
        return str(make_header(decode_header(value)))
    except Exception:
        return value


def topic(subject):
    """Unterhaltung wie bei Exchange: der Betreff ohne AW:, WG: usw."""
    return re.sub(r"^((AW|WG|RE|FW|FWD)\s*:\s*)+", "", subject or "", flags=re.I).strip()


class Summary:
    def __init__(self, uid, msg, flags, size, idate):
        self.uid = uid
        self.flags = flags
        self.size = size
        self.seen = "\\Seen" in flags
        self.flagged = "\\Flagged" in flags
        self.color = flag_color(flags)
        self.forwarded = "$forwarded" in [x.lower() for x in flags]
        self.answered = "\\Answered" in flags
        self.draft = "\\Draft" in flags
        frm = email.utils.getaddresses([decode(msg.get("From", ""))])
        self.sender = (frm[0][0] or frm[0][1]) if frm else ""
        to = email.utils.getaddresses([decode(msg.get("To", ""))])
        self.to = "; ".join(n or a for n, a in to)
        self.subject = decode(msg.get("Subject", ""))
        self.topic = topic(self.subject)
        try:
            self.date = email.utils.parsedate_to_datetime(msg.get("Date"))
        except Exception:
            self.date = None
        if self.date is None and idate:
            try:
                self.date = email.utils.parsedate_to_datetime(idate.replace("-", " ", 2))
            except Exception:
                self.date = None
        ct = (msg.get("Content-Type") or "").lower()
        self.attachment = ct.startswith("multipart/mixed") or ct.startswith("multipart/report")
        prio = (msg.get("X-Priority") or "").strip()[:1]
        imp = (msg.get("Importance") or "").lower()
        self.importance = "high" if prio in ("1", "2") or imp == "high" else "low" if prio in ("4", "5") or imp == "low" else ""


def size_text(n):
    if n < 1024:
        return "%d B" % n
    if n < 1024 * 1024:
        return "%d KB" % ((n + 1023) // 1024)
    return "%.1f MB" % (n / 1024.0 / 1024.0)
