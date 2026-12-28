"""Tests für Outlook Web Access 2003, ohne Dienste (IMAP ist eine Attrappe)."""
import os
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from ice2k_owa import config, ical, imapmail, sanitize, session, sieve, web  # noqa: E402


class SieveTest(unittest.TestCase):
    def rules(self, **kw):
        return sieve.merged({"rules": [dict(sieve.RULE_DEFAULTS, **kw)]})

    def test_roundtrip(self):
        d = self.rules(**{"from": 'a"b\\c; d@e', "subject": "Größe", "action": "copy", "folder": "Übersicht"})
        text = sieve.render(d, ["ich@x.de"], "Gelöschte Objekte", "Junk-E-Mail")
        self.assertEqual(sieve.read_data(text), d)
        self.assertIn('header :contains "from" ["a\\"b\\\\c", "d@e"]', text)
        self.assertIn('fileinto :copy :create "Übersicht";', text)

    def test_no_injection(self):
        d = self.rules(name='x\nredirect "boese@y";', subject='"; stop; #')
        text = sieve.render(d, ["i@x"], "T", "J")
        self.assertNotIn('\nredirect "boese@y"', text)
        self.assertIn('["\\"", "stop", "#"]', text)

    def test_junk_order(self):
        d = sieve.merged({"junk": {"on": True, "safe": ["a@b.de", "@gut.de"], "blocked": ["@b.de", "c@gut.de"]}})
        t = sieve.render(d, ["i@x"], "T", "J")
        pos = [t.index(x) for x in ('"a@b.de"', '"c@gut.de"', '["gut.de"]', '["b.de"]')]
        self.assertEqual(pos, sorted(pos))          # Adresse vor Domäne, sicher vor blockiert

    def test_vacation_dots(self):
        t = sieve.render(sieve.merged({"oof": {"on": True, "text": "a\n.\nb", "since": "1"}}), ["i@x"], "T", "J")
        self.assertIn("text:\na\n..\nb\n.\n", t)

    def test_other_script_kept(self):
        t = sieve.render(sieve.merged({"include": "alt"}), ["i@x"], "T", "J")
        self.assertIn('include :personal "alt";', t)


class SessionTest(unittest.TestCase):
    def test_timeout(self):
        s = session.Store()
        t = s.create("u", "p", False, False, 0.2)
        self.assertEqual(s.get(t).user, "u")
        time.sleep(0.15)
        self.assertIsNotNone(s.get(t, touch=False))
        time.sleep(0.1)
        self.assertIsNone(s.get(t))

    def test_throttle(self):
        s = session.Store()
        for _ in range(5):
            self.assertEqual(s.wait("k"), 0)
            s.failed("k")
        self.assertGreater(s.wait("k"), 0)
        s.succeeded("k")
        self.assertEqual(s.wait("k"), 0)


class MiscTest(unittest.TestCase):
    def test_flags(self):
        self.assertEqual(imapmail.flag_color(["\\Seen"]), "")
        self.assertEqual(imapmail.flag_color(["\\Flagged"]), "red")
        self.assertEqual(imapmail.flag_color(["\\Flagged", "$MailFlagBit0", "$MailFlagBit1"]), "green")
        self.assertEqual(imapmail.flag_color(["$FlagComplete"]), "complete")

    def test_topic(self):
        self.assertEqual(imapmail.topic("AW: WG: RE: Angebot"), "Angebot")

    def test_external(self):
        src = '<img src="http://t/x.gif"><img src="cid:a@b"><img src="//t/y.gif">'
        out, n = sanitize.clean_message(src, cids={"a@b": "data:image/gif;base64,AA"})
        self.assertEqual(n, 2)
        self.assertNotIn("//t/", out)
        self.assertIn("data:image/gif", out)
        self.assertIn("http://t/x.gif", sanitize.clean_message(src, external=True)[0])

    def test_task(self):
        t = ical.Task()
        t.summary, t.status, t.percent, t.importance = "A; b", "DEFERRED", 30, "high"
        cal = ical.apply_task(ical.new_todo(), t)
        r = ical.tasks_from(ical.serialize(cal), None)[0]
        self.assertEqual((r.summary, r.status, r.percent, r.importance), ("A; b", "DEFERRED", 30, "high"))
        r.status = "COMPLETED"
        r = ical.tasks_from(ical.serialize(ical.apply_task(cal, r)), None)[0]
        self.assertEqual((r.done, r.percent), (True, 100))

    def test_version(self):
        with tempfile.NamedTemporaryFile("w", suffix=".conf") as f:
            f.write("exchange=2003\n")
            f.flush()
            c = config.load(f.name)
        self.assertEqual((c["exchange"], c["logon"]), ("2003", "forms"))


class LogonTest(unittest.TestCase):
    def app(self, version):
        cfg = dict(config.DEFAULTS, exchange=version, logon="forms" if version == "2003" else "basic",
                   prefs_dir=tempfile.gettempdir())
        return web.create_app(cfg).test_client()

    def test_2000_unchanged(self):
        r = self.app("2000").get("/exchange/")
        self.assertEqual(r.status_code, 401)
        self.assertIn("Basic", r.headers["WWW-Authenticate"])
        self.assertEqual(self.app("2000").get("/exchange/logon").status_code, 401)

    def test_2003_redirect(self):
        c = self.app("2003")
        r = c.get("/exchange/folder?f=INBOX")
        self.assertEqual(r.status_code, 302)
        self.assertIn("/exchange/logon?url=", r.headers["Location"])
        self.assertEqual(c.get("/exchange/ping").status_code, 440)
        for bad in ("//evil", "https://evil/exchange/", "/exchange/\\evil"):
            self.assertIn('value="/exchange/"', c.get("/exchange/logon", query_string={"url": bad}).get_data(True))

    def test_cross_site_post(self):
        c = self.app("2003")
        self.assertEqual(c.post("/exchange/action", headers={"Sec-Fetch-Site": "cross-site"}).status_code, 403)
        self.assertEqual(c.post("/exchange/action", headers={"Origin": "http://evil"}).status_code, 403)
        self.assertEqual(c.post("/exchange/action").status_code, 440)


if __name__ == "__main__":
    unittest.main()
