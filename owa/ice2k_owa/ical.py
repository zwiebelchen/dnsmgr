"""iCalendar (RFC 5545) und vCard 3.0 (RFC 2426) -- kleiner Leser/Schreiber.

Bewusst ohne Fremdbibliothek: Ein Objekt wird als Baum aus Komponenten
gelesen, die Weboberfläche ändert nur die Eigenschaften, die sie kennt,
und schreibt den Baum wieder heraus. Unbekannte Eigenschaften (von
Thunderbird, Outlook, Handys ...) bleiben dabei erhalten.
"""
import datetime as dt
import uuid
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError


class Prop:
    def __init__(self, name, value="", params=None):
        self.name = name.upper()
        self.value = value
        self.params = params or {}

    def param(self, key, default=""):
        return self.params.get(key.upper(), default)


class Component:
    def __init__(self, name):
        self.name = name.upper()
        self.props = []
        self.children = []

    # Eigenschaften
    def get(self, name):
        name = name.upper()
        for p in self.props:
            if p.name == name:
                return p
        return None

    def value(self, name, default=""):
        p = self.get(name)
        return p.value if p else default

    def all(self, name):
        name = name.upper()
        return [p for p in self.props if p.name == name]

    def set(self, name, value, params=None):
        """Setzt die (erste) Eigenschaft; leerer Wert entfernt sie."""
        name = name.upper()
        self.remove(name)
        if value not in (None, ""):
            self.props.append(Prop(name, value, params))

    def remove(self, name):
        name = name.upper()
        self.props = [p for p in self.props if p.name != name]

    def add(self, name, value, params=None):
        self.props.append(Prop(name, value, params))

    def first(self, name):
        name = name.upper()
        for c in self.children:
            if c.name == name:
                return c
        return None

    def walk(self, name):
        name = name.upper()
        out = []
        for c in self.children:
            if c.name == name:
                out.append(c)
            out.extend(c.walk(name))
        return out


# ---------------------------------------------------------------------
# Lesen und Schreiben
# ---------------------------------------------------------------------
def unfold(text):
    lines = []
    for raw in text.replace("\r\n", "\n").replace("\r", "\n").split("\n"):
        if raw[:1] in (" ", "\t") and lines:
            lines[-1] += raw[1:]
        elif raw.strip():
            lines.append(raw)
    return lines


def _split_unquoted(s, sep):
    out, cur, quoted = [], "", False
    for ch in s:
        if ch == '"':
            quoted = not quoted
            cur += ch
        elif ch == sep and not quoted:
            out.append(cur)
            cur = ""
        else:
            cur += ch
    out.append(cur)
    return out


def parse_line(line):
    # NAME;PARAM=a;PARAM2="b:c":VALUE
    colon, quoted = -1, False
    for i, ch in enumerate(line):
        if ch == '"':
            quoted = not quoted
        elif ch == ":" and not quoted:
            colon = i
            break
    if colon < 0:
        return None
    head, value = line[:colon], line[colon + 1:]
    parts = _split_unquoted(head, ";")
    name = parts[0]
    if "." in name:                 # vCard-Gruppen ("item1.EMAIL")
        name = name.split(".", 1)[1]
    params = {}
    for p in parts[1:]:
        if "=" in p:
            k, v = p.split("=", 1)
            params[k.upper()] = v.strip('"')
        else:                       # vCard 2.1: ";WORK;VOICE"
            params.setdefault("TYPE", "")
            params["TYPE"] = (params["TYPE"] + "," + p).strip(",")
    return Prop(name, value, params)


def parse(text):
    """Liest iCalendar oder vCard; liefert die äußerste Komponente."""
    stack, root = [], None
    for line in unfold(text):
        p = parse_line(line)
        if p is None:
            continue
        if p.name == "BEGIN":
            c = Component(p.value)
            if stack:
                stack[-1].children.append(c)
            else:
                root = c
            stack.append(c)
        elif p.name == "END":
            if stack:
                stack.pop()
        elif stack:
            stack[-1].props.append(p)
    return root


