"""Seiten und Funktionen von Outlook Web Access 2003.

Neu gegenüber 2000: Anmeldeseite, Lesebereich, zweizeilige und gruppierte
Ansichten, farbige Kennzeichnungen, Suche, Aufgaben, Regeln, Abwesenheits-
Assistent, Junk-E-Mail-Listen, Farbschemas, Signatur, HTML-Editor,
Blockieren externer Inhalte, Lesebestätigungen und Meldung neuer Post.

Die Beschriftungen folgen der deutschen Originaloberfläche und deren Hilfe.
"""
import base64
import datetime as dt
import json
import re
import smtplib
from email.message import Message
from email.utils import formataddr, formatdate, getaddresses, make_msgid, parsedate_to_datetime
from functools import wraps

from flask import Response, abort, g, redirect, render_template, request, url_for

from . import ical, imapmail, sanitize, sieve, web
from .dav import DavError
from .web import bp

THEMES = [(0, "Blau (Standard)"), (1, "Olivgrün"), (2, "Silber"), (3, "Burgund"), (4, "Dunkelblau")]
VIEWS = [("messages", "Nachrichten"), ("unread", "Ungelesene Nachrichten"), ("twoline", "Zweizeilige E-Mail-Ansicht"),
         ("bysender", "Nach Absender"), ("bysubject", "Nach Betreff"), ("byconv", "Nach Unterhaltung"),
         ("unreadconv", "Ungelesene Nachrichten nach Unterhaltung"), ("sentto", "Gesendet an")]
GROUPED = ("bysender", "bysubject", "byconv", "unreadconv", "sentto")
GROUP_LIMIT = 500                    # gruppierte Ansichten lesen alle Köpfe
FONTS = ["Arial", "Courier New", "Tahoma", "Times New Roman", "Verdana"]
FONT_SIZES = [(1, "8"), (2, "10"), (3, "12"), (4, "14"), (5, "18"), (6, "24")]


def only03(fn):
    @wraps(fn)
    def inner(*a, **kw):
        if not web.is03():
            abort(404)
        return fn(*a, **kw)
    return inner


def ok():
    return Response("{}", mimetype="application/json")


def basic():
    """Der Basic-Client: ohne Lesebereich, ohne HTML-Editor"""
    return bool(g.get("session") and g.session.basic)


# ---------------------------------------------------------------------
# Anmelden und Abmelden
# ---------------------------------------------------------------------
def _destination(url):
    prefix = web.CFG["prefix"] + "/"
    # nur eigene Seiten, sonst ließe sich die Anmeldeseite als Weiterleitung missbrauchen
    if url.startswith(prefix) and "\\" not in url and not re.search(r"[\x00-\x1f]", url):
        return url
    return prefix


@bp.route("/logon", methods=["GET", "POST"])
@only03
def logon():
    if web.CFG.get("logon") != "forms":
        return redirect(web.CFG["prefix"] + "/")
    dest = _destination(request.values.get("url", ""))
    if request.method == "GET":
        return render_template("logon.html", url=dest, reason=request.args.get("reason", ""), wait=0,
                               username="")
    name = request.form.get("username", "")
    user = web.normalize_user(name)
    key = (user, request.remote_addr)
    wait = web.SESSIONS.wait(key)
    password = request.form.get("password", "")
    if wait or not user or not password:
        return Response(render_template("logon.html", url=dest, reason="2", wait=wait, username=name), 429 if wait else 200)
    try:
        imapmail.Mailbox(web.CFG, user, password).close()
    except imapmail.LoginFailed:
        web.SESSIONS.failed(key)
        return render_template("logon.html", url=dest, reason="2", wait=0, username=name)
    except ConnectionError as e:
        return Response(str(e), 503)
    web.SESSIONS.succeeded(key)
    trusted = request.form.get("trusted") == "4"
    limit = 60 * int(web.CFG["timeout_trusted" if trusted else "timeout_public"])
    web.SESSIONS.drop(request.cookies.get(web.COOKIE, ""))
    token = web.SESSIONS.create(user, password, trusted, request.form.get("forcedownlevel") == "1", limit)
    r = redirect(dest)
    r.set_cookie(web.COOKIE, token, path=web.CFG["prefix"], httponly=True, samesite="Lax", secure=request.is_secure)
    return r


