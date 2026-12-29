"""Stateful mock of the Keycloak realm/flow REST interactions."""
import copy
import unittest
from urllib.parse import unquote
from kcapi import Keycloak, ApiError

class Mock(Keycloak):
    def __init__(self):
        self.base = "https://sso.example.org"
        self.calls = []
        self.flows = {}
        self.executions = {}
        self.configs = {}
        self.n = 0
        self.client = {"id":"app-uuid", "clientId":"pilot", "enabled":False, "protocol":"openid-connect",
                       "standardFlowEnabled":True, "directAccessGrantsEnabled":False,
                       "implicitFlowEnabled":False, "serviceAccountsEnabled":False,
                       "attributes":{"ice2k.managed":"true","pkce.code.challenge.method":"S256"}}
        self.policy = "totp"
        self.users = [{"id":"u", "username":"pilot", "enabled":True}]
        self.credentials = [{"type":"otp","secretData":"DO_NOT_RETURN"}, {"type":"webauthn","credentialData":"KEY"}]
        self.fail_provider = None

    def uid(self):
        self.n += 1
        return str(self.n)

    def _request(self, method, path, body=None, **kw):
        self.calls.append((method,path,copy.deepcopy(body)))
        suffix = unquote(path.removeprefix("/admin/realms/test"))
        if suffix == "/clients/app-uuid":
            if method == "PUT":
                self.client.update(copy.deepcopy(body))
            return copy.deepcopy(self.client)
        if suffix == "":
            return {"id":"realm-id", "otpPolicyType":self.policy}
        if suffix.startswith("/users?"):
            return copy.deepcopy(self.users)
        if suffix == "/users/u/credentials":
            return copy.deepcopy(self.credentials)
        if suffix == "/authentication/flows":
            if method == "POST":
                alias = body["alias"]
                self.flows[alias] = {**body,"id":self.uid()}
                self.executions[alias] = []
                return None
            return copy.deepcopy([f for f in self.flows.values() if f["topLevel"]])
        prefix = "/authentication/flows/"
        if suffix.startswith(prefix):
            rest = suffix[len(prefix):]
            if "/" not in rest and method == "GET":
                return copy.deepcopy(next(f for f in self.flows.values() if f["id"] == rest))
            alias, operation = rest.split("/",1)
            rows = self.executions[alias]
            if method == "GET" and operation == "executions":
                return copy.deepcopy(rows)
            if method == "PUT" and operation == "executions":
                next(x for x in rows if x["id"] == body["id"]).update(body)
                return None
            if method == "POST" and operation == "executions/execution":
                if body["provider"] == self.fail_provider:
                    raise ApiError("Provider missing")
                rows.append({"id":self.uid(), "providerId":body["provider"], "requirement":"DISABLED",
                             "requirementChoices":["REQUIRED","ALTERNATIVE","DISABLED"], "level":0})
                return None
            if method == "POST" and operation == "executions/flow":
                child = body["alias"]
                self.flows[child] = {"alias":child,"description":body["description"],"providerId":"basic-flow",
                                     "topLevel":False,"builtIn":False,"id":self.uid()}
                self.executions[child] = []
                rows.append({"id":self.uid(),"displayName":child,"flowId":self.flows[child]["id"],
                             "authenticationFlow":True,"requirement":"DISABLED",
                             "requirementChoices":["CONDITIONAL","REQUIRED","DISABLED"],"level":0})
                return None
        if suffix.startswith("/authentication/executions/") and suffix.endswith("/config") and method == "POST":
            execution_id = suffix.split("/")[3]
            execution = next(x for rows in self.executions.values() for x in rows if x["id"] == execution_id)
            config_id = self.uid()
            execution["authenticationConfig"] = config_id
            self.configs[config_id] = body
            return None
        if suffix.startswith("/authentication/config/"):
            return copy.deepcopy(self.configs[suffix.split("/")[-1]])
        raise AssertionError((method,path,body))

