"""Compatibility for existing systemd ExecStartPre drop-ins."""
import os,sys
os.execv("/usr/bin/python3",["python3","-I","/usr/lib/ice2k/haops/smb_guard.py",*sys.argv[1:]])
