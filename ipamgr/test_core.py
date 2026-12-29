import unittest
from datetime import datetime, timezone
from core import Manager, IPAError, token_active, TOKEN_FIELDS

class Fake:
    def __init__(self):
        self.calls=[]
        self.entries={
            "operator":{"uid":["operator"],"krbprincipalname":["operator@IPA.EXAMPLE.ORG"],"memberof_group":["admins"]},
            "alice":{"uid":["alice"],"krbprincipalname":["alice@IPA.EXAMPLE.ORG"],"ipauserauthtype":["password"],"nsaccountlock":False},
            "bob":{"uid":["bob"],"krbprincipalname":["bob@IPA.EXAMPLE.ORG"],"memberofindirect_group":["admins"]},
            "foreign":{"uid":["foreign"],"krbprincipalname":["foreign@AD.EXAMPLE.ORG"]},
        }
        self.token=[{"ipatokenuniqueid":["token-1"],"ipatokenowner":["alice"],"ipatokendisabled":False,"ipatokenotpkey":["SECRET"],"uri":["otpauth://SECRET"]}]
        self.truncated=False
    def __call__(self,cmd,*a,**kw):
        self.calls.append((cmd,a,kw))
        if cmd=="user_find":
            return {"result":[self.entries["operator"]] if kw.get("whoami") else list(self.entries.values()),"truncated":False}
        if cmd=="user_show":return {"result":self.entries[a[0]]}
        if cmd=="config_show":return {"result":{"ipauserauthtype":["password"]}}
        if cmd=="user_add":
            self.entries[a[0]]={"uid":[a[0]],"krbprincipalname":[a[0]+"@IPA.EXAMPLE.ORG"]}
            return {}
        if cmd=="user_mod":
            self.entries[a[0]]["ipauserauthtype"]=kw["ipauserauthtype"]
            return {}
        if cmd=="otptoken_find":return {"result":self.token if kw["type"]=="totp" else [],"truncated":self.truncated}
        if cmd in ("group_add_member","group_remove_member"):return {"completed":1}
        if cmd=="trust_find":
            assert "no_members" not in kw and "all" not in kw
            return {"result":[{"cn":["ad.example.org"],"ipanttrustauthincoming":["SECRET"]}],"truncated":False}
        return {"result":[],"truncated":False}

class Tests(unittest.TestCase):
    def setUp(self):
        self.fake=Fake()
        self.m=Manager(self.fake,"IPA.EXAMPLE.ORG","ipa01.ipa.example.org","ipa.example.org","operator@IPA.EXAMPLE.ORG")
        self.base={"identity":self.m.identity,"confirm":True}
    def runop(self,op,**kw): return self.m.execute(dict(self.base,op=op,**kw))
    def reject(self,op,**kw):
        before=len([x for x in self.fake.calls if x[0] in ("user_mod","user_add","group_add","group_add_member","group_remove_member")])
        with self.assertRaises(IPAError):self.runop(op,**kw)
        after=len([x for x in self.fake.calls if x[0] in ("user_mod","user_add","group_add","group_add_member","group_remove_member")])
        self.assertEqual(before,after)
    def test_identity(self): self.assertEqual(self.m.execute({"op":"connect"})["identity"]["user"],"operator")
    def test_foreign_principal(self):
        with self.assertRaises(IPAError):Manager(self.fake,"IPA.EXAMPLE.ORG","ipa01.ipa.example.org","ipa.example.org","alice@AD.EXAMPLE.ORG")
    def test_wrong_caller(self):
        with self.assertRaises(IPAError):Manager(self.fake,"IPA.EXAMPLE.ORG","ipa01.ipa.example.org","ipa.example.org","alice@IPA.EXAMPLE.ORG")
    def test_identity_change(self):
        with self.assertRaises(IPAError):self.m.execute({"op":"user_add","identity":{},"confirm":True})
    def test_no_confirmation(self):
        with self.assertRaises(IPAError):self.m.execute({"op":"user_add","identity":self.m.identity})
    def test_user_add(self):
        self.runop("user_add",uid="charlie",given="Charlie",surname="Test")
        self.assertIn("charlie",self.fake.entries)
    def test_invalid_user(self):self.reject("user_add",uid="bad;cmd",given="T",surname="X")
    def test_group(self):
        self.runop("group_add",group="linux-team",description="Test")
        self.runop("member_add",group="linux-team",uid="alice")
        self.runop("member_remove",group="linux-team",uid="alice")
        self.assertIn(("group_add_member",("linux-team",),{"user":["alice"]}),self.fake.calls)
    def test_protected_group(self):self.reject("member_add",group="admins",uid="alice")
    def test_foreign_user(self):self.reject("member_add",group="linux-team",uid="foreign")
    def test_self_membership(self):self.reject("member_remove",group="linux-team",uid="operator")
    def test_trust_sanitization(self):
        self.assertNotIn("SECRET",str(self.runop("trusts")))
    def test_token_sanitization(self):
        result=self.runop("otp",uid="alice")
        self.assertNotIn("SECRET",str(result))
        self.assertEqual(set(result["rows"][0]),set(TOKEN_FIELDS))
    def test_prepare(self):
        self.runop("otp_prepare",uid="alice")
        self.assertEqual(set(self.fake.entries["alice"]["ipauserauthtype"]),{"password","otp"})
    def test_require(self):
        self.runop("otp_prepare",uid="alice")
        self.runop("otp_require",uid="alice",attested=True)
        self.assertEqual(self.fake.entries["alice"]["ipauserauthtype"],["otp"])
        self.runop("otp_prepare",uid="alice")
        self.assertEqual(self.fake.entries["alice"]["ipauserauthtype"],["otp"])
    def test_require_without_prepare(self):self.reject("otp_require",uid="alice",attested=True)
    def test_require_without_attestation(self):
        self.runop("otp_prepare",uid="alice")
        self.reject("otp_require",uid="alice")
    def test_missing_token(self):
        self.runop("otp_prepare",uid="alice")
        self.fake.token=[]
        self.reject("otp_require",uid="alice",attested=True)
    def test_disabled_token(self):
        self.runop("otp_prepare",uid="alice")
        self.fake.token[0]["ipatokendisabled"]=True
        self.reject("otp_require",uid="alice",attested=True)
    def test_expired_token(self):
        self.runop("otp_prepare",uid="alice")
        self.fake.token[0]["ipatokennotafter"]=["20000101000000Z"]
        self.reject("otp_require",uid="alice",attested=True)
    def test_future_token(self):
        self.assertFalse(token_active({"ipatokennotbefore":["29990101000000Z"]},datetime.now(timezone.utc)))
    def test_truncated_token(self):
        self.runop("otp_prepare",uid="alice")
        self.fake.truncated=True
        self.reject("otp_require",uid="alice",attested=True)
    def test_admin_guard(self):
        self.reject("otp_prepare",uid="operator")
        self.reject("otp_prepare",uid="bob")
    def test_other_auth(self):
        self.fake.entries["alice"]["ipauserauthtype"]=["password","passkey"]
        self.reject("otp_prepare",uid="alice")
    def test_inherited_otp(self):
        self.fake.entries["alice"].pop("ipauserauthtype")
        self.runop("otp_prepare",uid="alice")
        self.assertEqual(set(self.fake.entries["alice"]["ipauserauthtype"]),{"password","otp"})
    def test_unknown_operation(self):self.reject("otptoken_add")

if __name__=="__main__":unittest.main()
