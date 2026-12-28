"""Kalender und Kontakte über CalDAV/CardDAV (SOGo).

Die Oberfläche speichert selbst nichts: Sie liest und schreibt Termine
(iCalendar) und Kontakte (vCard) beim Groupware-Server, mit dem
Windows-Konto des Benutzers. Voreingestellt sind die Pfade von SOGo
(/SOGo/dav/<benutzer>/Calendar/personal/); jeder andere CalDAV-Server
geht über dav_calendar/dav_contacts in /etc/ice2k/owa.conf.
"""
import base64
import datetime as dt
import http.client
import urllib.parse
import uuid
import xml.etree.ElementTree as ET

from . import ical

NS = {"d": "DAV:", "c": "urn:ietf:params:xml:ns:caldav", "a": "urn:ietf:params:xml:ns:carddav"}


class DavError(Exception):
    pass


class Dav:
    def __init__(self, cfg, user, password):
        self.cfg = cfg
        self.user = user
        self.auth = "Basic " + base64.b64encode(("%s:%s" % (user, password)).encode("utf-8")).decode()
        base = cfg["dav_base"].rstrip("/")
        self.cal_url = cfg["dav_calendar"].format(base=base, user=urllib.parse.quote(user))
        self.card_url = cfg["dav_contacts"].format(base=base, user=urllib.parse.quote(user))

    def request(self, method, url, body=None, headers=None):
        u = urllib.parse.urlsplit(url)
        cls = http.client.HTTPSConnection if u.scheme == "https" else http.client.HTTPConnection
        conn = cls(u.hostname, u.port, timeout=30)
        h = {"Authorization": self.auth, "User-Agent": "ice2k-owa"}
        if headers:
            h.update(headers)
        if isinstance(body, str):
            body = body.encode("utf-8")
        try:
            conn.request(method, u.path + ("?" + u.query if u.query else ""), body=body, headers=h)
            resp = conn.getresponse()
            data = resp.read()
            return resp.status, dict((k.lower(), v) for k, v in resp.getheaders()), data
        except OSError as e:
            raise DavError("Der Kalender-/Kontaktdienst ist nicht erreichbar (%s)." % e)
        finally:
            conn.close()

    def absolute(self, href):
        if href.startswith("http"):
            return href
        u = urllib.parse.urlsplit(self.cal_url)
        return "%s://%s%s" % (u.scheme, u.netloc, href)

    def _multistatus(self, data):
        try:
            root = ET.fromstring(data)
        except ET.ParseError:
            raise DavError("Ungültige Antwort des Kalender-/Kontaktdienstes.")
        out = []
        for r in root.findall("d:response", NS):
            href = urllib.parse.unquote(r.findtext("d:href", "", NS))
            props = {}
            for ps in r.findall("d:propstat", NS):
                if "200" not in (ps.findtext("d:status", "", NS) or ""):
                    continue
                for p in ps.find("d:prop", NS) or []:
                    props[p.tag] = p
            out.append((href, props))
        return out

    # -----------------------------------------------------------------
    # Termine
    # -----------------------------------------------------------------
    def events(self, start, end, tz):
        """Termine im Zeitraum, Serien aufgelöst; start/end mit tzinfo."""
        s, e = ical.fmt_utc(start), ical.fmt_utc(end)
        body = (
            '<?xml version="1.0" encoding="utf-8"?>'
            '<c:calendar-query xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav">'
            '<d:prop><d:getetag/><c:calendar-data><c:expand start="%s" end="%s"/></c:calendar-data></d:prop>'
            '<c:filter><c:comp-filter name="VCALENDAR"><c:comp-filter name="VEVENT">'
            '<c:time-range start="%s" end="%s"/></c:comp-filter></c:comp-filter></c:filter>'
            '</c:calendar-query>' % (s, e, s, e))
        status, _h, data = self.request("REPORT", self.cal_url, body,
                                        {"Depth": "1", "Content-Type": "application/xml; charset=utf-8"})
        if status == 404:
            return []
        if status != 207:
            raise DavError("Der Kalender konnte nicht gelesen werden (HTTP %d)." % status)
        out = []
        for href, props in self._multistatus(data):
            cd = props.get("{urn:ietf:params:xml:ns:caldav}calendar-data")
            if cd is None or not cd.text:
                continue
            etag = props.get("{DAV:}getetag")
            for ev in ical.events_from(cd.text, tz, href, etag.text if etag is not None else ""):
                for occ in ical.expand_rrule(ev, start, end):
                    if occ.end > start and occ.start < end or (occ.start == occ.end and start <= occ.start < end):
                        out.append(occ)
        out.sort(key=lambda x: (not x.allday, x.start))
        return out

    def get(self, href):
        status, headers, data = self.request("GET", self.absolute(href))
        if status != 200:
            raise DavError("Das Element wurde nicht gefunden (HTTP %d)." % status)
        return data.decode("utf-8", "replace"), headers.get("etag", "")

    def put(self, href, text, content_type, etag=None):
        h = {"Content-Type": content_type + "; charset=utf-8"}
        if etag:
            h["If-Match"] = etag
        else:
            h["If-None-Match"] = "*"
        status, _h, data = self.request("PUT", self.absolute(href), text, h)
        if status == 412:
            raise DavError("Das Element wurde inzwischen von einem anderen Programm geändert.\n"
                           "Öffnen Sie es erneut.")
        if status not in (200, 201, 204):
            raise DavError("Speichern fehlgeschlagen (HTTP %d): %s" % (status, data[:300].decode("utf-8", "replace")))

    def delete(self, href):
        status, _h, _d = self.request("DELETE", self.absolute(href))
        if status not in (200, 204, 404):
            raise DavError("Löschen fehlgeschlagen (HTTP %d)." % status)

    def new_event_href(self):
        return urllib.parse.urlsplit(self.cal_url).path + "%s.ics" % uuid.uuid4()

    def save_event(self, href, form, tzname):
        if href:
            text, etag = self.get(href)
            cal = ical.parse(text)
        else:
            href, etag, cal = self.new_event_href(), None, ical.new_calendar(tzname)
        ical.apply_event(cal, form, tzname)
        self.put(href, ical.serialize(cal), "text/calendar", etag)
        return href

    # -----------------------------------------------------------------
    # Aufgaben (im selben Kalender wie die Termine)
    # -----------------------------------------------------------------
    def tasks(self, tz):
        body = ('<?xml version="1.0" encoding="utf-8"?>'
                '<c:calendar-query xmlns:d="DAV:" xmlns:c="urn:ietf:params:xml:ns:caldav">'
                '<d:prop><d:getetag/><c:calendar-data/></d:prop>'
                '<c:filter><c:comp-filter name="VCALENDAR"><c:comp-filter name="VTODO"/></c:comp-filter></c:filter>'
                '</c:calendar-query>')
        status, _h, data = self.request("REPORT", self.cal_url, body,
                                        {"Depth": "1", "Content-Type": "application/xml; charset=utf-8"})
        if status == 404:
            return []
        if status != 207:
            raise DavError("Die Aufgaben konnten nicht gelesen werden (HTTP %d)." % status)
        out = []
        for href, props in self._multistatus(data):
            cd = props.get("{urn:ietf:params:xml:ns:caldav}calendar-data")
            if cd is not None and cd.text:
                etag = props.get("{DAV:}getetag")
                out += ical.tasks_from(cd.text, tz, href, etag.text if etag is not None else "")
        return out

    def task(self, href, tz):
        text, etag = self.get(href)
        ts = ical.tasks_from(text, tz, href, etag)
        if not ts:
            raise DavError("Das Element ist keine Aufgabe.")
        return ts[0]

    def save_task(self, href, task):
        if href:
            text, etag = self.get(href)
            cal = ical.parse(text)
        else:
            href, etag, cal = self.new_event_href(), None, ical.new_todo()
        self.put(href, ical.serialize(ical.apply_task(cal, task)), "text/calendar", etag)
        return href

    # -----------------------------------------------------------------
    # Kontakte
    # -----------------------------------------------------------------
    def contacts(self):
        body = ('<?xml version="1.0" encoding="utf-8"?>'
                '<a:addressbook-query xmlns:d="DAV:" xmlns:a="urn:ietf:params:xml:ns:carddav">'
                '<d:prop><d:getetag/><a:address-data/></d:prop></a:addressbook-query>')
        status, _h, data = self.request("REPORT", self.card_url, body,
                                        {"Depth": "1", "Content-Type": "application/xml; charset=utf-8"})
        if status == 404:
            return []
        if status != 207:
            # manche Server können keine addressbook-query ohne Filter
            return self._contacts_propfind()
        out = []
        for href, props in self._multistatus(data):
            ad = props.get("{urn:ietf:params:xml:ns:carddav}address-data")
            if ad is None or not ad.text:
                continue
            etag = props.get("{DAV:}getetag")
            out.append(ical.contact_from(ical.parse(ad.text), href, etag.text if etag is not None else ""))
        out.sort(key=lambda c: c.display().lower())
        return out

    def _contacts_propfind(self):
        status, _h, data = self.request("PROPFIND", self.card_url,
                                        '<?xml version="1.0"?><d:propfind xmlns:d="DAV:"><d:prop><d:getetag/>'
                                        '<d:getcontenttype/></d:prop></d:propfind>',
                                        {"Depth": "1", "Content-Type": "application/xml"})
        if status != 207:
            raise DavError("Die Kontakte konnten nicht gelesen werden (HTTP %d)." % status)
        out = []
        base = urllib.parse.urlsplit(self.card_url).path
        for href, _props in self._multistatus(data):
            if href.rstrip("/") == base.rstrip("/"):
                continue
            text, etag = self.get(href)
            out.append(ical.contact_from(ical.parse(text), href, etag))
        out.sort(key=lambda c: c.display().lower())
        return out

    def contact(self, href):
        text, etag = self.get(href)
        return ical.contact_from(ical.parse(text), href, etag), text

    def save_contact(self, href, fields):
        if href:
            text, etag = self.get(href)
            card = ical.parse(text)
        else:
            href = urllib.parse.urlsplit(self.card_url).path + "%s.vcf" % uuid.uuid4()
            etag, card = None, ical.new_card()
        ical.apply_contact(card, fields)
        self.put(href, ical.serialize(card), "text/vcard", etag)
        return href


def today(tz):
    return dt.datetime.now(tz).date()
