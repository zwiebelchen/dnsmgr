"""Small, allowlisted FreeIPA management API. No password or OTP seed handling."""
from datetime import datetime, timezone
import re

class IPAError(Exception):
    pass

NAME = re.compile(r"[a-zA-Z0-9_][a-zA-Z0-9_.-]{0,63}\Z")
FQDN = re.compile(r"(?=.{1,253}\Z)(?:[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\.)+[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\Z")
PROTECTED = {"admin", "admins", "trust admins", "editors", "ipausers"}
LIMIT = 200
TABLES = {
    # Never relay entire IPA entries to the GUI: some contain private data.
    "users": ("user_find", ("uid", "givenname", "sn", "nsaccountlock", "ipauserauthtype")),
    "groups": ("group_find", ("cn", "description", "gidnumber", "member_user", "member_group")),
    "hosts": ("host_find", ("fqdn", "description", "has_keytab", "managedby_host")),
    "hbac": ("hbacrule_find", ("cn", "ipaenabledflag", "usercategory", "hostcategory", "servicecategory", "memberuser_user", "memberhost_host")),
    "sudo": ("sudorule_find", ("cn", "ipaenabledflag", "usercategory", "hostcategory", "cmdcategory", "memberuser_user", "memberhost_host")),
    "trusts": ("trust_find", ("cn", "ipanttrusteddomainsid", "trustdirection", "trusttype")),
}
TOKEN_FIELDS = ("ipatokenuniqueid", "ipatokenowner", "type", "description", "ipatokendisabled", "ipatokennotbefore", "ipatokennotafter")
WRITES = {"user_add", "group_add", "member_add", "member_remove", "otp_prepare", "otp_require"}

def need(ok, message):
    if not ok:
        raise IPAError(message)

def name(value):
    need(isinstance(value, str) and NAME.fullmatch(value), "Invalid native IPA name (letters, digits, dot, underscore, hyphen; max 64).")
    return value.lower()

def label(value, optional=False):
    need(isinstance(value, str) and len(value)<=256 and not any(ord(c)<32 or ord(c)==127 for c in value) and (optional or bool(value.strip())), "Invalid text field.")
    return value.strip()

def values(entry, key):
    value = entry.get(key, [])
    if isinstance(value, (tuple,list)):
        return list(value)
    return [] if value is None else [value]

def strings(entry, key):
    return [str(v) for v in values(entry, key)]

def project(entry, fields):
    return {f: ", ".join(strings(entry,f)) for f in fields}

def scalar(entry, key):
    vals = values(entry, key)
    need(len(vals)==1, "Missing or ambiguous IPA field: "+key)
    return str(vals[0])

def flag(entry, key, default=False):
    vals = values(entry,key)
    if not vals:
        return default
    need(len(vals)==1 and str(vals[0]).lower() in ("true","false","1","0"), "Unrecognized boolean: "+key)
    return str(vals[0]).lower() in ("true","1")

def timestamp(value):
    if isinstance(value,datetime):
        return value.replace(tzinfo=value.tzinfo or timezone.utc).astimezone(timezone.utc)
    for fmt in ("%Y%m%d%H%M%SZ","%Y-%m-%dT%H:%M:%SZ"):
        try:
            return datetime.strptime(str(value),fmt).replace(tzinfo=timezone.utc)
        except ValueError:
            pass
    raise IPAError("Unrecognized OTP validity timestamp; check in IPA web console.")

def token_active(entry, now):
    if flag(entry,"ipatokendisabled"):
        return False
    for field, check in (("ipatokennotbefore", lambda t: t<=now), ("ipatokennotafter", lambda t: now<t)):
        vals=values(entry,field)
        if vals:
            need(len(vals)==1, "Ambiguous OTP validity.")
            if not check(timestamp(vals[0])):
                return False
    return True

