"""Privileged local worker. Only fixed deployment actions; input is JSON stdin."""
import json
import os
from pathlib import Path
import sys

# -I ignores PYTHONPATH and script directory; this path belongs to the installed package.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import deploycore as core


def main():
    if os.geteuid() != 0:
        raise core.DeployError("Dafür sind Root-Rechte nötig.")
    os.umask(0o077)
    req = json.load(sys.stdin)
    # "keycloak/status": so rufen ihn die FOX-Programme auf (deploy.h)
    role, action = req["action"].split("/", 1) if "/" in req["action"] else (req.get("role"), req["action"])
    if role not in ("freeipa", "keycloak", "privacyidea"):
        raise core.DeployError("Unbekannte Rolle.")
    if action == "engine":
        return core.engine_status(role)
    if action == "install-engine":
        return core.install_engine(role, req["data"]["packages"])
    if action == "start-engine":
        return core.start_engine(role)
    if role == "freeipa":
        if action == "create":
            return core.create_ipa(req["data"])
        if action == "status":
            return core.ipa_status()
        return core.ipa_action(action)
    if role == "privacyidea":
        if action == "create":
            return core.create_privacyidea(req["data"])
        if action == "status":
            return core.privacyidea_status()
        return core.privacyidea_action(action)
    if action == "create":
        return core.create_keycloak(req["data"])
    if action == "status":
        return core.keycloak_status()
    return core.keycloak_action(action)


if __name__ == "__main__":
    try:
        print(json.dumps({"ok": True, "result": main()}, ensure_ascii=False))
    except (core.DeployError, OSError, KeyError, TypeError, ValueError) as exc:
        # Do not echo arbitrary JSON or exception arguments that might hold secrets.
        error = str(exc) if isinstance(exc, core.DeployError) else "Der Vorgang ist fehlgeschlagen. Prüfen Sie den Status."
        print(json.dumps({"ok": False, "error": error}, ensure_ascii=False))
        sys.exit(1)
