"""Tests ohne Dienste: python3 -m unittest discover -s tests (im Ordner owa/)."""
import datetime as dt
import os
import sys
import unittest
from zoneinfo import ZoneInfo

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from ice2k_owa import ical, imapmail, sanitize  # noqa: E402

TZ = ZoneInfo("Europe/Berlin")

OUTLOOK = """BEGIN:VCALENDAR
VERSION:2.0
BEGIN:VTIMEZONE
TZID:W. Europe Standard Time
END:VTIMEZONE
BEGIN:VEVENT
UID:abc
DTSTART;TZID="W. Europe Standard Time":20261216T093000
DTEND;TZID="W. Europe Standard Time":20261216T110000
SUMMARY:Besprechung\\, wichtig
LOCATION:Raum 1
X-UNKNOWN:bleibt
DESCRIPTION:Zeile 1\\nZeile 2 mit einer sehr langen Beschreibung, die über mehr als fünfundsiebzig Zeichen geht und gefaltet wird
END:VEVENT
END:VCALENDAR
"""


class IcalTest(unittest.TestCase):
    def test_parse_outlook(self):
        ev = ical.events_from(OUTLOOK, TZ)[0]
        self.assertEqual(ev.summary, "Besprechung, wichtig")
        self.assertEqual(ev.start, dt.datetime(2026, 12, 16, 9, 30, tzinfo=TZ))
        self.assertEqual(ev.end.hour, 11)
        self.assertIn("Zeile 2", ev.description)

    def test_roundtrip_keeps_unknown(self):
        cal = ical.parse(OUTLOOK)
        start = dt.datetime(2026, 12, 17, 14, 0, tzinfo=TZ)
        ical.apply_event(cal, {"summary": "Neu", "location": "", "description": "ä\nö", "allday": False,
                               "start": start, "end": start + dt.timedelta(hours=1)}, "Europe/Berlin")
        text = ical.serialize(cal)
        self.assertIn("X-UNKNOWN:bleibt", text)
        for line in text.split("\r\n"):
            self.assertLessEqual(len(line.encode()), 75)
        ev = ical.events_from(text, TZ)[0]
        self.assertEqual((ev.summary, ev.start, ev.description), ("Neu", start, "ä\nö"))
        tzs = [c.value("TZID") for c in ical.parse(text).children if c.name == "VTIMEZONE"]
        self.assertIn("Europe/Berlin", tzs)

    def test_vtimezone(self):
        vt = ical.vtimezone("Europe/Berlin", 2026)
        rules = {c.name: c.value("RRULE") for c in vt.children}
        self.assertEqual(rules["DAYLIGHT"], "FREQ=YEARLY;BYMONTH=3;BYDAY=-1SU")
        self.assertEqual(rules["STANDARD"], "FREQ=YEARLY;BYMONTH=10;BYDAY=-1SU")

    def test_allday_and_rrule(self):
        cal = ical.new_calendar("Europe/Berlin")
        d = dt.datetime(2026, 12, 18, tzinfo=TZ)
        ical.apply_event(cal, {"summary": "Feier", "location": "", "description": "", "allday": True, "start": d,
                               "end": d + dt.timedelta(days=1), "rrule": "FREQ=YEARLY"}, "Europe/Berlin")
        ev = ical.events_from(ical.serialize(cal), TZ)[0]
        self.assertTrue(ev.allday and ev.recurring)
        occ = ical.expand_rrule(ev, dt.datetime(2027, 1, 1, tzinfo=TZ), dt.datetime(2028, 1, 1, tzinfo=TZ))
        self.assertEqual([o.start.date() for o in occ], [dt.date(2027, 12, 18)])

    def test_vcard(self):
        card = ical.new_card()
        ical.apply_contact(card, {"last": "Maiser", "first": "Hans", "company": "Test; GmbH", "email1": "h@t.de",
                                  "tel_work": "0201", "tel_cell": "0170", "tel_workfax": "0202",
                                  "adr_work_city": "Essen", "adr_postal": "work", "fileas": "ln"})
        c = ical.contact_from(ical.parse(ical.serialize(card)))
        self.assertEqual(c.display(), "Maiser, Hans")
        self.assertEqual((c.get("company"), c.get("tel_work"), c.get("tel_workfax"), c.get("tel_cell")),
                         ("Test; GmbH", "0201", "0202", "0170"))
        self.assertEqual((c.get("adr_work_city"), c.get("adr_postal")), ("Essen", "work"))

    def test_vcard21_types(self):
        c = ical.contact_from(ical.parse("BEGIN:VCARD\nVERSION:2.1\nN:A;B\nTEL;WORK;VOICE:1\nTEL;HOME;VOICE:2\n"
                                         "item1.EMAIL;type=INTERNET:x@y\nEND:VCARD\n"))
        self.assertEqual((c.get("tel_work"), c.get("tel_home"), c.get("email1")), ("1", "2", "x@y"))


class Utf7Test(unittest.TestCase):
    def test_roundtrip(self):
        for s in ("Entwürfe", "Gelöschte Objekte", "A&B", "日本"):
            self.assertEqual(imapmail.utf7_decode(imapmail.utf7_encode(s)), s)
        self.assertEqual(imapmail.utf7_encode("Entwürfe"), "Entw&APw-rfe")
        self.assertEqual(imapmail.utf7_encode("A&B"), "A&-B")


class SanitizeTest(unittest.TestCase):
    def test_clean(self):
        out = sanitize.clean_html('<p onclick="x()">Hi<script>alert(1)</script><img src="http://t/x.gif">'
                                  '<a href="javascript:x">l</a><b style="background:url(x)">b</b></p>')
        self.assertNotIn("script", out)
        self.assertNotIn("onclick", out)
        self.assertNotIn("http://t", out)
        self.assertNotIn("javascript", out)
        self.assertNotIn("url(", out)
        self.assertIn("<b>b</b>", out)

    def test_text(self):
        self.assertEqual(sanitize.html_to_text("<p>a</p><p>b<br>c</p><style>x</style>"), "a\n\nb\nc")


if __name__ == "__main__":
    unittest.main()
