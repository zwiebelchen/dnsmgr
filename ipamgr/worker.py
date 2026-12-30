#!/usr/bin/env python3
"""Ein kurzer Prozess je Anfrage; verwendet das Kerberos-Ticket des Benutzers."""
import contextlib
import json
import os
import re
import subprocess
import sys
from core import Manager, IPAError, need

def run(req):
    need(os.geteuid()!=0,"Starten Sie das Programm als normaler Benutzer, nicht als root.")
    need(os.path.isfile("/etc/ipa/default.conf"),"Dieser Computer gehört zu keiner FreeIPA-Domäne (ipa-client-install).")
    from ipalib import api
    import gssapi
    api.bootstrap(context="cli",in_server=False)
    api.finalize()
    principal=str(gssapi.Credentials(usage="initiate").name)
    api.Backend.rpcclient.connect()
    try:
        # The FreeIPA client performs TLS verification with its configured CA.
        # Pin the configured API identity for every write, not a user-entered URL.
        manager=Manager(lambda c,*a,**kw:api.Command[c](*a,**kw),
                        api.env.realm,api.env.server,api.env.domain,principal)
        return manager.execute(req)
    finally:
        api.Backend.rpcclient.disconnect()

def explain(error):
    kind=type(error).__name__
    known={"ACIError":"Ihr Konto hat dafür keine Berechtigung.","NotFound":"Den Eintrag gibt es nicht.","DuplicateEntry":"Den Eintrag gibt es schon.","NetworkError":"Der FreeIPA-Server ist nicht erreichbar.",
           "ModuleNotFoundError":"Die FreeIPA-Bibliotheken fehlen (python3-ipalib, python3-ipaclient, python3-gssapi)."}
    if kind in known:
        return known[kind]
    if kind in ("CCacheError","GSSError","MissingCredentialsError","ExpiredCredentialsError","TicketExpired","KerberosError"):
        return "Es gibt kein gültiges Kerberos-Ticket. Melden Sie sich an."
    return "Die Anfrage ist fehlgeschlagen ("+kind+"). War es eine Änderung, aktualisieren Sie die Ansicht, bevor Sie sie wiederholen."

def login(data):
    """Kerberos-Ticket für den angemeldeten Benutzer holen; das Kennwort geht nur über die Eingabe."""
    user=data.get("user","")
    need(isinstance(user,str) and re.fullmatch(r"[A-Za-z0-9_][A-Za-z0-9_.-]{0,63}",user),"Der Benutzername ist ungültig.")
    need(os.path.isfile("/etc/ipa/default.conf"),"Dieser Computer gehört zu keiner FreeIPA-Domäne (ipa-client-install).")
    realm=""
    with open("/etc/ipa/default.conf") as f:
        for line in f:
            k,_,v=line.partition("=")
            if k.strip()=="realm": realm=v.strip()
    need(re.fullmatch(r"[A-Z0-9.-]+",realm),"Die FreeIPA-Domäne dieses Computers ist nicht erkennbar.")
    try:
        p=subprocess.run(["/usr/bin/kinit",user+"@"+realm],input=data.get("password","")+"\n",text=True,capture_output=True,timeout=30,env={**os.environ,"LC_ALL":"C"})
    except (OSError,subprocess.TimeoutExpired):
        raise IPAError("Die Anmeldung war nicht möglich. Ist krb5-user installiert und der Server erreichbar?") from None
    need(p.returncode==0,"Die Anmeldung wurde abgelehnt. Prüfen Sie Benutzername und Kennwort. Ein abgelaufenes Kennwort ändern Sie in der Webverwaltung.")
    return run({"op":"connect"})

def setup(data):
    from setupcore import plan, SetupError
    try:
        p=plan(**data)
    except SetupError as error:
        raise IPAError(str(error)) from None
    return {"host":p.host,"login":p.login,"script":p.script,"changes":p.changes,"ssh":p.ssh_args()}

def main():
    try:
        raw=sys.stdin.buffer.read(16385)
        need(len(raw)<=16384,"Die Anfrage ist zu groß.")
        request=json.loads(raw)
        need(isinstance(request,dict),"Die Anfrage ist ungültig.")
        if "action" in request:
            # Form der FOX-Programme (common/mmc3/worker.h)
            request={**(request.get("data") or {}),"op":request["action"]}
        # Native IPA plugins may write diagnostic output; never forward raw RPC
        # objects, token secrets, credentials or tracebacks to the desktop.
        with open(os.devnull,"w") as sink, contextlib.redirect_stdout(sink), contextlib.redirect_stderr(sink):
            op=request.get("op")
            result=setup({k:v for k,v in request.items() if k!="op"}) if op=="plan" else login(request) if op=="login" else run(request)
        print(json.dumps({"ok":True,"data":result},ensure_ascii=False))
    except IPAError as error:
        print(json.dumps({"ok":False,"error":str(error)},ensure_ascii=False))
    except Exception as error:
        print(json.dumps({"ok":False,"error":explain(error)},ensure_ascii=False))

if __name__=="__main__":
    main()