@bp.route("/logoff", methods=["GET", "POST"])
@only03
def logoff():
    web.SESSIONS.drop(request.cookies.get(web.COOKIE, ""))
    r = Response(render_template("logoff.html"))
    r.delete_cookie(web.COOKIE, path=web.CFG["prefix"])
    return r


# ---------------------------------------------------------------------
# Navigationsbereich
# ---------------------------------------------------------------------
def _sortkey(s):
    return s.lower().translate(str.maketrans({"ä": "a", "ö": "o", "ü": "u", "ß": "s"}))


def tree03(counts=True):
    """Ordner wie im Original alphabetisch, mit Kalender, Kontakten und Aufgaben."""
    m = g.mbox
    if counts:
        m.unseen_counts()
    rows = [{"label": f.display, "raw": f.raw, "icon": f.icon03, "unseen": f.unseen, "path": f.name.split(f.delim),
             "url": url_for("owa.folder_view", f=f.raw), "role": f.role} for f in m.folders()]
    for r in rows:
        r["path"][-1] = r["label"]
    for label, icon, ep in (("Aufgaben", "icon-folder-tasks.gif", "owa.tasks_view"),
                            ("Kalender", "icon-folder-calendar.gif", "owa.calendar_view"),
                            ("Kontakte", "icon-folder-contacts.gif", "owa.contacts_view")):
        rows.append({"label": label, "raw": "", "icon": icon, "unseen": 0, "path": [label], "url": url_for(ep), "role": ""})
    rows.sort(key=lambda r: [_sortkey(p) for p in r["path"]])
    for r in rows:
        r["depth"] = len(r["path"]) - 1
    return rows


def nav03():
    return render_template("nav.html", rows=tree03(), user=web.display_name())


@bp.route("/public")
@only03
def public_folders():
    """Öffentliche Ordner: freigegebene Namensräume des IMAP-Servers"""
    rows = [f for f in g.mbox.folders() if f.name.split(f.delim)[0].lower() in ("public", "öffentliche ordner", "shared")]
    return render_template("public.html", folders=rows)


# ---------------------------------------------------------------------
# Nachrichtenliste
# ---------------------------------------------------------------------
def fmt_date(d):
    """Zweizeilige Ansicht: heute nur die Uhrzeit, sonst Tag und Datum"""
    if not d:
        return ""
    d = d.astimezone(g.tz)
    today = dt.datetime.now(g.tz).date()
    if d.date() == today:
        return d.strftime("%H:%M")
    if 0 < (today - d.date()).days < 7:
        return "%s %s" % (web.WEEKDAYS_SHORT[d.weekday()], d.strftime("%d.%m."))
    return d.strftime("%d.%m.%Y")


@bp.app_template_filter("shortdate")
def _f_shortdate(d):
    return fmt_date(d)


