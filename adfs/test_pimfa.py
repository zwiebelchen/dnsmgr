import io
import json
import unittest
from unittest.mock import Mock, patch
from urllib.parse import parse_qs

from kcapi import ApiError
from pimfa import PrivacyIDEA, endpoint, registry_profile, pilot_startup_script, pilot_msi_sha256, REG


class Response(io.BytesIO):
    pass


class PilotTests(unittest.TestCase):
    def response(self, value, token=False):
        data = {"result":{"status":True,"value":value},
                "detail":{"type":"totp","serial":"TOTP123"} if token else {}}
        return Response(json.dumps(data).encode())

    def test_pilot_checks_and_no_password(self):
        opener = Mock()
        opener.open.side_effect = [self.response(False) for _ in range(4)] + [self.response(True,True)]
        api = PrivacyIDEA("https://mfa.example.org/pi","pilot",opener=opener)
        self.assertEqual(len(api.pilot("alice","bob","absent","123456")),5)
        for args in opener.open.call_args_list:
            req = args.args[0]
            self.assertEqual(req.full_url,"https://mfa.example.org/pi/validate/check")
            self.assertEqual(req.method,"POST")
            self.assertEqual(set(parse_qs(req.data.decode(),keep_blank_values=True)),{"user","realm","pass"})
        self.assertEqual(parse_qs(opener.open.call_args.args[0].data.decode())["pass"],["123456"])

    def test_bypass_fails_closed(self):
        api = PrivacyIDEA("https://mfa.example.org","pilot")
        with patch.object(api,"validate",return_value=(True,False)):
            with self.assertRaises(ApiError):
                api.pilot("alice","bob","absent","123456")

    def test_success_without_totp_not_enough(self):
        api = PrivacyIDEA("https://mfa.example.org","pilot")
        with patch.object(api,"validate",side_effect=[(False,False)]*4+[(True,False)]):
            with self.assertRaises(ApiError):
                api.pilot("alice","bob","absent","123456")

    def test_bad_reply(self):
        op = Mock()
        op.open.return_value = Response(b'{"result":{"status":true,"value":"false"}}')
        with self.assertRaises(ApiError):
            PrivacyIDEA("https://mfa.example.org","pilot",opener=op).validate("alice","")

    def test_unsafe_urls_rejected(self):
        for url in ("http://mfa.example.org", "https://user@host", "https://host/../pi",
                    "https://host/pi?secret=x", "https://host/a%0d"):
            with self.assertRaises(ApiError):
                endpoint(url)

    def test_profiles(self):
        params = ("https://mfa.example.org:8443/pi","pilot","EXAMPLE")
        p = registry_profile(*params,"pilot")
        self.assertIn('"enable_filter"="0"',p)
        self.assertIn('"ssl_ignore_unknown_ca"="0"',p)
        self.assertIn('"two_step_send_password"="0"',p)
        self.assertIn('"custom_port"="8443"',p)
        self.assertIn('"EXAMPLE"="pilot"',p)
        with self.assertRaises(ApiError):
            registry_profile(*params,"enforce")
        e = registry_profile(*params,"enforce",attested=True)
        self.assertIn('"cpus_logon"="0e"',e)
        self.assertIn('"cpus_unlock"="0e"',e)
        self.assertIn('"cpus_credui"="0d"',e)
        self.assertIn('"filter_whitelist"=-',e)
        r = registry_profile("","","","recovery")
        self.assertIn(f"[{REG}]",r)
        self.assertIn('"enable_filter"="0"',r)
        self.assertNotIn("hostname",r)


class StartupPilotTests(unittest.TestCase):
    def script(self, **kw):
        options = dict(computer="PILOT1",dns_domain="ad.example.org",
                       unc=r"\\fileserver\software\Provider 3.8.msi",
                       sha256="a"*64,signer="b"*40) | kw
        return pilot_startup_script("https://mfa.example.org:8443/pi","pilot","AD",**options)

    def test_scoped_signed_optional_script(self):
        import base64
        import re
        script = self.script()
        for value in ("$env:COMPUTERNAME -ine 'PILOT1'","$cs.DomainRole -ne 1",
                      "$cs.Domain -ine 'ad.example.org'","$os.ProductType -ne 1",
                      "S-1-5-18", "Get-FileHash -Algorithm SHA256",
                      "Get-AuthenticodeSignature", "$sig.Status -ne 'Valid'",
                      "A"*64,"B"*40,"ENABLE_FILTER=0","CPUS_LOGON=0d",
                      "SSL_IGNORE_UNKNOWN_CA=0","SSL_IGNORE_INVALID_CN=0",
                      "Test-Path -LiteralPath $reg","REBOOT=ReallySuppress"):
            self.assertIn(value,script)
        self.assertNotIn("ENABLE_FILTER=1",script)
        self.assertNotIn("ExecutionPolicy",script)
        self.assertNotIn("EncodedCommand",script)
        self.assertLess(max(map(len,script.splitlines())),7900)
        profile = base64.b64decode(re.search(r"FromBase64String\('([A-Za-z0-9+/=]+)'\)", script)[1]).decode("utf-16")
        self.assertEqual(profile,registry_profile("https://mfa.example.org:8443/pi","pilot","AD","pilot"))
        self.assertLess(script.index("Get-AuthenticodeSignature"),script.index("reg.exe import"))
        self.assertLess(script.index("reg.exe import"),script.index("msiexec.exe"))

    def test_reject_unsafe_values(self):
        for kw in ({"computer":"*"},{"computer":"PILOT1;exit"},{"dns_domain":"ad.example.org'"},
                   {"dns_domain":"ad"},{"unc":r"C:\temp\pi.msi"},
                   {"unc":r"\\.\C$\pi.msi"},{"unc":r"\\server\share\..\pi.msi"},
                   {"unc":r"\\server\share\pi%PATH%.msi"},{"unc":r"\\server\share\pi&foo.msi"},
                   {"sha256":"abc"}, {"signer":"abcd"}):
            with self.subTest(kw=kw),self.assertRaises(ApiError):
                self.script(**kw)

    def test_fingerprint(self):
        from pathlib import Path
        import hashlib
        import tempfile
        with tempfile.TemporaryDirectory() as tmp:
            p=Path(tmp)/"test.msi"
            p.write_bytes(bytes.fromhex("d0cf11e0a1b11ae1")+b"test")
            self.assertEqual(pilot_msi_sha256(p),hashlib.sha256(p.read_bytes()).hexdigest())
            p.write_bytes(b"not an msi")
            with self.assertRaises(ApiError):
                pilot_msi_sha256(p)


if __name__ == "__main__":
    unittest.main()
