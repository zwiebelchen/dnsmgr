"""Compatibility for old installed callers; no separate console."""
import os
os.execv("/usr/bin/python3",["python3","-I","/usr/lib/ice2k/haops/smb_worker.py"])
