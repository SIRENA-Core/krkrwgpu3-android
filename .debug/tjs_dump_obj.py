#!/usr/bin/env python3
"""Dump specific object indexes from a TJS2100 bytecode file (clean output)."""
import sys, importlib.util, io, contextlib

path = sys.argv[1]
idxs = [int(x) for x in sys.argv[2].split(',')]

spec = importlib.util.spec_from_file_location("d", "/tmp/tjs_disasm.py")
d = importlib.util.module_from_spec(spec)
with contextlib.redirect_stdout(io.StringIO()):
    sys.argv = ['x', path]
    spec.loader.exec_module(d)  # runs main2 (silenced); module caches nothing

# re-parse cleanly (main2 already parsed; call main directly)
import struct
with contextlib.redirect_stdout(io.StringIO()):
    StringArray, objs = d.main(path)

for idx in idxs:
    o = objs[idx]
    print('==== obj#%d %s (ct=%d parent=%d)' % (idx, o['name'], o['ct'], o['parent']))
    d.disasm(o, StringArray)
    print()
