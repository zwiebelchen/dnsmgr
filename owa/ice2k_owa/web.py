"""Outlook Web Access (Exchange 2000 und 2003) für ice2k -- die Weboberfläche.

Aufbau wie das Original: Frameset aus Navigationsleiste ("Verknüpfungen"
bzw. "Ordner") und Inhalt; Nachrichten, Termine und Kontakte öffnen sich
in eigenen Fenstern. Angemeldet wird wie bei OWA 2000 mit der
Standardauthentifizierung des Browsers (Windows-Benutzername und
Kennwort); geprüft wird über IMAP gegen Dovecot und damit gegen das
Active Directory.

Daten liegen ausschließlich in den Diensten: Mail in Dovecot (IMAP),
Versand über Postfix (SMTP), Kalender und Kontakte in SOGo (CalDAV/
CardDAV), das globale Adressbuch im Active Directory.

Mit exchange=2003 (owa.conf oder /etc/ice2k/edition) gelten Aussehen und
Funktionen von Outlook Web Access 2003: Vorlagen aus templates/2003 gehen
vor, die zusätzlichen Seiten stehen in web03.py.
"""
import calendar
import datetime as dt
import io
import json
import os
import re
import smtplib
import urllib.parse
from email.message import EmailMessage
from email.utils import formataddr, formatdate, getaddresses, make_msgid, parsedate_to_datetime
from zoneinfo import ZoneInfo, ZoneInfoNotFoundError

from flask import (Blueprint, Flask, Response, abort, g, redirect, render_template, request, send_file,
                   url_for)

from jinja2 import ChoiceLoader, FileSystemLoader

from . import config, ical, imapmail, sanitize, session
from .dav import Dav, DavError

WEEKDAYS = ["Montag", "Dienstag", "Mittwoch", "Donnerstag", "Freitag", "Samstag", "Sonntag"]
WEEKDAYS_SHORT = ["Mo", "Di", "Mi", "Do", "Fr", "Sa", "So"]
MONTHS = ["Januar", "Februar", "März", "April", "Mai", "Juni", "Juli", "August", "September", "Oktober",
          "November", "Dezember"]
MONTHS_SHORT = ["Jan", "Feb", "Mär", "Apr", "Mai", "Jun", "Jul", "Aug", "Sep", "Okt", "Nov", "Dez"]

bp = Blueprint("owa", __name__)
CFG = {}
SESSIONS = session.Store()
COOKIE = "sessionid"


# Die Vorlagen nennen die Bilder von 2000; Exchange 2003 hat neue unter eigenem Namen
IMG03 = {
    "tool-delete": "delete", "tool-move": "moveto", "tool-copy": "copyto", "tool-empty": "cm-empty",
    "tool-reply": "icon-msg-reply", "tool-reply_all": "replyall", "tool-forward": "icon-msg-forward",
    "tool-preview": "prev-right", "tool-refresh": "sr", "tool-search": "search", "tool-addressbook": "addrbook",
    "tool-help": "help", "tool-newmail": "newemail", "tool-newappt": "icon-appt", "tool-newcntc": "icon-contact",
    "tool-newtask": "icon-folder-tasks", "tool-newfolder": "newfldr", "tool-save": "save", "tool-print": "print",
    "tool-attach": "attach", "tool-checknames": "checkname", "tool-highimport": "imp-high",
    "tool-lowimport": "imp-low", "tool-send": "send", "tool-dayview": "cal-day", "tool-weekview": "cal-week",
    "tool-monthview": "cal-month", "tool-mailcontact": "emailcontact", "tool-completetask": "taskcompl",
    "tool-insertsignature": "sig", "tool-rules": "rules", "tool-recur": "recur", "tool-up": "prev",
    "tool-down": "next", "form-prev": "prev", "form-next": "next", "tree-mailbox": "root", "tree-sminus": "minus",
    "nb-inbox24": "email-lg", "nb-calendar24": "calendar-lg", "nb-contacts24": "contacts-lg",
    "nb-tasks24": "task-lg", "nb-public20": "public-fld", "nb-rules": "rules-lg", "nb-options20": "options-lg",
    "icon-task": "icon-folder-tasks",
}


def is03():
    return CFG.get("exchange") == "2003"


# ---------------------------------------------------------------------
# Anmeldung (Standardauthentifizierung wie OWA 2000)
# ---------------------------------------------------------------------
def _challenge():
    realm = CFG.get("netbios") or "Exchange"
    return Response("Anmeldung erforderlich.", 401, {"WWW-Authenticate": 'Basic realm="%s", charset="UTF-8"' % realm})


def normalize_user(name):
    name = name.strip()
    if "\\" in name:
        name = name.split("\\", 1)[1]
    if "@" in name:
        name = name.split("@", 1)[0]
    return name.lower()


def _same_origin():
    """Schreibende Anfragen nur von eigenen Seiten (das Cookie schickt der Browser immer mit)."""
    site = request.headers.get("Sec-Fetch-Site")
    if site:
        return site in ("same-origin", "none")
    origin = request.headers.get("Origin")
    return not origin or urllib.parse.urlsplit(origin).netloc == request.host


def _login_forms():
    """Formularbasierte Anmeldung: Sitzung aus dem Cookie"""
    if request.method == "POST" and not _same_origin():
        abort(403)
    if request.endpoint in ("owa.logon", "owa.logoff"):
        return None
    token = request.cookies.get(COOKIE, "")
    ses = SESSIONS.get(token, touch=request.endpoint != "owa.ping")
    if ses:
        try:
            g.mbox = imapmail.Mailbox(CFG, ses.user, ses.password)
        except imapmail.LoginFailed:             # Kennwort inzwischen geändert, Konto gesperrt
            SESSIONS.drop(token)
            ses = None
        except ConnectionError as e:
            return Response(str(e), 503)
    if not ses:
        if request.method == "POST" or request.endpoint == "owa.ping" or request.args.get("ajax"):
            # Exchange meldet abgelaufene Sitzungen als "440 Login Timeout"
            return Response(render_template("expired.html"), 440)
        dest = request.full_path.rstrip("?") if request.endpoint != "owa.frameset" else CFG["prefix"] + "/"
        return redirect(url_for("owa.logon", url=dest, reason="3" if token else None))
    g.session = ses
    g.user, g.password = ses.user, ses.password
    g.prefs = load_prefs(ses.user)
    g.tz = user_tz(g.prefs)
    return None


