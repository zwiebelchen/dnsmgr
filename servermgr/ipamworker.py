"""Privileged read-only helper for installed Server Manager IPAM."""
import json
import os
from pathlib import Path
import sys

sys.path.insert(0,str(Path(__file__).resolve().parent))
import ipamcore as core

if __name__=="__main__":
    if os.geteuid()!=0 or len(sys.argv)!=1:
        sys.exit("IPAM snapshot requires authorization; no arguments accepted.")
    os.umask(0o077)
    try:
        # Only sanitized inventory is returned, never full config or credentials.
        output=json.dumps(core.kea_snapshot(),ensure_ascii=False)
        if len(output.encode())>core.MAX_REPLY:
            raise core.Error("Snapshot exceeds size limit.")
        print(output)
    except (OSError,ValueError,TypeError,KeyError):
        sys.exit("IPAM snapshot failed; no raw configuration returned.")
