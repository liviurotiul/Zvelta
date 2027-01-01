#!/usr/bin/env python3
"""Loads every installed plugin the way a host does: python3 test_load.py ~/.vst3/Zvelta ~/.vst/Zvelta"""
import ctypes
import os
import sys
from pathlib import Path

files = sorted(f for folder in sys.argv[1:] for f in Path(folder).rglob("*.so"))
for f in files:
    lib = ctypes.CDLL(str(f), mode=os.RTLD_NOW | os.RTLD_LOCAL)
    if ".vst3" in str(f.parent):
        lib.ModuleEntry.argtypes = [ctypes.c_void_p]
        lib.GetPluginFactory.restype = ctypes.c_void_p
        ok = lib.ModuleEntry(lib._handle) and lib.GetPluginFactory() and lib.ModuleExit()
    else:
        ok = lib.VSTPluginMain
    if not ok:
        sys.exit(f"{f}: loaded, but its entry point failed")
print(f"{len(files)} plugin files load")
sys.exit(not files)
