#!/usr/bin/env python3
"""One short-lived RPC process per request. Uses the caller's Kerberos cache."""
import contextlib
import json
import os
import sys
from core import Manager, IPAError, need

def run(req):
    need(os.geteuid()!=0,"Run ipamgr as your ordinary desktop user with an IPA Kerberos ticket, not root.")
    need(os.path.isfile("/etc/ipa/default.conf"),"No enrolled IPA configuration (/etc/ipa/default.conf).")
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

def main():
    try:
        raw=sys.stdin.buffer.read(16385)
        need(len(raw)<=16384,"Request too large.")
        request=json.loads(raw)
        # Native IPA plugins may write diagnostic output; never forward raw RPC
        # objects, token secrets, credentials or tracebacks to the desktop.
        with open(os.devnull,"w") as sink, contextlib.redirect_stdout(sink), contextlib.redirect_stderr(sink):
            result=run(request)
        print(json.dumps({"ok":True,"data":result},ensure_ascii=False))
    except IPAError as error:
        print(json.dumps({"ok":False,"error":str(error)},ensure_ascii=False))
    except Exception as error:
        print(json.dumps({"ok":False,"error":"IPA RPC failed ("+type(error).__name__+"). Check ticket, configured CA, permissions and server. If this was a write, refresh before retrying."}))

if __name__=="__main__":
    main()
