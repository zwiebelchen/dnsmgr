"""systemd ExecStartPre: never start on a missing or incorrect shared mount."""
from pathlib import Path
import sys
sys.path.insert(0,str(Path(__file__).resolve().parent))
from smb_core import exact_mount, Error
try:
    if len(sys.argv)!=3:raise Error("Mount and UUID required.")
    exact_mount(sys.argv[1],sys.argv[2])
except (Error,OSError) as exc:
    print(str(exc),file=sys.stderr);sys.exit(1)