class TestMFA(unittest.TestCase):
    def setUp(self):
        self.api = Mock()

    def apply(self, mode="totp"):
        self.api.configure_mfa("test","app-uuid",mode,attested=True)

    def test_policies(self):
        for mode, factors in self.api.MFA_FACTORS.items():
            with self.subTest(mode=mode):
                self.api = Mock()
                self.apply(mode)
                self.assertFalse(self.api.client["enabled"])
                self.assertEqual(self.api.client["attributes"]["pkce.code.challenge.method"], "S256")
                alias = self.api._mfa_alias("app-uuid",mode)
                self.assertEqual(self.api.client["authenticationFlowBindingOverrides"], {"browser":self.api.flows[alias]["id"]})
                self.assertEqual([x.get("providerId") for x in self.api.executions[alias+"-factor"]],
                                 ["conditional-user-configured",*factors])
                self.assertEqual(self.api.executions[alias+"-deny"][1]["providerId"],"deny-access-authenticator")
                self.assertEqual(self.api.mfa_status("test","app-uuid"), {"policy":mode,"enabled":False})
                self.api.set_enabled("test","app-uuid",True)
                self.assertTrue(self.api.client["enabled"])
                self.assertFalse(any(m=="PUT" and p=="/admin/realms/test" for m,p,b in self.api.calls))

    def test_saml(self):
        self.api.client["protocol"] = "saml"
        self.api.client["attributes"]["saml.allow.ecp.flow"] = "true"
        with self.assertRaises(ApiError): self.apply("webauthn")
        self.api.client["attributes"]["saml.allow.ecp.flow"] = "false"
        self.apply("webauthn")
        self.assertEqual(self.api.mfa_status("test","app-uuid")["policy"],"webauthn")

    def test_require_attestation(self):
        with self.assertRaises(ApiError):
            self.api.configure_mfa("test","app-uuid","totp")
        self.assertEqual(self.api.calls,[])

    def test_enabled_and_unmanaged_refused(self):
        self.api.client["enabled"] = True
        with self.assertRaises(ApiError): self.apply()
        self.api.client["enabled"] = False
        self.api.client["attributes"] = {}
        with self.assertRaises(ApiError): self.apply()
        self.assertEqual(self.api.flows,{})

    def test_other_binding_refused(self):
        self.api.client["authenticationFlowBindingOverrides"] = {"browser":"external"}
        with self.assertRaises(ApiError): self.apply()
        self.assertEqual(self.api.flows,{})

    def test_grant_and_policy_guards(self):
        self.api.client["directAccessGrantsEnabled"] = True
        with self.assertRaises(ApiError): self.apply()
        self.api.client["directAccessGrantsEnabled"] = False
        self.api.client["attributes"]["standard.token.exchange.enabled"] = "true"
        with self.assertRaises(ApiError): self.apply()
        self.api.client["attributes"].pop("standard.token.exchange.enabled")
        self.api.policy = "hotp"
        with self.assertRaises(ApiError): self.apply()
        self.assertEqual(self.api.flows,{})
        self.apply("webauthn")

    def test_partial_flow_never_bound_or_resumed(self):
        self.api.fail_provider = "deny-access-authenticator"
        with self.assertRaises(ApiError): self.apply()
        self.assertNotIn("authenticationFlowBindingOverrides", self.api.client)
        self.api.fail_provider = None
        with self.assertRaises(ApiError): self.apply()

    def test_modified_policy_refuses_enable(self):
        self.apply()
        alias = self.api._mfa_alias("app-uuid","totp")
        self.api.executions[alias+"-factor"][1]["requirement"] = "DISABLED"
        with self.assertRaises(ApiError): self.api.set_enabled("test","app-uuid",True)
        self.assertFalse(self.api.client["enabled"])

    def test_modified_deny_refuses_enable(self):
        self.apply()
        next(iter(self.api.configs.values()))["config"]["check_result"] = "executed"
        with self.assertRaises(ApiError): self.api.set_enabled("test","app-uuid",True)
        self.assertFalse(self.api.client["enabled"])

    def test_switch_and_reuse(self):
        self.apply()
        n = len(self.api.flows)
        self.apply()
        self.assertEqual(len(self.api.flows),n)
        self.apply("webauthn")
        self.assertEqual(self.api.client["attributes"]["ice2k.mfa"],"webauthn")
        self.assertEqual(len(self.api.flows),n+3)

    def test_no_secret_projection(self):
        info = self.api.mfa_credentials("test","pilot")
        self.assertEqual(info,{"username":"pilot","enabled":True,"otp":1,"webauthn":1})
        self.assertNotIn("DO_NOT_RETURN",str(info))
        self.api.users.append({"id":"u2","username":"pilot"})
        with self.assertRaises(ApiError): self.api.mfa_credentials("test","pilot")

    def test_master_refused(self):
        with self.assertRaises(ApiError):
            self.api.configure_mfa("master","app-uuid","totp",attested=True)
        self.assertEqual(self.api.calls,[])