def parse_all(text):
    """Mehrere Objekte hintereinander (z. B. vCards in einer Datei)."""
    out, cur = [], []
    depth = 0
    for line in unfold(text):
        up = line.upper()
        if up.startswith("BEGIN:"):
            depth += 1
        cur.append(line)
        if up.startswith("END:"):
            depth -= 1
            if depth == 0:
                out.append(parse("\n".join(cur)))
                cur = []
    return [o for o in out if o]


def _fold(line):
    b = line.encode("utf-8")
    if len(b) <= 75:
        return line
    out, cur = [], ""
    for ch in line:
        if len((cur + ch).encode("utf-8")) > (75 if not out else 74):
            out.append(cur)
            cur = ch
        else:
            cur += ch
    out.append(cur)
    return "\r\n ".join(out)


def _param_value(v):
    return '"%s"' % v if any(c in v for c in ':;,') else v


def serialize(comp):
    lines = ["BEGIN:" + comp.name]
    for p in comp.props:
        head = p.name + "".join(";%s=%s" % (k, _param_value(v)) for k, v in p.params.items())
        lines.append(_fold(head + ":" + p.value))
    for c in comp.children:
        lines.append(serialize(c).rstrip("\r\n"))
    lines.append("END:" + comp.name)
    return "\r\n".join(lines) + "\r\n"


def escape(text):
    return (text.replace("\\", "\\\\").replace(";", "\\;").replace(",", "\\,")
            .replace("\r\n", "\n").replace("\n", "\\n"))


def unescape(text):
    out, i = "", 0
    while i < len(text):
        ch = text[i]
        if ch == "\\" and i + 1 < len(text):
            nxt = text[i + 1]
            out += "\n" if nxt in "nN" else nxt
            i += 2
            continue
        out += ch
        i += 1
    return out


def split_struct(value):
    """Strukturierte Werte (N, ADR, ORG) an unmaskierten Semikolons trennen."""
    parts, cur, i = [], "", 0
    while i < len(value):
        ch = value[i]
        if ch == "\\" and i + 1 < len(value):
            cur += value[i:i + 2]
            i += 2
            continue
        if ch == ";":
            parts.append(unescape(cur))
            cur = ""
        else:
            cur += ch
        i += 1
    parts.append(unescape(cur))
    return parts


def join_struct(parts):
    return ";".join(escape(p or "") for p in parts)


# ---------------------------------------------------------------------
# Zeiten
# ---------------------------------------------------------------------
# Windows-Zeitzonennamen, wie Outlook sie in TZID schreibt
WINDOWS_TZ = {
    "W. Europe Standard Time": "Europe/Berlin",
    "Central Europe Standard Time": "Europe/Budapest",
    "Romance Standard Time": "Europe/Paris",
    "GMT Standard Time": "Europe/London",
    "UTC": "UTC",
    "Eastern Standard Time": "America/New_York",
    "Pacific Standard Time": "America/Los_Angeles",
}


def zone(name, fallback):
    if not name:
        return fallback
    name = WINDOWS_TZ.get(name, name)
    try:
        return ZoneInfo(name)
    except (ZoneInfoNotFoundError, ValueError):
        # "/mozilla.org/20050126_1/Europe/Berlin" u. ä.
        for i in range(len(name)):
            if name[i] == "/":
                try:
                    return ZoneInfo(name[i + 1:])
                except (ZoneInfoNotFoundError, ValueError):
                    pass
        return fallback


def parse_time(prop, tz):
    """Liefert (datetime in tz, ganztägig?)."""
    v = prop.value.strip()
    if prop.param("VALUE").upper() == "DATE" or (len(v) == 8 and v.isdigit()):
        d = dt.datetime.strptime(v[:8], "%Y%m%d")
        return d.replace(tzinfo=tz), True
    utc = v.endswith("Z")
    v = v.rstrip("Z")
    d = dt.datetime.strptime(v[:15], "%Y%m%dT%H%M%S")
    if utc:
        return d.replace(tzinfo=dt.timezone.utc).astimezone(tz), False
    src = zone(prop.param("TZID"), tz)
    return d.replace(tzinfo=src).astimezone(tz), False


