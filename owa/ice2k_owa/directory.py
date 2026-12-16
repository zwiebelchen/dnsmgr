"""Globales Adressbuch und Kennwort -- Active Directory (Samba) über LDAPS.

Angemeldet wird mit dem Konto des Benutzers selbst; die Oberfläche hat
kein eigenes Dienstkonto.
"""
import ssl

try:
    import ldap3
    from ldap3.utils.conv import escape_filter_chars
except ImportError:          # Tests ohne ldap3
    ldap3 = None

    def escape_filter_chars(s):
        return s

ATTRS = ["displayName", "givenName", "sn", "title", "sAMAccountName", "company", "department",
         "physicalDeliveryOfficeName", "l", "mail", "proxyAddresses", "telephoneNumber", "mobile",
         "userAccountControl", "objectClass"]


class Entry:
    def __init__(self, a):
        def g(k):
            v = a.get(k)
            if isinstance(v, list):
                v = v[0] if v else ""
            return str(v) if v is not None else ""
        self.display = g("displayName") or (g("givenName") + " " + g("sn")).strip() or g("sAMAccountName")
        self.first, self.last = g("givenName"), g("sn")
        self.title, self.alias = g("title"), g("sAMAccountName")
        self.company, self.department = g("company"), g("department")
        self.office, self.city = g("physicalDeliveryOfficeName"), g("l")
        self.phone, self.mobile = g("telephoneNumber"), g("mobile")
        self.mail = g("mail")
        for p in a.get("proxyAddresses") or []:
            if str(p).startswith("SMTP:"):
                self.mail = str(p)[5:]
        self.is_group = "group" in [str(x).lower() for x in (a.get("objectClass") or [])]


class Directory:
    def __init__(self, cfg, user, password):
        if ldap3 is None:
            raise RuntimeError("python3-ldap3 fehlt.")
        self.cfg = cfg
        tls = ldap3.Tls(validate=ssl.CERT_NONE)    # Sambas Zertifikat ist selbstsigniert; nur lokal
        self.server = ldap3.Server(cfg["ldap_url"], use_ssl=cfg["ldap_url"].startswith("ldaps"), tls=tls,
                                   connect_timeout=10)
        self.user = user
        self.conn = ldap3.Connection(self.server, user="%s@%s" % (user, cfg["realm"]), password=password,
                                     auto_bind=True, raise_exceptions=False, receive_timeout=20)

    def close(self):
        try:
            self.conn.unbind()
        except Exception:
            pass

    def search(self, **crit):
        """Kriterien wie im Dialog "Namen suchen" (Teilwörter am Anfang)."""
        mapping = {"display": "displayName", "last": "sn", "first": "givenName", "title": "title",
                   "alias": "sAMAccountName", "company": "company", "department": "department",
                   "office": "physicalDeliveryOfficeName", "city": "l"}
        parts = []
        for k, v in crit.items():
            v = (v or "").strip()
            if v and k in mapping:
                parts.append("(%s=%s*)" % (mapping[k], escape_filter_chars(v)))
        base = "(&(|(&(objectCategory=person)(objectClass=user))(objectClass=group)(objectClass=contact))(mail=*)" \
               "(!(userAccountControl:1.2.840.113556.1.4.803:=2))%s)" % "".join(parts)
        self.conn.search(self.cfg["base_dn"], base, attributes=ATTRS, size_limit=200)
        out = [Entry(e["attributes"]) for e in self.conn.response or [] if e.get("type") == "searchResEntry"]
        out.sort(key=lambda e: e.display.lower())
        return out

    def resolve(self, text):
        """Name prüfen: genau ein Treffer über Anzeigename, Alias oder Adresse."""
        t = escape_filter_chars(text.strip())
        if not t:
            return []
        f = "(&(mail=*)(|(displayName=%s*)(sAMAccountName=%s)(mail=%s)(proxyAddresses=smtp:%s)(sn=%s*)(givenName=%s*)))" % (
            t, t, t, t, t, t)
        self.conn.search(self.cfg["base_dn"], f, attributes=ATTRS, size_limit=20)
        return [Entry(e["attributes"]) for e in self.conn.response or [] if e.get("type") == "searchResEntry"]

    def me(self):
        self.conn.search(self.cfg["base_dn"], "(sAMAccountName=%s)" % escape_filter_chars(self.user), attributes=ATTRS)
        for e in self.conn.response or []:
            if e.get("type") == "searchResEntry":
                ent = Entry(e["attributes"])
                ent.dn = e["dn"]
                return ent
        return None

    def change_password(self, old, new):
        me = self.me()
        if not me:
            return "Das Benutzerkonto wurde nicht gefunden."
        ok = self.conn.extend.microsoft.modify_password(me.dn, new, old)
        if ok:
            return ""
        res = self.conn.result or {}
        msg = res.get("message", "")
        if "0000052D" in msg:
            return "Das neue Kennwort entspricht nicht den Kennwortrichtlinien der Domäne."
        if "00000056" in msg:
            return "Das alte Kennwort ist falsch."
        return "Das Kennwort konnte nicht geändert werden. %s" % msg