@bp.before_request
def login():
    if request.endpoint in ("owa.static_file",):
        return None
    if CFG.get("logon") == "forms":
        return _login_forms()
    auth = request.authorization
    if not auth or not auth.username or auth.password is None:
        return _challenge()
    user = normalize_user(auth.username)
    try:
        g.mbox = imapmail.Mailbox(CFG, user, auth.password)
    except imapmail.LoginFailed:
        return _challenge()
    except ConnectionError as e:
        return Response(str(e), 503)
    g.user = user
    g.password = auth.password
    g.prefs = load_prefs(user)
    g.tz = user_tz(g.prefs)
    return None


@bp.teardown_app_request
def logout(_exc):
    m = g.pop("mbox", None)
    if m:
        m.close()
    d = g.pop("dir", None)
    if d:
        d.close()


def dav():
    if "dav" not in g:
        # SOGo führt Kalender unter dem Kontonamen, wie er im AD steht
        # (sAMAccountName, Groß-/Kleinschreibung zählt im Pfad)
        m = me()
        g.dav = Dav(CFG, (m.alias if m and m.alias else g.user), g.password)
    return g.dav


def directory():
    if "dir" not in g:
        from .directory import Directory
        g.dir = Directory(CFG, g.user, g.password)
    return g.dir


def me():
    if "me" not in g:
        g.me = None
        try:
            g.me = directory().me()
        except Exception:
            g.me = None
    return g.me


def display_name():
    m = me()
    return (m.display if m else "") or g.user


# ---------------------------------------------------------------------
# Optionen je Benutzer
# ---------------------------------------------------------------------
PREF_DEFAULTS = {"week_start": 0, "day_start": 8, "day_end": 17, "timezone": "", "compare_first": "gal",
                 "date_short": "dd.mm.yyyy", "time_format": "HH:mm",
                 # ab Exchange 2003
                 "theme": 0, "page_size": 25, "preview": "right", "views": {}, "after_delete": "next",
                 "notify": True, "sound": False, "signature": "", "auto_signature": False,
                 "font": "Verdana", "font_size": 2, "read_mode": "select", "read_delay": 5,
                 "block_external": True, "receipts": "never"}


def _prefs_path(user):
    return os.path.join(CFG["prefs_dir"], re.sub(r"[^a-z0-9._-]", "_", user) + ".json")


def load_prefs(user):
    p = dict(PREF_DEFAULTS)
    try:
        with open(_prefs_path(user), encoding="utf-8") as f:
            p.update(json.load(f))
    except (OSError, ValueError):
        pass
    return p


def save_prefs(user, prefs):
    os.makedirs(CFG["prefs_dir"], exist_ok=True)
    tmp = _prefs_path(user) + ".tmp"
    with open(tmp, "w", encoding="utf-8") as f:
        json.dump(prefs, f, indent=1)
    os.replace(tmp, _prefs_path(user))


def user_tz(prefs):
    for name in (prefs.get("timezone"), CFG.get("timezone"), "Europe/Berlin"):
        if name:
            try:
                return ZoneInfo(name)
            except (ZoneInfoNotFoundError, ValueError):
                pass
    return dt.timezone.utc


def tzname():
    return getattr(g.tz, "key", "UTC")


# ---------------------------------------------------------------------
# Formatierung
# ---------------------------------------------------------------------
def fmt_list_date(d):
    if not d:
        return ""
    d = d.astimezone(g.tz)
    return "%s %s" % (WEEKDAYS_SHORT[d.weekday()], d.strftime("%d.%m.%Y %H:%M"))


def fmt_long_date(d):
    return "%s, %d. %s %d" % (WEEKDAYS[d.weekday()], d.day, MONTHS[d.month - 1], d.year)


def fmt_time(d):
    return d.strftime("%H:%M")


def parse_date(s, default):
    for f in ("%Y-%m-%d", "%d.%m.%Y"):
        try:
            return dt.datetime.strptime((s or "").strip()[-10:], f).date()
        except ValueError:
            pass
    return default


@bp.app_template_filter("listdate")
def _f_listdate(d):
    return fmt_list_date(d)


@bp.app_template_filter("size")
def _f_size(n):
    return imapmail.size_text(n)


@bp.app_template_filter("q")
def _f_q(s):
    return urllib.parse.quote(s or "", safe="")


@bp.app_context_processor
def _ctx():
    new = is03()

    def img(n):
        if new:
            n = IMG03.get(n[:-4], n[:-4]) + ".gif"
        if new and os.path.isfile(os.path.join(os.path.dirname(__file__), "static/2003/img", n)):
            n = "2003/img/" + n
        else:
            n = "img/" + n
        return url_for("owa.static_file", name=n)
    prefs = g.get("prefs") or PREF_DEFAULTS
    theme = int(prefs.get("theme", 0))
    return {"prefix": CFG.get("prefix", ""), "img": img, "is03": new, "theme": theme, "prefs": prefs,
            "forms_logon": CFG.get("logon") == "forms",
            "basic_client": bool(g.get("session") and g.session.basic),
            "theme_img": lambda n: url_for("owa.static_file", name="2003/themes/%d/%s" % (theme, n)),
            "static": lambda n: url_for("owa.static_file", name=n)}


@bp.route("/static/<path:name>")
def static_file(name):
    base = os.path.join(os.path.dirname(__file__), "static")
    path = os.path.normpath(os.path.join(base, name))
    if not path.startswith(base + os.sep) or not os.path.isfile(path):
        abort(404)
    r = send_file(path, max_age=86400)
    return r