def fmt_utc(d):
    return d.astimezone(dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ")


def fmt_local(d):
    return d.strftime("%Y%m%dT%H%M%S")


def fmt_date(d):
    return d.strftime("%Y%m%d")


def parse_duration(v):
    v = v.strip()
    sign = -1 if v.startswith("-") else 1
    v = v.lstrip("+-").lstrip("P")
    days = secs = 0
    num = ""
    in_time = False
    for ch in v:
        if ch == "T":
            in_time = True
        elif ch.isdigit():
            num += ch
        else:
            n = int(num or 0)
            num = ""
            if ch == "W":
                days += 7 * n
            elif ch == "D":
                days += n
            elif ch == "H":
                secs += 3600 * n
            elif ch == "M" and in_time:
                secs += 60 * n
            elif ch == "S":
                secs += n
    return sign * dt.timedelta(days=days, seconds=secs)


def vtimezone(tzname, year):
    """VTIMEZONE für TZID aus der Zeitzonendatenbank (Regeln des Jahres)."""
    tz = ZoneInfo(tzname)
    comp = Component("VTIMEZONE")
    comp.add("TZID", tzname)

    def offset_str(td):
        s = int(td.total_seconds())
        sign = "+" if s >= 0 else "-"
        s = abs(s)
        return "%s%02d%02d" % (sign, s // 3600, (s % 3600) // 60)

    # Wechsel im Jahr suchen (stundenweise)
    changes = []
    t = dt.datetime(year, 1, 1, tzinfo=dt.timezone.utc)
    prev = t.astimezone(tz).utcoffset()
    while t.year == year:
        nt = t + dt.timedelta(hours=1)
        off = nt.astimezone(tz).utcoffset()
        if off != prev:
            changes.append((nt, prev, off))
            prev = off
        t = nt
    if not changes:
        std = Component("STANDARD")
        std.add("DTSTART", "19700101T000000")
        std.add("TZOFFSETFROM", offset_str(prev))
        std.add("TZOFFSETTO", offset_str(prev))
        comp.children.append(std)
        return comp
    for when, frm, to in changes:
        local = (when + frm).replace(tzinfo=None)      # Wandzeit vor dem Wechsel
        sub = Component("DAYLIGHT" if to > frm else "STANDARD")
        sub.add("DTSTART", fmt_local(local))
        sub.add("TZOFFSETFROM", offset_str(frm))
        sub.add("TZOFFSETTO", offset_str(to))
        # n-ter Wochentag im Monat
        nth = (local.day - 1) // 7 + 1
        last = (local + dt.timedelta(days=7)).month != local.month
        byday = ["MO", "TU", "WE", "TH", "FR", "SA", "SU"][local.weekday()]
        sub.add("RRULE", "FREQ=YEARLY;BYMONTH=%d;BYDAY=%s%s" % (local.month, "-1" if last else str(nth), byday))
        comp.children.append(sub)
    return comp


# ---------------------------------------------------------------------
# Termine
# ---------------------------------------------------------------------
BUSY = {"FREE": "Frei", "TENTATIVE": "Mit Vorbehalt", "BUSY": "Gebucht", "OOF": "Abwesend"}


class Event:
    """Ein Termin bzw. ein Vorkommen einer Serie, in Ortszeit."""

    def __init__(self):
        self.href = ""
        self.etag = ""
        self.uid = ""
        self.summary = ""
        self.location = ""
        self.description = ""
        self.start = None
        self.end = None
        self.allday = False
        self.busy = "BUSY"
        self.recurring = False
        self.rrule = ""
        self.importance = ""

    def label(self):
        s = self.summary or "(Kein Betreff)"
        if self.location:
            s += " (%s)" % self.location
        return s


def events_from(text, tz, href="", etag=""):
    cal = parse(text)
    out = []
    if not cal:
        return out
    for ve in cal.walk("VEVENT"):
        ds = ve.get("DTSTART")
        if not ds:
            continue
        e = Event()
        e.href, e.etag = href, etag
        e.uid = ve.value("UID")
        e.summary = unescape(ve.value("SUMMARY"))
        e.location = unescape(ve.value("LOCATION"))
        e.description = unescape(ve.value("DESCRIPTION"))
        e.start, e.allday = parse_time(ds, tz)
        de = ve.get("DTEND")
        if de:
            e.end, _ = parse_time(de, tz)
        elif ve.get("DURATION"):
            e.end = e.start + parse_duration(ve.value("DURATION"))
        else:
            e.end = e.start + (dt.timedelta(days=1) if e.allday else dt.timedelta(0))
        busy = ve.value("X-MICROSOFT-CDO-BUSYSTATUS").upper()
        if busy in BUSY:
            e.busy = busy
        elif ve.value("TRANSP").upper() == "TRANSPARENT":
            e.busy = "FREE"
        e.rrule = ve.value("RRULE")
        e.recurring = bool(e.rrule or ve.get("RECURRENCE-ID"))
        prio = ve.value("PRIORITY")
        if prio.isdigit() and int(prio) in range(1, 5):
            e.importance = "high"
        elif prio.isdigit() and int(prio) >= 6:
            e.importance = "low"
        out.append(e)
    return out


def expand_rrule(e, range_start, range_end):
    """Notbehelf, falls der Server Serien nicht selbst aufgelöst hat."""
    if not e.rrule:
        return [e]
    try:
        from dateutil.rrule import rrulestr
    except ImportError:
        return [e]
    length = e.end - e.start
    start = e.start.replace(tzinfo=None)
    rule = rrulestr(e.rrule, dtstart=start)
    out = []
    lo = (range_start - length).replace(tzinfo=None)
    for occ in rule.between(lo, range_end.replace(tzinfo=None), inc=True):
        n = Event()
        n.__dict__.update(e.__dict__)
        n.start = occ.replace(tzinfo=e.start.tzinfo)
        n.end = n.start + length
        out.append(n)
    return out


def new_calendar(tzname):
    cal = Component("VCALENDAR")
    cal.add("VERSION", "2.0")
    cal.add("PRODID", "-//ice2k//Outlook Web Access//DE")
    ev = Component("VEVENT")
    ev.add("UID", str(uuid.uuid4()))
    cal.children.append(ev)
    return cal


def apply_event(cal, form, tzname):
    """Schreibt die Felder des Terminformulars in den (ersten) VEVENT."""
    ev = cal.first("VEVENT")
    now = dt.datetime.now(dt.timezone.utc)
    ev.set("DTSTAMP", fmt_utc(now))
    ev.set("LAST-MODIFIED", fmt_utc(now))
    if not ev.get("CREATED"):
        ev.add("CREATED", fmt_utc(now))
    ev.set("SUMMARY", escape(form["summary"]))
    ev.set("LOCATION", escape(form["location"]))
    ev.set("DESCRIPTION", escape(form["description"]))
    ev.remove("DURATION")
    if form["allday"]:
        ev.set("DTSTART", fmt_date(form["start"]), {"VALUE": "DATE"})
        ev.set("DTEND", fmt_date(form["end"]), {"VALUE": "DATE"})
    else:
        ev.set("DTSTART", fmt_local(form["start"]), {"TZID": tzname})
        ev.set("DTEND", fmt_local(form["end"]), {"TZID": tzname})
    busy = form.get("busy", "BUSY")
    ev.set("X-MICROSOFT-CDO-BUSYSTATUS", busy)
    ev.set("TRANSP", "TRANSPARENT" if busy == "FREE" else "OPAQUE")
    imp = form.get("importance", "")
    ev.set("PRIORITY", "1" if imp == "high" else "9" if imp == "low" else "")
    if "rrule" in form:
        ev.set("RRULE", form["rrule"])
    seq = ev.value("SEQUENCE")
    ev.set("SEQUENCE", str(int(seq) + 1) if seq.isdigit() else "0")
    # VTIMEZONE für die verwendete Zone ergänzen
    if not form["allday"]:
        have = [c.value("TZID") for c in cal.children if c.name == "VTIMEZONE"]
        if tzname not in have:
            cal.children.insert(0, vtimezone(tzname, form["start"].year))
    return cal


# ---------------------------------------------------------------------
# Aufgaben (VTODO), ab Exchange 2003
# ---------------------------------------------------------------------
TASK_STATUS = [("NEEDS-ACTION", "Nicht begonnen"), ("IN-PROCESS", "In Bearbeitung"), ("COMPLETED", "Erledigt"),
               ("WAITING", "Wartet auf jemand anderen"), ("DEFERRED", "Zurückgestellt")]


class Task:
    def __init__(self):
        self.href = self.etag = self.summary = self.description = self.importance = ""
        self.start = self.due = None         # Datum
        self.status = "NEEDS-ACTION"
        self.percent = 0

    @property
    def done(self):
        return self.status == "COMPLETED"

    @property
    def status_text(self):
        return dict(TASK_STATUS).get(self.status, "")


def tasks_from(text, tz, href="", etag=""):
    out = []
    cal = parse(text)
    for vt in cal.walk("VTODO") if cal else []:
        t = Task()
        t.href, t.etag = href, etag
        t.summary, t.description = unescape(vt.value("SUMMARY")), unescape(vt.value("DESCRIPTION"))
        for key, attr in (("DTSTART", "start"), ("DUE", "due")):
            p = vt.get(key)
            if p:
                setattr(t, attr, parse_time(p, tz)[0].date())
        # Outlooks "Wartet" und "Zurückgestellt" kennt iCalendar nicht
        s = vt.value("X-ICE2K-TASK-STATUS").upper() or vt.value("STATUS").upper()
        if vt.value("STATUS").upper() == "COMPLETED" or vt.get("COMPLETED"):
            s = "COMPLETED"
        t.status = s if s in dict(TASK_STATUS) else "NEEDS-ACTION"
        pc = vt.value("PERCENT-COMPLETE")
        t.percent = 100 if t.done else min(100, int(pc)) if pc.isdigit() else 0
        prio = vt.value("PRIORITY")
        if prio.isdigit() and int(prio):
            t.importance = "high" if int(prio) < 5 else "low" if int(prio) > 5 else ""
        out.append(t)
    return out


def new_todo():
    cal = Component("VCALENDAR")
    cal.add("VERSION", "2.0")
    cal.add("PRODID", "-//ice2k//Outlook Web Access//DE")
    vt = Component("VTODO")
    vt.add("UID", str(uuid.uuid4()))
    cal.children.append(vt)
    return cal


def apply_task(cal, t):
    vt = cal.first("VTODO")
    now = fmt_utc(dt.datetime.now(dt.timezone.utc))
    vt.set("DTSTAMP", now)
    vt.set("LAST-MODIFIED", now)
    vt.set("SUMMARY", escape(t.summary))
    vt.set("DESCRIPTION", escape(t.description))
    vt.remove("DURATION")
    for key, d in (("DTSTART", t.start), ("DUE", t.due)):
        vt.set(key, d.strftime("%Y%m%d") if d else "", {"VALUE": "DATE"})
    vt.set("PRIORITY", {"high": "1", "low": "9"}.get(t.importance, ""))
    vt.set("STATUS", "NEEDS-ACTION" if t.status in ("WAITING", "DEFERRED") else t.status)
    vt.set("X-ICE2K-TASK-STATUS", t.status if t.status in ("WAITING", "DEFERRED") else "")
    vt.set("PERCENT-COMPLETE", str(100 if t.done else t.percent))
    if t.done and not vt.get("COMPLETED"):
        vt.set("COMPLETED", now)
    elif not t.done:
        vt.remove("COMPLETED")
    return cal


RRULES = [
    ("", "Keine"),
    ("FREQ=DAILY", "Täglich"),
    ("FREQ=WEEKLY", "Wöchentlich"),
    ("FREQ=WEEKLY;INTERVAL=2", "Alle zwei Wochen"),
    ("FREQ=MONTHLY", "Monatlich"),
    ("FREQ=YEARLY", "Jährlich"),
]


# ---------------------------------------------------------------------
# Kontakte (vCard 3.0)
# ---------------------------------------------------------------------
# Telefonarten wie im Formular von Outlook Web Access
PHONES = [
    ("work", "Telefon Geschäft 1", "WORK,VOICE"),
    ("home", "Telefon Privat 1", "HOME,VOICE"),
    ("cell", "Mobiltelefon", "CELL"),
    ("assistant", "Telefon Sekretariat", "X-ASSISTANT"),
    ("work2", "Telefon Geschäft 2", "WORK,VOICE,X-2"),
    ("home2", "Telefon Privat 2", "HOME,VOICE,X-2"),
    ("workfax", "Fax geschäftlich", "WORK,FAX"),
    ("homefax", "Fax privat", "HOME,FAX"),
    ("pager", "Pager", "PAGER"),
    ("car", "Autotelefon", "CAR"),
    ("other", "Weiteres Telefon", "VOICE"),
]
ADDRS = [("work", "Adresse geschäftlich", "WORK"), ("home", "Adresse privat", "HOME"), ("other", "Weitere Adresse", "")]
EMAILS = [("email1", "E-Mail"), ("email2", "E-Mail 2"), ("email3", "E-Mail 3")]
FILE_AS = [("ln", "Nachn., Vorn."), ("fn", "Vorn. Nachn."), ("org", "Firma"), ("lnorg", "Nachn., Vorn. (Firma)")]


def _types(p):
    t = p.param("TYPE").upper().replace(" ", "")
    return set(x for x in t.split(",") if x)


class Contact:
    def __init__(self):
        self.href = ""
        self.etag = ""
        self.uid = ""
        self.fields = {}

    def get(self, k):
        return self.fields.get(k, "")

    def display(self):
        return self.get("fileas_text") or self.get("fn") or self.get("email1") or "(Ohne Namen)"


def contact_from(card, href="", etag=""):
    c = Contact()
    c.href, c.etag = href, etag
    if not card:
        return c
    f = c.fields
    c.uid = card.value("UID")
    n = split_struct(card.value("N")) + [""] * 5
    f["last"], f["first"], f["middle"] = n[0], n[1], n[2]
    f["fn"] = unescape(card.value("FN"))
    org = split_struct(card.value("ORG")) + [""]
    f["company"], f["department"] = org[0], org[1]
    f["title"] = unescape(card.value("TITLE"))
    f["role"] = unescape(card.value("ROLE"))
    f["nickname"] = unescape(card.value("NICKNAME"))
    f["office"] = unescape(card.value("X-MS-OFFICE"))
    f["manager"] = unescape(card.value("X-MS-MANAGER"))
    f["assistant_name"] = unescape(card.value("X-MS-ASSISTANT"))
    f["spouse"] = unescape(card.value("X-MS-SPOUSE"))
    f["fburl"] = card.value("FBURL")
    f["url"] = card.value("URL")
    f["note"] = unescape(card.value("NOTE"))
    f["fileas"] = card.value("X-ICE2K-FILEAS") or "ln"
    used = set()
    for key, _label, spec in PHONES:
        want = set(spec.split(","))
        for p in card.all("TEL"):
            if id(p) in used:
                continue
            t = _types(p)
            if key == "other":
                ok = True
            elif "X-2" in want:
                ok = want - {"X-2"} <= t and "X-2" in t
            else:
                ok = want <= t and "X-2" not in t
                if key in ("work", "home") and "FAX" in t:
                    ok = False
            if ok:
                f["tel_" + key] = p.value
                used.add(id(p))
                break
    used = set()
    for key, _label, spec in ADDRS:
        for p in card.all("ADR"):
            if id(p) in used:
                continue
            t = _types(p)
            if (spec and spec in t) or (not spec):
                a = split_struct(p.value) + [""] * 7
                f["adr_%s_street" % key] = a[2]
                f["adr_%s_city" % key] = a[3]
                f["adr_%s_region" % key] = a[4]
                f["adr_%s_zip" % key] = a[5]
                f["adr_%s_country" % key] = a[6]
                if "PREF" in t:
                    f["adr_postal"] = key
                used.add(id(p))
                break
    mails = card.all("EMAIL")
    for i, (key, _label) in enumerate(EMAILS):
        if i < len(mails):
            f[key] = mails[i].value
            f[key + "_name"] = unescape(mails[i].param("X-NAME"))
    f["fileas_text"] = file_as(f)
    return c


def file_as(f):
    last, first, org = f.get("last", ""), f.get("first", ""), f.get("company", "")
    mode = f.get("fileas", "ln")
    if mode == "fn":
        s = (first + " " + last).strip()
    elif mode == "org":
        s = org
    elif mode == "lnorg":
        s = ", ".join(x for x in (last, first) if x) + (" (%s)" % org if org else "")
    else:
        s = ", ".join(x for x in (last, first) if x)
    return s or f.get("fn", "") or org


def new_card():
    card = Component("VCARD")
    card.add("VERSION", "3.0")
    card.add("PRODID", "-//ice2k//Outlook Web Access//DE")
    card.add("UID", str(uuid.uuid4()))
    return card


def apply_contact(card, f):
    """Schreibt die Formularfelder in die vCard; Fremdes bleibt erhalten."""
    card.set("N", join_struct([f.get("last", ""), f.get("first", ""), f.get("middle", ""), "", ""]))
    fn = (f.get("first", "") + " " + f.get("middle", "") + " " + f.get("last", "")).split()
    card.set("FN", escape(" ".join(fn) or f.get("company", "") or f.get("email1", "") or "Unbenannt"))
    if f.get("company") or f.get("department"):
        card.set("ORG", join_struct([f.get("company", ""), f.get("department", "")]).rstrip(";"))
    else:
        card.remove("ORG")
    for prop, key in (("TITLE", "title"), ("ROLE", "role"), ("NICKNAME", "nickname"), ("X-MS-OFFICE", "office"),
                      ("X-MS-MANAGER", "manager"), ("X-MS-ASSISTANT", "assistant_name"), ("X-MS-SPOUSE", "spouse"),
                      ("NOTE", "note")):
        card.set(prop, escape(f.get(key, "")))
    card.set("FBURL", f.get("fburl", ""))
    card.set("URL", f.get("url", ""))
    card.set("X-ICE2K-FILEAS", f.get("fileas", "ln"))
    card.remove("TEL")
    for key, _label, spec in PHONES:
        v = f.get("tel_" + key, "").strip()
        if v:
            card.add("TEL", v, {"TYPE": spec})
    card.remove("ADR")
    for key, _label, spec in ADDRS:
        parts = [f.get("adr_%s_%s" % (key, x), "") for x in ("street", "city", "region", "zip", "country")]
        if any(parts):
            types = [spec] if spec else []
            if f.get("adr_postal") == key:
                types.append("PREF")
            params = {"TYPE": ",".join(types)} if types else {}
            card.add("ADR", join_struct(["", ""] + parts), params)
    card.remove("EMAIL")
    for key, _label in EMAILS:
        v = f.get(key, "").strip()
        if v:
            params = {"TYPE": "INTERNET"}
            if f.get(key + "_name"):
                params["X-NAME"] = f.get(key + "_name")
            card.add("EMAIL", v, params)
    card.set("REV", fmt_utc(dt.datetime.now(dt.timezone.utc)))
    return card