def folder03():
    m = g.mbox
    raw = request.args.get("f") or "INBOX"
    f = m.folder(raw)
    if not f:
        abort(404)
    p = g.prefs
    keys = [k for k, _l in VIEWS]
    view = request.args.get("view", "")
    if view in keys:
        if p["views"].get(raw) != view:
            p["views"] = dict(p["views"], **{raw: view})
            web.save_prefs(g.user, p)
    else:
        view = p["views"].get(raw, "messages" if basic() else "twoline")
    preview = request.args.get("preview", "")
    if preview in ("right", "bottom", "off"):
        p["preview"] = preview
        web.save_prefs(g.user, p)
    if basic():
        p = dict(p, preview="off")
    show_to = f.role in ("sent", "drafts", "outbox")
    sort = request.args.get("sort", "date")
    rev = request.args.get("dir", "desc") == "desc"
    uids = m.uids(raw, sort if sort != "flag" else "date", rev)
    if view in ("unread", "unreadconv"):
        typ, data = m.imap.uid("SEARCH", None, "UNSEEN")
        unseen = set(int(x) for x in (data[0] or b"").split())
        uids = [u for u in uids if u in unseen]
    total, groups, items, page, pages, size = len(uids), [], [], 1, 1, int(p["page_size"])
    if view in GROUPED:
        bucket = {}
        for s in m.summaries(raw, uids[:GROUP_LIMIT]):
            k = {"bysender": s.sender, "sentto": s.to, "bysubject": s.subject}.get(view, s.topic) or "(Kein)"
            bucket.setdefault(k.lower(), (k, []))[1].append(s)
        groups = [(k, ms, sum(1 for x in ms if not x.seen)) for k, ms in bucket.values()]
        if view in ("bysender", "bysubject", "sentto"):
            groups.sort(key=lambda x: _sortkey(x[0]))
        first, last = (1 if total else 0), min(total, GROUP_LIMIT)
    else:
        pages = max(1, (total + size - 1) // size)
        try:
            page = min(max(1, int(request.args.get("page", "1"))), pages)
        except ValueError:
            page = 1
        if sort == "flag":
            order = [c for c, _n in imapmail.FLAG_NAMES] + ["complete", ""]
            allm = m.summaries(raw, uids[:GROUP_LIMIT])
            allm.sort(key=lambda s: order.index(s.color), reverse=not rev)
            items = allm[(page - 1) * size: page * size]
        else:
            items = m.summaries(raw, uids[(page - 1) * size: page * size])
        first, last = ((page - 1) * size + 1 if total else 0), min(page * size, total)
    return render_template("folder.html", folder=f, items=items, groups=groups, sort=sort, desc=rev, view=view,
                           views=VIEWS, view_name=dict(VIEWS)[view], page=page, pages=pages, total=total,
                           first=first, last=last, show_to=show_to, p=p, flags=imapmail.FLAG_NAMES)


@bp.route("/mark", methods=["POST"])
@only03
def mark():
    """Aus dem Skript der Liste: gelesen/ungelesen und Kennzeichnung ohne Neuladen"""
    raw = request.form.get("f", "INBOX")
    uids = [int(x) for x in request.form.get("uids", "").split(",") if x.isdigit()]
    act = request.form.get("act", "")
    if act in ("read", "unread"):
        g.mbox.set_flag(raw, uids, "\\Seen", act == "read")
    elif act.startswith("flag-"):
        g.mbox.set_color(raw, uids, act[5:])
    return ok()


@bp.route("/ping")
@only03
def ping():
    """Neue Post? Verlängert die Sitzung nicht."""
    typ, data = g.mbox.imap.status("INBOX", "(UNSEEN UIDNEXT)")
    text = (data[0] or b"").decode("ascii", "replace")
    num = {k: int(v) for k, v in re.findall(r"(UNSEEN|UIDNEXT) (\d+)", text)}
    return Response(json.dumps({"unseen": num.get("UNSEEN", 0), "next": num.get("UIDNEXT", 0)}),
                    mimetype="application/json")


@bp.route("/search", methods=["GET", "POST"])
@only03
def search():
    raw = request.values.get("f") or "INBOX"
    f = g.mbox.folder(raw)
    if not f:
        abort(404)
    crit = {k: request.form.get(k, "").strip() for k in ("sender", "to", "subject")}
    crit["body"] = bool(request.form.get("body"))
    sub = bool(request.form.get("sub")) if request.method == "POST" else True
    rows, done = [], request.method == "POST" and any(crit[k] for k in ("sender", "to", "subject"))
    if done:
        for x in g.mbox.folders():
            inside = x.name.startswith(f.name + f.delim) or f.role == "inbox" and x.name.upper().startswith("INBOX")
            if x.raw == raw or sub and inside:
                uids = g.mbox.search(x.raw, **crit)
                rows += [(x, s) for s in g.mbox.summaries(x.raw, sorted(uids, reverse=True)[:200])]
        never = dt.datetime.min.replace(tzinfo=dt.timezone.utc)
        rows.sort(key=lambda r: r[1].date if r[1].date and r[1].date.tzinfo else never, reverse=True)
    return render_template("search.html", folder=f, crit=crit, sub=sub, rows=rows, done=done)


# ---------------------------------------------------------------------
# Nachricht: Formular und Lesebereich
# ---------------------------------------------------------------------
def _people(value):
    return [(n or a, a) for n, a in getaddresses([imapmail.decode(value or "")]) if a]


def _cids(msg):
    """Eingebettete Bilder als data:-Adressen (bis 2 MB je Bild)"""
    out = {}
    for part in msg.walk():
        cid = (part.get("Content-ID") or "").strip().strip("<>")
        if cid and part.get_content_maintype() == "image" and part.get_content_subtype() != "svg+xml":
            data = part.get_payload(decode=True) or b""
            if len(data) <= 2 << 20:
                out[cid] = "data:%s;base64,%s" % (part.get_content_type(), base64.b64encode(data).decode())
    return out


def _message_context(raw, uid, msg, flags):
    plain, html = web._bodies(msg)
    blocked = sanitize.clean_message(html)[1] if html else 0
    if not g.prefs["block_external"]:
        blocked = 0
    try:
        sent = web.fmt_list_date(parsedate_to_datetime(msg["Date"]))
    except Exception:
        sent = msg.get("Date", "")
    inline = set(_cids(msg)) if html else set()
    atts = [a for a in web._attachments(msg)
            if not any(i == a["idx"] and (p.get("Content-ID") or "").strip().strip("<>") in inline
                       for i, p in enumerate(msg.walk()))]
    low = [x.lower() for x in flags]
    receipt = bool(msg.get("Disposition-Notification-To")) and "$mdnsent" not in low
    if receipt and g.prefs["receipts"] == "always":
        send_receipt(raw, uid, msg)
        receipt = False
    prio = (msg.get("X-Priority") or "").strip()[:1]
    imp = (msg.get("Importance") or "").lower()
    return {"f": raw, "uid": uid, "subject": imapmail.decode(msg.get("Subject", "")),
            "sender": _people(msg.get("From")), "to": _people(msg.get("To")), "cc": _people(msg.get("Cc")),
            "sent": sent, "body": plain or "", "has_html": html is not None, "attachments": atts,
            "blocked": blocked, "receipt": receipt, "color": imapmail.flag_color(flags),
            "answered": "\\answered" in low, "forwarded": "$forwarded" in low,
            "importance": "high" if imp == "high" or prio in ("1", "2") else
                          "low" if imp == "low" or prio in ("4", "5") else ""}


def message03(raw, uid, msg, flags):
    ctx = _message_context(raw, uid, msg, flags)
    uids = g.mbox.uids(raw)
    i = uids.index(uid) if uid in uids else -1
    ctx["prev_uid"] = uids[i - 1] if i > 0 else None
    ctx["next_uid"] = uids[i + 1] if 0 <= i < len(uids) - 1 else None
    after = {"next": ctx["next_uid"], "prev": ctx["prev_uid"]}.get(g.prefs["after_delete"])
    ctx["after"] = url_for("owa.read_msg", f=raw, uid=after) if after else ""
    return render_template("msg.html", **ctx)


@bp.route("/preview")
@only03
def preview():
    raw = request.args.get("f", "INBOX")
    try:
        uid = int(request.args.get("uid", "0"))
    except ValueError:
        uid = 0
    if not uid:
        return render_template("preview.html", uid=0)
    try:
        msg, flags = g.mbox.fetch(raw, uid, mark_seen=False)
    except KeyError:
        return render_template("preview.html", uid=0)
    return render_template("preview.html", **_message_context(raw, uid, msg, flags))


def body03(msg):
    """Der HTML-Text für den Rahmen im Formular und im Lesebereich"""
    ext = request.args.get("ext") == "1" or not g.prefs["block_external"]
    _plain, html = web._bodies(msg)
    clean, _n = sanitize.clean_message(html or "", external=ext, cids=_cids(msg))
    r = Response("<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>%s</title></head>"
                 "<body style=\"margin:4px;font:13px Tahoma,Arial,sans-serif\">%s</body></html>"
                 % (sanitize.esc(imapmail.decode(msg.get("Subject", ""))), clean), mimetype="text/html")
    r.headers["Content-Security-Policy"] = (
        "default-src 'none'; img-src data:%s; style-src 'unsafe-inline'; sandbox allow-popups "
        "allow-popups-to-escape-sandbox" % (" http: https:" if ext else ""))
    return r


# ---------------------------------------------------------------------
# Lesebestätigung (RFC 8098)
# ---------------------------------------------------------------------
def send_receipt(raw, uid, msg):
    rcpt = [a for _n, a in getaddresses([imapmail.decode(msg.get("Disposition-Notification-To", ""))]) if "@" in a]
    m = web.me()
    addr = m.mail if m and m.mail else "%s@%s" % (g.user, web.CFG.get("maildomain") or "localhost")
    if not rcpt:
        return
    subject = imapmail.decode(msg.get("Subject", ""))
    out = Message()
    out["From"] = formataddr((web.display_name(), addr))
    out["To"] = rcpt[0]
    from email.header import Header
    out["Subject"] = Header("Gelesen: " + subject, "utf-8")
    out["Date"] = formatdate(localtime=True)
    out["Message-ID"] = make_msgid(domain=web.CFG.get("maildomain") or "localhost")
    out["Auto-Submitted"] = "auto-replied"
    out["MIME-Version"] = "1.0"
    out["Content-Type"] = "multipart/report; report-type=disposition-notification"
    text = Message()
    now = dt.datetime.now(g.tz)
    text.set_payload("Ihre Nachricht\n\n  An:      %s\n  Betreff: %s\n\nwurde am %s gelesen.\n" % (
        web.display_name(), subject, web.fmt_list_date(now)), "utf-8")
    note = Message()
    note["Content-Type"] = "message/disposition-notification"
    lines = ["Reporting-UA: ice2k Outlook Web Access", "Final-Recipient: rfc822;" + addr]
    if msg.get("Message-ID"):
        lines.append("Original-Message-ID: " + re.sub(r"\s", "", msg["Message-ID"]))
    lines.append("Disposition: manual-action/MDN-sent-manually; displayed")
    note.set_payload("\n".join(lines) + "\n")
    out.set_payload([text, note])
    try:
        with smtplib.SMTP(web.CFG["smtp_host"], int(web.CFG["smtp_port"]), timeout=60) as s:
            # leerer Absender: auf eine Bestätigung folgt nie eine Antwort
            s.sendmail("", [rcpt[0]], out.as_bytes())
    except (smtplib.SMTPException, OSError):
        return
    g.mbox.set_flag(raw, [uid], "$MDNSent")


@bp.route("/receipt", methods=["POST"])
@only03
def receipt():
    raw, uid = request.form.get("f", ""), int(request.form.get("uid", "0"))
    try:
        msg, flags = g.mbox.fetch(raw, uid, mark_seen=False)
    except KeyError:
        abort(404)
    if "$mdnsent" not in [x.lower() for x in flags]:
        send_receipt(raw, uid, msg)
    return ok()


# ---------------------------------------------------------------------
# Verfassen
# ---------------------------------------------------------------------
def _text_html(s):
    return sanitize.esc(s or "").replace("\n", "<br>\n")


def quote03(msg, mode, plain, html):
    body = sanitize.clean_message(html, cids=_cids(msg))[0] if html else _text_html(plain)
    if mode == "draft":
        return body
    head = web._quote_header(msg).strip("\n").split("\n")
    rows = []
    for line in head[1:]:
        k, _sep, v = line.partition(": ")
        rows.append("<b>%s:</b> %s" % (sanitize.esc(k), sanitize.esc(v)))
    return '<br><hr><font face="Tahoma" size="2">%s</font><br><br>%s' % ("<br>\n".join(rows), body)


def prepare03(data, mode):
    p = g.prefs
    data.setdefault("html", "")
    data["receipt"] = ""
    data["rich"] = not basic()
    if mode != "draft":
        sig = p["signature"] if p["auto_signature"] else ""
        data["html"] = '<div><font face="%s" size="%d"><br></font></div>%s%s' % (
            sanitize.esc(p["font"]), int(p["font_size"]), "<div>%s</div>" % sig if sig else "", data["html"])
        if sig:
            data["body"] = "\n\n" + sanitize.html_to_text(sig) + data["body"]


@bp.route("/signature", methods=["GET", "POST"])
@only03
def signature():
    if request.method == "POST":
        g.prefs["signature"] = sanitize.clean_html(request.form.get("html", ""))[:20000]
        web.save_prefs(g.user, g.prefs)
        return render_template("closewin.html", text="", reload=False)
    return render_template("signature.html", html=g.prefs["signature"], fonts=FONTS, sizes=FONT_SIZES)


@bp.app_context_processor
def _ctx03():
    return {"FONTS": FONTS, "FONT_SIZES": FONT_SIZES}


# ---------------------------------------------------------------------
# Regeln und Junk-E-Mail
# ---------------------------------------------------------------------
def rules_load():
    return sieve.load(web.CFG, g.user, g.password)


def rules_save(data):
    m = web.me()
    mine = [m.mail] if m and m.mail else ["%s@%s" % (g.user, web.CFG.get("maildomain") or "localhost")]
    if data["junk"]["trust_contacts"]:
        try:
            cs = web.dav().contacts()
            data["junk"]["contacts"] = sorted({c.get(k).lower() for c in cs for k in ("email1", "email2", "email3")
                                              if c.get(k)})
        except DavError:
            pass
    sieve.save(web.CFG, g.user, g.password, data, mine, g.mbox.special("trash").name, g.mbox.special("junk").name)


def contacts_changed():
    """Nach dem Ändern eines Kontakts: "Nachrichten von meinen Kontakten sind vertrauenswürdig" nachführen"""
    try:
        d = rules_load()
        if d["junk"]["on"] and d["junk"]["trust_contacts"]:
            rules_save(d)
    except sieve.SieveError:
        pass


@bp.route("/rules", methods=["GET", "POST"])
@only03
def rules():
    err, d = "", sieve.merged({})
    try:
        d = rules_load()
        if request.method == "POST":
            act = request.form.get("act", "")
            rs = d["rules"]
            i = int(request.form.get("i", "-1"))
            if 0 <= i < len(rs):
                if act == "delete":
                    del rs[i]
                elif act == "up" and i > 0:
                    rs[i - 1], rs[i] = rs[i], rs[i - 1]
                elif act == "down" and i + 1 < len(rs):
                    rs[i + 1], rs[i] = rs[i], rs[i + 1]
                elif act == "toggle":
                    rs[i]["enabled"] = not rs[i]["enabled"]
                rules_save(d)
            return redirect(url_for("owa.rules"))
    except sieve.SieveError as e:
        err = str(e)
    known = {f.name for f in g.mbox.folders()}
    rows = [{"i": i, "name": sieve.rule_name(r), "enabled": r["enabled"],
             "broken": r["action"] in ("move", "copy") and r["folder"] not in known} for i, r in enumerate(d["rules"])]
    return render_template("rules.html", rows=rows, error=err, include=d["include"])


@bp.route("/rule", methods=["GET", "POST"])
@only03
def rule():
    i = int(request.values.get("i", "-1"))
    err = ""
    r = dict(sieve.RULE_DEFAULTS)
    try:
        d = rules_load()
    except sieve.SieveError as e:
        return render_template("closewin.html", text=str(e))
    if 0 <= i < len(d["rules"]):
        r = d["rules"][i]
    if request.method == "POST":
        fm = request.form
        r = dict(r, name=fm.get("name", "").strip(), subject=fm.get("subject", "").strip(),
                 importance=fm.get("importance", ""), only_me=bool(fm.get("only_me")), action=fm.get("action", "move"),
                 folder=fm.get("folder", ""), keep=bool(fm.get("keep")), to=fm.get("to", "").strip(),
                 **{"from": fm.get("from", "").strip(), "forward": fm.get("forward", "").strip()})
        try:
            if r["action"] in ("move", "copy") and not r["folder"]:
                raise web.RecipientError("Wählen Sie einen Ordner aus.")
            if r["action"] == "forward":
                rc = web.resolve_recipients(r["forward"])
                if not rc:
                    raise web.RecipientError("Geben Sie an, an wen die Nachricht weitergeleitet werden soll.")
                r["forward"] = "; ".join(a for _n, a in rc)
            if 0 <= i < len(d["rules"]):
                d["rules"][i] = r
            else:
                d["rules"].append(r)
            rules_save(d)
            return render_template("closewin.html", text="")
        except (web.RecipientError, sieve.SieveError) as e:
            err = str(e)
    return render_template("rule.html", r=r, i=i, error=err,
                           folders=[x for x in tree03(False) if x["raw"]],
                           names={f.raw: f.name for f in g.mbox.folders()})


LISTS = [("safe", "Sichere Absender"), ("recipients", "Sichere Empfänger"), ("blocked", "Blockierte Absender")]


def _entry(s):
    """E-Mail-Adresse oder Domäne; Domänen mit @ davor wie im Original"""
    s = s.strip().lower()
    if re.match(r"^[^@\s\"<>;,]+@[^@\s\"<>;,]+$", s):
        return s
    if re.match(r"^@?[a-z0-9äöüß.-]+$", s):
        return "@" + s.lstrip("@")
    return ""


@bp.route("/junk", methods=["GET", "POST"])
@only03
def junk():
    err = ""
    try:
        d = rules_load()
        if request.method == "POST":
            j = d["junk"]
            for key, _l in LISTS:
                j[key] = sorted({e for e in (_entry(x) for x in request.form.get(key, "").split("\n")) if e})
            j["trust_contacts"] = bool(request.form.get("trust"))
            j["on"] = True
            rules_save(d)
            return render_template("closewin.html", text="", reload=False)
    except sieve.SieveError as e:
        return render_template("closewin.html", text=str(e), reload=False)
    return render_template("junk.html", j=d["junk"], lists=LISTS, error=err)


@bp.route("/junk/add", methods=["POST"])
@only03
def junk_add():
    key, e = request.form.get("list", ""), _entry(request.form.get("addr", ""))
    if key not in [k for k, _l in LISTS] or not e:
        abort(400)
    try:
        d = rules_load()
        j = d["junk"]
        for k in ("safe", "blocked") if key != "recipients" else ():
            j[k] = [x for x in j[k] if x != e]
        j[key] = sorted(set(j[key] + [e]))
        j["on"] = True
        rules_save(d)
    except sieve.SieveError as x:
        return Response(json.dumps({"error": str(x)}), mimetype="application/json")
    return ok()


# ---------------------------------------------------------------------
# Aufgaben
# ---------------------------------------------------------------------
TASK_VIEWS = [("active", "Aktive Aufgaben"), ("all", "Einfache Liste"), ("late", "Überfällige Aufgaben"),
              ("done", "Erledigte Aufgaben")]


@bp.route("/tasks")
@only03
def tasks_view():
    view = request.args.get("view", "all")
    today = dt.datetime.now(g.tz).date()
    try:
        ts, err = web.dav().tasks(g.tz), ""
    except DavError as e:
        ts, err = [], str(e)
    if view == "active":
        ts = [t for t in ts if not t.done]
    elif view == "late":
        ts = [t for t in ts if not t.done and t.due and t.due < today]
    elif view == "done":
        ts = [t for t in ts if t.done]
    ts.sort(key=lambda t: (t.done, t.due or dt.date.max, _sortkey(t.summary)))
    return render_template("tasks.html", tasks=ts, view=view, views=TASK_VIEWS, today=today, error=err)


@bp.route("/task", methods=["GET", "POST"])
@only03
def task():
    href, err = request.values.get("href", ""), ""
    t = ical.Task()
    fm = request.form
    try:
        if href:
            t = web.dav().task(href, g.tz)
        if request.method == "POST":
            act = fm.get("action", "save")
            if act == "delete":
                web.dav().delete(href)
                return render_template("closewin.html", text="")
            if act == "toggle":
                t.status = "NEEDS-ACTION" if t.done else "COMPLETED"
                t.percent = 0
                web.dav().save_task(href, t)
                return ok()
            t.summary, t.description = fm.get("summary", "").strip(), fm.get("description", "").replace("\r\n", "\n")
            t.importance, t.status = fm.get("importance", ""), fm.get("status", "NEEDS-ACTION")
            t.percent = max(0, min(100, int(fm.get("percent") or 0))) if (fm.get("percent") or "0").isdigit() else 0
            if t.percent == 100:
                t.status = "COMPLETED"
            for k in ("start", "due"):
                v = fm.get(k, "").strip()
                setattr(t, k, web.parse_date(v, None))
                if v and not getattr(t, k):
                    err = "Geben Sie ein gültiges Datum an (TT.MM.JJJJ)."
            if t.start and t.due and t.due < t.start:
                err = "Das Fälligkeitsdatum darf nicht vor dem Beginn liegen."
            if not err:
                web.dav().save_task(href, t)
                return render_template("closewin.html", text="")
    except DavError as e:
        err = str(e)
    return render_template("task.html", t=t, href=href, error=err, status=ical.TASK_STATUS)


# ---------------------------------------------------------------------
# Optionen und Hilfe
# ---------------------------------------------------------------------
def options03():
    msg, p = "", g.prefs
    d, rule_err = sieve.merged({}), ""
    try:
        d = rules_load()
    except sieve.SieveError as e:
        rule_err = str(e)
    if request.method == "POST":
        fm = request.form

        def num(key, default, lo, hi):
            try:
                return max(lo, min(hi, int(fm.get(key, default))))
            except ValueError:
                return default
        p["page_size"] = num("page_size", 25, 5, 100)
        p["after_delete"] = fm.get("after_delete") if fm.get("after_delete") in ("next", "prev", "list") else "next"
        for k in ("notify", "sound", "auto_signature", "block_external"):
            p[k] = bool(fm.get(k))
        p["font"] = fm.get("font") if fm.get("font") in FONTS else "Verdana"
        p["font_size"] = num("font_size", 2, 1, 6)
        p["read_mode"] = fm.get("read_mode") if fm.get("read_mode") in ("delay", "select", "never") else "select"
        p["read_delay"] = num("read_delay", 5, 0, 600)
        p["receipts"] = "always" if fm.get("receipts") == "always" else "never"
        p["theme"] = num("theme", 0, 0, 4)
        p["week_start"] = num("week_start", 0, 0, 6)
        p["day_start"] = num("day_start", 8, 0, 23)
        p["day_end"] = max(p["day_start"] + 1, num("day_end", 17, 1, 24))
        if fm.get("timezone") in [t for t, _ in web.TIMEZONES]:
            p["timezone"] = fm.get("timezone")
        p["compare_first"] = "contacts" if fm.get("compare_first") == "contacts" else "gal"
        web.save_prefs(g.user, p)
        msg = "Die Optionen wurden gespeichert."
        if not rule_err:
            on, text = fm.get("oof") == "1", fm.get("oof_text", "").strip()
            jon = bool(fm.get("junk"))
            if (on, text, jon) != (d["oof"]["on"], d["oof"]["text"], d["junk"]["on"]):
                if on and not d["oof"]["on"]:        # neu eingeschaltet: wieder jedem einmal antworten
                    d["oof"]["since"] = dt.datetime.now(g.tz).strftime("%Y%m%d%H%M%S")
                d["oof"].update(on=on, text=text)
                d["junk"]["on"] = jon
                try:
                    rules_save(d)
                except sieve.SieveError as e:
                    msg = "Der Abwesenheits-Assistent konnte nicht gespeichert werden: %s" % e
    cur_tz = p.get("timezone") or web.CFG.get("timezone")
    return render_template("options.html", p=p, timezones=web.TIMEZONES, cur_tz=cur_tz, msg=msg,
                           weekday_opts=list(enumerate(web.WEEKDAYS)), themes=THEMES, oof=d["oof"], junk=d["junk"], rule_err=rule_err,
                           saved=request.method == "POST")


@bp.route("/help")
@only03
def help_page():
    return render_template("help.html")