# ---------------------------------------------------------------------
# Rahmen und Navigationsleiste
# ---------------------------------------------------------------------
@bp.route("/")
def frameset():
    start = request.args.get("cmd", "inbox")
    main = {"calendar": url_for("owa.calendar_view"), "contacts": url_for("owa.contacts_view"),
            "tasks": url_for("owa.tasks_view") if is03() else url_for("owa.folder_view"),
            "options": url_for("owa.options")}.get(start, url_for("owa.folder_view"))
    return render_template("frameset.html", main=main, title="Microsoft Outlook Web Access")


@bp.route("/nav")
def nav():
    if is03():
        from .web03 import nav03
        return nav03()
    mode = request.args.get("mode", "links")
    folders = []
    if mode == "folders":
        g.mbox.unseen_counts()
        folders = g.mbox.folders()
    return render_template("nav.html", mode=mode, folders=folders, user=display_name())


# ---------------------------------------------------------------------
# Nachrichtenliste
# ---------------------------------------------------------------------
@bp.route("/folder")
def folder_view():
    if is03():
        from .web03 import folder03
        return folder03()
    m = g.mbox
    raw = request.args.get("f") or "INBOX"
    f = m.folder(raw)
    if not f:
        abort(404)
    sort = request.args.get("sort", "date")
    rev = request.args.get("dir", "desc") == "desc"
    view = request.args.get("view", "all")
    uids = m.uids(raw, sort, rev)
    if view == "unread":
        m.select(raw, readonly=True)
        typ, data = m.imap.uid("SEARCH", None, "UNSEEN")
        unseen = set(int(x) for x in (data[0] or b"").split())
        uids = [u for u in uids if u in unseen]
    size = int(CFG["page_size"])
    total = len(uids)
    pages = max(1, (total + size - 1) // size)
    page = min(max(1, int(request.args.get("page", "1") or 1)), pages)
    items = m.summaries(raw, uids[(page - 1) * size: page * size])
    show_to = f.role in ("sent", "drafts", "outbox")
    return render_template("folder.html", folder=f, items=items, sort=sort, desc=rev, view=view, page=page,
                           pages=pages, total=total, first=(page - 1) * size + 1 if total else 0,
                           last=min(page * size, total), show_to=show_to, user=display_name(),
                           folders=m.folders())


@bp.route("/action", methods=["POST"])
def mail_action():
    m = g.mbox
    raw = request.form.get("f", "INBOX")
    uids = [int(x) for x in request.form.get("uids", "").split(",") if x.strip().isdigit()]
    act = request.form.get("act", "")
    target = request.form.get("target", "")
    if act == "delete" and request.form.get("hard"):
        m.expunge(raw, uids)
    elif act == "delete":
        m.delete(raw, uids)
    elif act == "move" and target:
        m.move(raw, uids, target)
    elif act == "copy" and target:
        m.copy(raw, uids, target)
    elif act == "read":
        m.set_flag(raw, uids, "\\Seen", True)
    elif act == "unread":
        m.set_flag(raw, uids, "\\Seen", False)
    elif act == "empty":
        m.empty(raw)
    elif act == "newfolder":
        name = request.form.get("name", "").strip()
        if name:
            m.create_folder(target, name)
    elif act.startswith("flag-") and is03():
        m.set_color(raw, uids, act[5:])
    back = request.form.get("back", "")
    if not back.startswith(CFG["prefix"] + "/"):
        back = url_for("owa.folder_view", f=raw)
    return redirect(back)


@bp.route("/choosefolder")
def choose_folder():
    return render_template("choosefolder.html", folders=g.mbox.folders(), op=request.args.get("op", "move"),
                           user=display_name())


@bp.route("/newfolder")
def new_folder():
    return render_template("newfolder.html", folders=g.mbox.folders(), user=display_name())


# ---------------------------------------------------------------------
# Nachricht lesen
# ---------------------------------------------------------------------
def _attachments(msg):
    out = []
    for i, part in enumerate(msg.walk()):
        if part.is_multipart():
            continue
        fn = part.get_filename()
        disp = (part.get_content_disposition() or "")
        if fn or disp == "attachment":
            payload = part.get_payload(decode=True) or b""
            out.append({"idx": i, "name": fn or "Anlage", "size": len(payload), "type": part.get_content_type()})
    return out


def _bodies(msg):
    plain = html = None
    try:
        p = msg.get_body(preferencelist=("plain",))
        plain = p.get_content() if p else None
    except Exception:
        plain = None
    try:
        h = msg.get_body(preferencelist=("html",))
        html = h.get_content() if h else None
    except Exception:
        html = None
    return plain, html


def _addr_list(value):
    return "; ".join((n or a) for n, a in getaddresses([imapmail.decode(value or "")]) if n or a)


@bp.route("/msg")
def read_msg():
    raw = request.args.get("f", "INBOX")
    uid = int(request.args.get("uid", "0"))
    m = g.mbox
    f = m.folder(raw)
    if f and f.role == "drafts":
        return redirect(url_for("owa.compose", mode="draft", f=raw, uid=uid))
    try:
        msg, _flags = m.fetch(raw, uid)
    except KeyError:
        abort(404)
    if is03():
        from .web03 import message03
        return message03(raw, uid, msg, _flags)
    plain, html = _bodies(msg)
    if plain is None and html is not None:
        plain = sanitize.html_to_text(html)
    try:
        sent = fmt_list_date(parsedate_to_datetime(msg["Date"]))
    except Exception:
        sent = msg.get("Date", "")
    # Vorige/nächste Nachricht in der Liste
    uids = m.uids(raw)
    prev_uid = next_uid = None
    if uid in uids:
        i = uids.index(uid)
        prev_uid = uids[i - 1] if i > 0 else None
        next_uid = uids[i + 1] if i + 1 < len(uids) else None
    return render_template("msg.html", f=raw, uid=uid, subject=imapmail.decode(msg.get("Subject", "")),
                           sender=_addr_list(msg.get("From")), to=_addr_list(msg.get("To")),
                           cc=_addr_list(msg.get("Cc")), sent=sent, body=plain or "", has_html=html is not None,
                           attachments=_attachments(msg), prev_uid=prev_uid, next_uid=next_uid)


@bp.route("/msg/html")
def read_msg_html():
    raw = request.args.get("f", "INBOX")
    uid = int(request.args.get("uid", "0"))
    msg, _ = g.mbox.fetch(raw, uid)
    if is03():
        from .web03 import body03
        return body03(msg)
    _plain, html = _bodies(msg)
    clean = sanitize.clean_html(html or "")
    r = Response("<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>%s</title></head><body>%s</body></html>"
                 % (sanitize.esc(imapmail.decode(msg.get("Subject", ""))), clean), mimetype="text/html")
    r.headers["Content-Security-Policy"] = "default-src 'none'; img-src data: cid:; style-src 'unsafe-inline'"
    return r


@bp.route("/msg/attach")
def attachment():
    raw = request.args.get("f", "INBOX")
    uid = int(request.args.get("uid", "0"))
    idx = int(request.args.get("idx", "-1"))
    msg, _ = g.mbox.fetch(raw, uid, mark_seen=False)
    for i, part in enumerate(msg.walk()):
        if i == idx and not part.is_multipart():
            data = part.get_payload(decode=True) or b""
            name = part.get_filename() or "Anlage"
            return send_file(io.BytesIO(data), mimetype="application/octet-stream", as_attachment=True,
                             download_name=name)
    abort(404)


# ---------------------------------------------------------------------
# Neue Nachricht, Antworten, Weiterleiten
# ---------------------------------------------------------------------
def _quote_header(msg):
    try:
        sent = fmt_list_date(parsedate_to_datetime(msg["Date"]))
    except Exception:
        sent = msg.get("Date", "")
    h = "\n\n-----Ursprüngliche Nachricht-----\nVon: %s\nGesendet: %s\nAn: %s\n" % (
        _addr_list(msg.get("From")), sent, _addr_list(msg.get("To")))
    if msg.get("Cc"):
        h += "Cc: %s\n" % _addr_list(msg.get("Cc"))
    h += "Betreff: %s\n\n" % imapmail.decode(msg.get("Subject", ""))
    return h


def _strip_prefix(subject):
    return re.sub(r"^((AW|WG|RE|FW|FWD|Re|Fw|Fwd|Aw|Wg)\s*:\s*)+", "", subject).strip()


def _addrs_text(value, exclude=()):
    out = []
    for n, a in getaddresses([imapmail.decode(value or "")]):
        if a and a.lower() not in exclude:
            out.append(formataddr((n, a)) if n else a)
    return "; ".join(out)


@bp.route("/compose", methods=["GET"])
def compose():
    mode = request.args.get("mode", "new")
    raw = request.args.get("f", "")
    uid = request.args.get("uid", "")
    data = {"to": request.args.get("to", ""), "cc": "", "bcc": "", "subject": "", "body": "", "importance": "",
            "mode": mode, "ref_f": raw, "ref_uid": uid, "fwd_attachments": []}
    if mode in ("reply", "replyall", "forward", "draft") and raw and uid:
        msg, _ = g.mbox.fetch(raw, int(uid), mark_seen=False)
        plain, html = _bodies(msg)
        if plain is None and html is not None:
            plain = sanitize.html_to_text(html)
        subj = imapmail.decode(msg.get("Subject", ""))
        mine = set()
        m = me()
        if m and m.mail:
            mine.add(m.mail.lower())
        if mode == "draft":
            data.update(to=_addrs_text(msg.get("To")), cc=_addrs_text(msg.get("Cc")), bcc=_addrs_text(msg.get("Bcc")),
                        subject=subj, body=plain or "")
            data["fwd_attachments"] = _attachments(msg)
        elif mode == "forward":
            data["subject"] = "WG: " + _strip_prefix(subj)
            data["body"] = _quote_header(msg) + (plain or "")
            data["fwd_attachments"] = _attachments(msg)
        else:
            data["subject"] = "AW: " + _strip_prefix(subj)
            data["to"] = _addrs_text(msg.get("Reply-To") or msg.get("From"))
            if mode == "replyall":
                others = _addrs_text(msg.get("To"), exclude=mine)
                if others:
                    data["to"] = "; ".join(x for x in (data["to"], others) if x)
                data["cc"] = _addrs_text(msg.get("Cc"), exclude=mine)
            data["body"] = _quote_header(msg) + "\n".join("" if not l else l for l in (plain or "").split("\n"))
        if is03():
            from .web03 import quote03
            data["html"] = quote03(msg, mode, plain, html)
    if is03():
        from .web03 import prepare03
        prepare03(data, mode)
    return render_template("compose.html", d=data, error="")


def over_quota(user, path="/etc/postfix/ice2k-overquota"):
    """Sperre für volle Postfächer. Diese Oberfläche verschickt lokal ohne
    Anmeldung, deshalb greift die Prüfung in Postfix hier nicht."""
    name = user.split("\\")[-1].split("@")[0].lower()
    try:
        with open(path, encoding="utf-8") as f:
            for line in f:
                if line.split(" ", 1)[0] == name:
                    return "Ihr Postfach ist voll. Löschen Sie Nachrichten und leeren Sie den Ordner " \
                           "\"Gelöschte Objekte\", dann können Sie wieder senden."
    except OSError:
        pass
    return ""


class RecipientError(Exception):
    pass


def resolve_recipients(text, contacts_cache=None):
    """Wie "Namen überprüfen": Adressen bleiben, Namen werden aufgelöst."""
    out = []
    for token in re.split(r"[;,\n]", text or ""):
        token = token.strip()
        if not token:
            continue
        name, addr = getaddresses([token])[0]
        if addr and "@" in addr:
            out.append((name, addr))
            continue
        hits = []
        order = ["gal", "contacts"] if g.prefs.get("compare_first") != "contacts" else ["contacts", "gal"]
        for src in order:
            if src == "gal":
                try:
                    hits = [(e.display, e.mail) for e in directory().resolve(token) if e.mail]
                except Exception:
                    hits = []
            else:
                try:
                    cs = contacts_cache if contacts_cache is not None else dav().contacts()
                except DavError:
                    cs = []
                t = token.lower()
                hits = [(c.display(), c.get("email1")) for c in cs if c.get("email1") and
                        (t in c.display().lower() or t == c.get("email1").lower())]
            if hits:
                break
        if len(hits) == 1:
            out.append(hits[0])
        elif not hits:
            raise RecipientError("Der Name \"%s\" wurde nicht gefunden." % token)
        else:
            raise RecipientError("Der Name \"%s\" ist nicht eindeutig:\n%s" % (
                token, "\n".join("  %s <%s>" % h for h in hits[:10])))
    return out


@bp.route("/checknames", methods=["POST"])
def check_names():
    res = {}
    for field in ("to", "cc", "bcc"):
        try:
            res[field] = "; ".join(formataddr(x) if x[0] else x[1] for x in resolve_recipients(request.form.get(field, "")))
        except RecipientError as e:
            res[field] = request.form.get(field, "")
            res["error"] = str(e)
    return Response(json.dumps(res), mimetype="application/json")


def _set_body(msg, form):
    """Nur Text; ab 2003 Text und HTML, wenn mit dem Editor geschrieben."""
    html = form.get("html", "")
    if html and is03():
        html = sanitize.clean_html(html)
        msg.set_content(sanitize.html_to_text(html))
        msg.add_alternative("<html><body>%s</body></html>" % html, subtype="html")
    else:
        msg.set_content(form.get("body", "").replace("\r\n", "\n"))


def _build_message(form, files, sender):
    msg = EmailMessage()
    to = resolve_recipients(form.get("to", ""))
    cc = resolve_recipients(form.get("cc", ""))
    bcc = resolve_recipients(form.get("bcc", ""))
    msg["From"] = sender
    if to:
        msg["To"] = ", ".join(formataddr(x) for x in to)
    if cc:
        msg["Cc"] = ", ".join(formataddr(x) for x in cc)
    msg["Subject"] = form.get("subject", "")
    msg["Date"] = formatdate(localtime=True)
    msg["Message-ID"] = make_msgid(domain=(CFG.get("maildomain") or "localhost"))
    msg["X-Mailer"] = "ice2k Outlook Web Access"
    imp = form.get("importance", "")
    if imp == "high":
        msg["Importance"] = "high"
        msg["X-Priority"] = "1"
    elif imp == "low":
        msg["Importance"] = "low"
        msg["X-Priority"] = "5"
    if form.get("receipt"):
        msg["Disposition-Notification-To"] = sender
    _set_body(msg, form)
    _add_attachments(msg, form, files)
    return msg, [a for _, a in to + cc + bcc]


def _add_attachments(msg, form, files):
    # Anlagen der Vorlage (Weiterleiten, Entwurf)
    keep = set(int(x) for x in form.getlist("keep_att") if x.isdigit())
    if keep and form.get("ref_f") and form.get("ref_uid"):
        orig, _ = g.mbox.fetch(form["ref_f"], int(form["ref_uid"]), mark_seen=False)
        for i, part in enumerate(orig.walk()):
            if i in keep and not part.is_multipart():
                maintype, _, subtype = part.get_content_type().partition("/")
                msg.add_attachment(part.get_payload(decode=True) or b"", maintype=maintype, subtype=subtype,
                                   filename=part.get_filename() or "Anlage")
    for fs in files:
        if fs and fs.filename:
            data = fs.read()
            ctype = fs.mimetype or "application/octet-stream"
            maintype, _, subtype = ctype.partition("/")
            msg.add_attachment(data, maintype=maintype, subtype=subtype or "octet-stream",
                               filename=os.path.basename(fs.filename.replace("\\", "/")))


@bp.route("/compose", methods=["POST"])
def compose_post():
    form = request.form
    action = form.get("action", "send")
    m = me()
    addr = (m.mail if m and m.mail else "%s@%s" % (g.user, CFG.get("maildomain") or "localhost"))
    sender = formataddr((display_name(), addr))
    d = {k: form.get(k, "") for k in ("to", "cc", "bcc", "subject", "body", "importance", "mode", "ref_f", "ref_uid",
                                  "html", "receipt")}
    d["fwd_attachments"] = []
    try:
        if action == "save":
            msg = EmailMessage()
            msg["From"] = sender
            for h in ("to", "cc", "bcc"):
                if form.get(h):
                    msg[h.capitalize()] = form.get(h)
            msg["Subject"] = form.get("subject", "")
            msg["Date"] = formatdate(localtime=True)
            _set_body(msg, form)
            _add_attachments(msg, form, request.files.getlist("attach"))
            drafts = g.mbox.special("drafts")
            g.mbox.append(drafts.raw, msg.as_bytes(), "(\\Seen \\Draft)")
            if d["mode"] == "draft" and d["ref_uid"]:
                g.mbox.delete(d["ref_f"], [int(d["ref_uid"])])
            return render_template("closewin.html", text="Die Nachricht wurde unter \"Entwürfe\" gespeichert.")
        msg, rcpts = _build_message(form, request.files.getlist("attach"), sender)
        if not rcpts:
            raise RecipientError("Geben Sie mindestens einen Empfänger an.")
        full = over_quota(g.user)
        if full:
            raise RecipientError(full)
        with smtplib.SMTP(CFG["smtp_host"], int(CFG["smtp_port"]), timeout=60) as s:
            s.send_message(msg, from_addr=addr, to_addrs=rcpts)
        del msg["Bcc"]
        sent = g.mbox.special("sent")
        if sent:
            g.mbox.append(sent.raw, msg.as_bytes(), "(\\Seen)")
        if d["mode"] in ("reply", "replyall") and d["ref_uid"]:
            g.mbox.set_flag(d["ref_f"], [int(d["ref_uid"])], "\\Answered")
        if d["mode"] == "forward" and d["ref_uid"] and is03():
            g.mbox.set_flag(d["ref_f"], [int(d["ref_uid"])], "$Forwarded")
        if d["mode"] == "draft" and d["ref_uid"]:
            g.mbox.delete(d["ref_f"], [int(d["ref_uid"])])
        return render_template("closewin.html", text="")
    except RecipientError as e:
        return render_template("compose.html", d=d, error=str(e))
    except (smtplib.SMTPException, OSError) as e:
        return render_template("compose.html", d=d, error="Die Nachricht konnte nicht gesendet werden:\n%s" % e)


# ---------------------------------------------------------------------
# Namen suchen (globales Adressbuch)
# ---------------------------------------------------------------------
@bp.route("/names", methods=["GET", "POST"])
def find_names():
    crit = {k: request.form.get(k, "") for k in ("display", "last", "first", "title", "alias", "company",
                                                  "department", "office", "city")}
    results, error = [], ""
    if request.method == "POST" and any(v.strip() for v in crit.values()):
        try:
            results = directory().search(**crit)
            if not results:
                error = "Es wurden keine passenden Namen gefunden."
        except Exception as e:
            error = "Das Adressbuch ist nicht erreichbar: %s" % e
    return render_template("names.html", crit=crit, results=results, error=error,
                           target=request.args.get("target", ""))


# ---------------------------------------------------------------------
# Kalender
# ---------------------------------------------------------------------
def _week_start(d):
    ws = int(g.prefs.get("week_start", 0))
    return d - dt.timedelta(days=(d.weekday() - ws) % 7)


def _day_bounds(d):
    start = dt.datetime(d.year, d.month, d.day, tzinfo=g.tz)
    return start, start + dt.timedelta(days=1)


def _mini_calendar(sel, view):
    first = sel.replace(day=1)
    start = _week_start(first)
    weeks = []
    d = start
    today = dt.datetime.now(g.tz).date()
    if view == "week":
        sel_from = _week_start(sel)
        sel_to = sel_from + dt.timedelta(days=6)
    elif view == "month":
        sel_from = first
        sel_to = (first.replace(day=28) + dt.timedelta(days=4)).replace(day=1) - dt.timedelta(days=1)
    else:
        sel_from = sel_to = sel
    for _w in range(6):
        row = []
        for _i in range(7):
            row.append({"d": d, "other": d.month != sel.month, "today": d == today,
                        "sel": sel_from <= d <= sel_to})
            d += dt.timedelta(days=1)
        weeks.append(row)
    ws = int(g.prefs.get("week_start", 0))
    heads = [WEEKDAYS_SHORT[(ws + i) % 7][0] for i in range(7)]
    prev_m = (first - dt.timedelta(days=1)).replace(day=1)
    next_m = (first + dt.timedelta(days=32)).replace(day=1)
    return {"title": "%s %d" % (MONTHS[sel.month - 1], sel.year), "weeks": weeks, "heads": heads,
            "prev": prev_m, "next": next_m}


def _events(start, end):
    try:
        return dav().events(start, end, g.tz), ""
    except DavError as e:
        return [], str(e)


def _on_day(events, d):
    s, e = _day_bounds(d)
    out = []
    for ev in events:
        if ev.allday:
            if ev.start.date() <= d < ev.end.date() or (ev.start.date() == d):
                out.append(ev)
        elif ev.start < e and ev.end > s or (ev.start == ev.end and s <= ev.start < e):
            out.append(ev)
    return out


def _day_grid(events, d):
    """Tagesansicht: 48 halbe Stunden, überlappende Termine in Spalten."""
    s, _e = _day_bounds(d)
    timed = [ev for ev in _on_day(events, d) if not ev.allday]
    allday = [ev for ev in _on_day(events, d) if ev.allday]
    items = []
    for ev in timed:
        a = max(0, int((ev.start - s).total_seconds() // 1800))
        b = min(48, max(a + 1, int(-(-(ev.end - s).total_seconds() // 1800))))
        items.append((a, b, ev))
    items.sort(key=lambda x: (x[0], -x[1]))
    lanes = []
    for a, b, ev in items:
        for lane in lanes:
            if lane[-1][1] <= a:
                lane.append((a, b, ev))
                break
        else:
            lanes.append([(a, b, ev)])
    if not lanes:
        lanes = [[]]
    rows = []
    ds, de = int(g.prefs.get("day_start", 8)), int(g.prefs.get("day_end", 17))
    for slot in range(48):
        cells = []
        for lane in lanes:
            hit = None
            for a, b, ev in lane:
                if a == slot:
                    hit = ("start", b - a, ev)
                    break
                if a < slot < b:
                    hit = ("cover", 0, ev)
                    break
            cells.append(hit or ("empty", 1, None))
        rows.append({"slot": slot, "hour": slot // 2, "half": slot % 2, "work": ds * 2 <= slot < de * 2,
                     "cells": cells})
    return rows, allday, len(lanes)


@bp.route("/calendar")
def calendar_view():
    view = request.args.get("view", "day")
    today = dt.datetime.now(g.tz).date()
    d = parse_date(request.args.get("d"), today)
    ctx = {"view": view, "d": d, "mini": _mini_calendar(d, view), "user": display_name(),
           "fmt_time": fmt_time, "WEEKDAYS": WEEKDAYS, "MONTHS": MONTHS, "MONTHS_SHORT": MONTHS_SHORT,
           "today": today, "day_start": int(g.prefs.get("day_start", 8))}
    if view == "week":
        ws = _week_start(d)
        s, _ = _day_bounds(ws)
        events, err = _events(s, s + dt.timedelta(days=7))
        days = [{"d": ws + dt.timedelta(days=i), "events": _on_day(events, ws + dt.timedelta(days=i))} for i in range(7)]
        we = ws + dt.timedelta(days=6)
        ctx.update(days=days, error=err, heading="%d. %s %d - %d. %s %d" % (
            ws.day, MONTHS[ws.month - 1], ws.year, we.day, MONTHS[we.month - 1], we.year))
    elif view == "month":
        first = d.replace(day=1)
        start = _week_start(first)
        s, _ = _day_bounds(start)
        events, err = _events(s, s + dt.timedelta(days=42))
        weeks = []
        cur = start
        for _w in range(6):
            row = []
            for _i in range(7):
                row.append({"d": cur, "other": cur.month != d.month, "today": cur == today,
                            "events": _on_day(events, cur)})
                cur += dt.timedelta(days=1)
            weeks.append(row)
            if cur.month != d.month and cur > first:
                break
        ws = int(g.prefs.get("week_start", 0))
        heads = [WEEKDAYS_SHORT[(ws + i) % 7][0] for i in range(7)]
        ctx.update(weeks=weeks, heads=heads, error=err, heading="%s %d" % (MONTHS[d.month - 1], d.year),
                   split_weekend=(ws == 0))
    else:
        s, e = _day_bounds(d)
        events, err = _events(s, e)
        rows, allday, lanes = _day_grid(events, d)
        ctx.update(rows=rows, allday=allday, lanes=lanes, error=err, heading=fmt_long_date(d))
    return render_template("calendar.html", **ctx)


TIMES = ["%02d:%02d" % (h, m) for h in range(24) for m in (0, 30)]
BUSY_CHOICES = [("FREE", "Frei"), ("TENTATIVE", "Mit Vorbehalt"), ("BUSY", "Gebucht"), ("OOF", "Abwesend")]


@bp.route("/appt", methods=["GET"])
def appointment():
    href = request.args.get("href", "")
    now = dt.datetime.now(g.tz)
    d = parse_date(request.args.get("d"), now.date())
    t = request.args.get("t", "")
    if re.match(r"^\d\d:\d\d$", t):
        start = dt.datetime.combine(d, dt.time(int(t[:2]), int(t[3:]))).replace(tzinfo=g.tz)
    else:
        nh = now.hour + (1 if now.minute else 0)
        start = dt.datetime.combine(d, dt.time(min(nh, 23), 0)).replace(tzinfo=g.tz)
    ev = ical.Event()
    ev.start, ev.end = start, start + dt.timedelta(minutes=30)
    error = ""
    if href:
        try:
            text, _etag = dav().get(href)
            evs = ical.events_from(text, g.tz, href)
            if evs:
                ev = evs[0]
        except DavError as e:
            error = str(e)
    end = ev.end
    if ev.allday:
        end = ev.end - dt.timedelta(days=1)
    return render_template("appt.html", ev=ev, href=href, start_date=ev.start.strftime("%d.%m.%Y"),
                           start_time=fmt_time(ev.start), end_date=end.strftime("%d.%m.%Y"),
                           end_time=fmt_time(ev.end), times=TIMES, busy=BUSY_CHOICES, rrules=ical.RRULES,
                           error=error, wd=WEEKDAYS_SHORT)


@bp.route("/appt", methods=["POST"])
def appointment_post():
    f = request.form
    href = f.get("href", "")
    if f.get("action") == "delete":
        try:
            dav().delete(href)
        except DavError as e:
            return render_template("closewin.html", text=str(e))
        return render_template("closewin.html", text="")
    allday = f.get("allday") == "1"
    sd = parse_date(f.get("start_date"), None)
    ed = parse_date(f.get("end_date"), None)

    def tm(s):
        return dt.time(int(s[:2]), int(s[3:])) if re.match(r"^\d\d:\d\d$", s or "") else dt.time(0, 0)
    err = ""
    if not sd or not ed:
        err = "Geben Sie ein gültiges Datum an (TT.MM.JJJJ)."
    if not err:
        if allday:
            start = dt.datetime.combine(sd, dt.time(0)).replace(tzinfo=g.tz)
            end = dt.datetime.combine(ed, dt.time(0)).replace(tzinfo=g.tz) + dt.timedelta(days=1)
        else:
            start = dt.datetime.combine(sd, tm(f.get("start_time"))).replace(tzinfo=g.tz)
            end = dt.datetime.combine(ed, tm(f.get("end_time"))).replace(tzinfo=g.tz)
        if end < start:
            err = "Das Ende darf nicht vor dem Beginn liegen."
    if not err:
        form = {"summary": f.get("summary", "").strip(), "location": f.get("location", "").strip(),
                "description": f.get("description", "").replace("\r\n", "\n"), "allday": allday,
                "start": start, "end": end, "busy": f.get("busy", "BUSY"), "importance": f.get("importance", "")}
        if "rrule" in f:
            form["rrule"] = f.get("rrule", "")
        try:
            dav().save_event(href, form, tzname())
            return render_template("closewin.html", text="")
        except DavError as e:
            err = str(e)
    ev = ical.Event()
    ev.summary, ev.location, ev.description = f.get("summary", ""), f.get("location", ""), f.get("description", "")
    ev.allday, ev.busy, ev.rrule, ev.importance = allday, f.get("busy", "BUSY"), f.get("rrule", ""), f.get("importance", "")
    return render_template("appt.html", ev=ev, href=href, start_date=f.get("start_date", ""),
                           start_time=f.get("start_time", ""), end_date=f.get("end_date", ""),
                           end_time=f.get("end_time", ""), times=TIMES, busy=BUSY_CHOICES, rrules=ical.RRULES,
                           error=err, wd=WEEKDAYS_SHORT)


# ---------------------------------------------------------------------
# Kontakte
# ---------------------------------------------------------------------
CONTACT_VIEWS = [("cards", "Adresskarten"), ("details", "Adresskarten mit Details"), ("phone", "Telefonliste"),
                 ("company", "Nach Firma"), ("city", "Nach Ort")]


@bp.route("/contacts")
def contacts_view():
    view = request.args.get("view", "cards")
    try:
        cs, err = dav().contacts(), ""
    except DavError as e:
        cs, err = [], str(e)
    groups = []
    if view in ("company", "city"):
        key = "company" if view == "company" else "adr_work_city"
        bucket = {}
        for c in cs:
            k = c.get(key) or c.get("adr_home_city") if view == "city" else c.get(key)
            bucket.setdefault(k or "(Keine)", []).append(c)
        groups = sorted(bucket.items(), key=lambda kv: kv[0].lower())
    return render_template("contacts.html", contacts=cs, view=view, views=CONTACT_VIEWS, groups=groups,
                           error=err, user=display_name(), phones=ical.PHONES)


@bp.route("/contact", methods=["GET"])
def contact():
    href = request.args.get("href", "")
    c, err = ical.Contact(), ""
    if href:
        try:
            c, _text = dav().contact(href)
        except DavError as e:
            err = str(e)
    return render_template("contact.html", c=c, href=href, error=err, phones=ical.PHONES, addrs=ical.ADDRS,
                           emails=ical.EMAILS, fileas=ical.FILE_AS)


@bp.route("/contact", methods=["POST"])
def contact_post():
    f = request.form
    href = f.get("href", "")
    if f.get("action") == "delete":
        try:
            dav().delete(href)
            if is03():
                web03.contacts_changed()
        except DavError as e:
            return render_template("closewin.html", text=str(e))
        return render_template("closewin.html", text="")
    fields = {k: v.strip() for k, v in f.items() if k not in ("href", "action")}
    try:
        dav().save_contact(href, fields)
        if is03():
            web03.contacts_changed()
        return render_template("closewin.html", text="")
    except DavError as e:
        c = ical.Contact()
        c.fields = fields
        return render_template("contact.html", c=c, href=href, error=str(e), phones=ical.PHONES, addrs=ical.ADDRS,
                               emails=ical.EMAILS, fileas=ical.FILE_AS)


@bp.route("/contact/mail")
def contact_mail():
    """Nachricht an Kontakt"""
    return redirect(url_for("owa.compose", to=request.args.get("to", "")))


# ---------------------------------------------------------------------
# Optionen
# ---------------------------------------------------------------------
TIMEZONES = [
    ("Europe/Berlin", "(GMT+01:00) Amsterdam, Berlin, Bern, Rom, Stockholm, Wien"),
    ("Europe/Paris", "(GMT+01:00) Brüssel, Kopenhagen, Madrid, Paris"),
    ("Europe/Prague", "(GMT+01:00) Belgrad, Bratislava, Budapest, Ljubljana, Prag"),
    ("Europe/London", "(GMT) Greenwich-Zeit: Dublin, Edinburgh, Lissabon, London"),
    ("Europe/Athens", "(GMT+02:00) Athen, Istanbul, Minsk"),
    ("Europe/Helsinki", "(GMT+02:00) Helsinki, Riga, Tallinn"),
    ("Europe/Moscow", "(GMT+03:00) Moskau, St. Petersburg, Wolgograd"),
    ("America/New_York", "(GMT-05:00) Eastern Time (USA und Kanada)"),
    ("America/Chicago", "(GMT-06:00) Central Time (USA und Kanada)"),
    ("America/Los_Angeles", "(GMT-08:00) Pacific Time (USA und Kanada); Tijuana"),
    ("Asia/Tokyo", "(GMT+09:00) Osaka, Sapporo, Tokio"),
    ("UTC", "(GMT) Koordinierte Weltzeit"),
]


@bp.route("/options", methods=["GET", "POST"])
def options():
    if is03():
        from .web03 import options03
        return options03()
    msg = ""
    if request.method == "POST":
        p = g.prefs
        try:
            p["week_start"] = int(request.form.get("week_start", "0")) % 7
            p["day_start"] = int(request.form.get("day_start", "8"))
            p["day_end"] = max(p["day_start"] + 1, int(request.form.get("day_end", "17")))
        except ValueError:
            pass
        tzv = request.form.get("timezone", "")
        if tzv in [t for t, _ in TIMEZONES]:
            p["timezone"] = tzv
        p["compare_first"] = "contacts" if request.form.get("compare_first") == "contacts" else "gal"
        save_prefs(g.user, p)
        msg = "Die Optionen wurden gespeichert."
    cur_tz = g.prefs.get("timezone") or CFG.get("timezone")
    return render_template("options.html", p=g.prefs, timezones=TIMEZONES, cur_tz=cur_tz, msg=msg,
                           weekdays=WEEKDAYS, user=display_name())


@bp.route("/password", methods=["GET", "POST"])
def password():
    err = ""
    if request.method == "POST":
        old, new, new2 = request.form.get("old", ""), request.form.get("new", ""), request.form.get("new2", "")
        if new != new2:
            err = "Die Kennwörter stimmen nicht überein."
        elif old != g.password:
            err = "Das alte Kennwort ist falsch."
        else:
            try:
                err = directory().change_password(old, new)
            except Exception as e:
                err = "Das Kennwort konnte nicht geändert werden: %s" % e
            if not err:
                if g.get("session"):
                    g.session.password = new     # die laufende Sitzung gilt weiter
                    return render_template("closewin.html", text="Das Kennwort wurde geändert.", reload=False)
                return render_template("closewin.html", text="Das Kennwort wurde geändert. Melden Sie sich mit dem "
                                                             "neuen Kennwort erneut an.", reload=False)
    return render_template("password.html", error=err, domain=CFG.get("netbios", ""), user=g.user)


def _headers(r):
    r.headers.setdefault("X-Frame-Options", "SAMEORIGIN")
    r.headers.setdefault("Referrer-Policy", "same-origin")
    r.headers.setdefault("X-Content-Type-Options", "nosniff")
    if not request.path.startswith(CFG["prefix"] + "/static/"):
        r.headers.setdefault("Cache-Control", "no-store")
    return r


# ---------------------------------------------------------------------
def create_app(cfg=None):
    global CFG
    CFG = cfg or config.load()
    app = Flask(__name__)
    app.jinja_env.globals["dict"] = dict
    if is03():
        app.jinja_loader = ChoiceLoader([FileSystemLoader(os.path.join(app.root_path, "templates", d))
                                         for d in ("2003", "")])
        # Verbindungen von außen nie in Rahmen fremder Seiten zeigen
        app.after_request(_headers)
    app.jinja_env.trim_blocks = True
    app.jinja_env.lstrip_blocks = True
    app.register_blueprint(bp, url_prefix=CFG["prefix"])

    @app.route("/")
    def root():
        return redirect(CFG["prefix"] + "/")
    return app


from . import web03  # noqa: E402,F401  (hängt die Seiten von 2003 an bp)
