#!/usr/bin/env python3
"""Dump all contexts of a TJS2100 bytecode file, with grep filter."""
import sys, importlib.util

path = sys.argv[1]
filt = sys.argv[2] if len(sys.argv) > 2 else None

spec = importlib.util.spec_from_file_location("d", "/tmp/tjs_disasm.py")
d = importlib.util.module_from_spec(spec)
sys.argv = ['x', path]
spec.loader.exec_module(d)

StringArray, objs = d.main(path)

def ctx_has(o, s):
    for t, ix in o['vdata']:
        if t == 3 and 0 <= ix < len(StringArray) and s in StringArray[ix]:
            return True
    return False

for idx, o in enumerate(objs):
    if filt and not ctx_has(o, filt):
        continue
    print('==== obj#%d %s (ct=%d parent=%d) vdata=%d code=%d' % (
        idx, o['name'], o['ct'], o['parent'], len(o['vdata']), len(o['code'])))
    try:
        d.disasm(o, StringArray)
    except Exception as e:
        print('  <disasm error: %s>' % e)
    print()
