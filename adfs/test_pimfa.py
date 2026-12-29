import io
import json
import unittest
from unittest.mock import Mock, patch
from urllib.parse import parse_qs

from kcapi import ApiError
from pimfa import PrivacyIDEA, endpoint, registry_profile, REG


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


if __name__ == "__main__":
    unittest.main()