class Manager:
    def __init__(self, command, realm, server, domain, principal):
        self.command=command
        self.realm=str(realm).upper()
        self.server=str(server).lower()
        self.domain=str(domain).lower()
        need(FQDN.fullmatch(self.server) and FQDN.fullmatch(self.domain) and self.realm == self.domain.upper(),"Invalid or unexpected enrolled IPA server/realm.")
        need("@" in principal and principal.rsplit("@",1)[1].upper()==self.realm,"A native IPA Kerberos ticket in the configured realm is required.")
        result=self.call("user_find", whoami=True, all=True, sizelimit=2)
        need(not result.get("truncated") and len(result.get("result",[]))==1, "Cannot identify a native IPA account.")
        self.caller=scalar(result["result"][0],"uid").lower()
        need(principal.casefold() in {x.casefold() for x in strings(result["result"][0],"krbprincipalname")}, "Ticket identity does not match IPA account.")
        self.identity={"realm":self.realm,"server":self.server,"domain":self.domain,"user":self.caller}

    def call(self, cmd, *args, **kwargs):
        return self.command(cmd,*args,**kwargs)

    def user(self, uid):
        uid=name(uid)
        entry=self.call("user_show",uid,all=True,no_members=False)["result"]
        need(scalar(entry,"uid").casefold()==uid and (uid+"@"+self.realm).casefold() in {x.casefold() for x in strings(entry,"krbprincipalname")}, "Not a native IPA user.")
        return entry

    def tokens(self, uid):
        self.user(uid)
        entries=[]
        truncated=False
        for kind in ("totp","hotp"):
            found=self.call("otptoken_find",ipatokenowner=uid,type=kind,sizelimit=LIMIT)
            truncated |= bool(found.get("truncated"))
            entries.extend(found["result"])
        return entries,truncated

    def current_types(self, entry):
        types=strings(entry,"ipauserauthtype")
        if not types:
            types=strings(self.call("config_show",all=True)["result"],"ipauserauthtype")
        return set(t.lower() for t in types) or {"password"}

    def pilot(self, uid, require, attested):
        entry=self.user(uid)
        groups={s.casefold() for k in ("memberof_group","memberofindirect_group") for s in strings(entry,k)}
        need(uid != self.caller and uid not in PROTECTED and not groups.intersection({"admins","trust admins"}), "Pilot excludes current administrator and built-in privileged users.")
        need(not flag(entry,"nsaccountlock"), "User account is disabled.")
        current=self.current_types(entry)
        need(current in ({"password"},{"password","otp"},{"otp"}), "Existing authentication methods are not password/OTP only; no change.")
        if current=={"otp"}:
            return {"message":"OTP already required; no change."}
        if require:
            need(attested is True and current=={"password","otp"}, "Prepare first, confirm verified OTP login and separate recovery administration.")
            tokens,truncated=self.tokens(uid)
            need(not truncated and any(token_active(t,datetime.now(timezone.utc)) for t in tokens), "No verifiably active token, or incomplete inventory.")
            target=["otp"]
        else:
            if current=={"password","otp"}:
                return {"message":"Password and OTP already permitted; password-only login is still possible."}
            target=["password","otp"]
        self.call("user_mod",uid,ipauserauthtype=target)
        actual=self.current_types(self.user(uid))
        need(actual==set(target),"Postcondition could not be verified. Refresh; do not retry blindly.")
        return {"message":"OTP-only authentication type configured for this native IPA user; test Kerberos/PAM and LDAP separately." if require else "OTP permitted. Password-only login remains possible until enforcement."}

    def execute(self, req):
        need(isinstance(req,dict),"Invalid request.")
        op=req.get("op")
        if op=="connect":
            return {"identity":self.identity}
        need(req.get("identity")==self.identity,"IPA server or administrator identity changed. Reconnect.")
        if op in TABLES:
            cmd,fields=TABLES[op]
            search=label(req.get("search",""),True)
            options={"sizelimit":LIMIT,"all":True,"no_members":False} if op!="trusts" else {"sizelimit":LIMIT}
            found=self.call(cmd,*([search] if search else []),**options)
            return {"rows":[project(x,fields) for x in found["result"]], "truncated":bool(found.get("truncated"))}
        if op=="otp":
            uid=name(req.get("uid"))
            rows,truncated=self.tokens(uid)
            return {"rows":[project(x,TOKEN_FIELDS) for x in rows],"truncated":truncated,
                    "auth_types":sorted(self.current_types(self.user(uid)))}
        need(op in WRITES,"Unknown operation.")
        need(req.get("confirm") is True,"Explicit confirmation required.")
        if op=="user_add":
            uid=name(req.get("uid"))
            self.call("user_add",uid,givenname=label(req.get("given")),sn=label(req.get("surname")))
            self.user(uid)
            return {"message":"Native IPA user created without password. Set initial credentials separately."}
        if op=="group_add":
            group=name(req.get("group"))
            need(group not in PROTECTED,"Protected group.")
            self.call("group_add",group,description=label(req.get("description",""),True))
            return {"message":"IPA group created."}
        if op in {"member_add","member_remove"}:
            group=name(req.get("group"))
            uid=name(req.get("uid"))
            need(group not in PROTECTED and uid!=self.caller,"Protected group or current account.")
            self.user(uid)
            result=self.call("group_add_member" if op=="member_add" else "group_remove_member",group,user=[uid])
            need(result.get("completed")==1,"IPA did not report one successful membership change; refresh before retrying.")
            return {"message":"Group membership updated."}
        if op in {"otp_prepare","otp_require"}:
            return self.pilot(name(req.get("uid")),op=="otp_require",req.get("attested"))
        raise IPAError("Unknown operation.")
