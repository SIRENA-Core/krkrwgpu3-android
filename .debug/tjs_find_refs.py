#!/usr/bin/env python3
"""Find all code+vdata references to a string in TJS2100 bytecode."""
import sys, importlib.util, struct

path = sys.argv[1]
target = sys.argv[2]
spec = importlib.util.spec_from_file_location("d", "/tmp/tjs_disasm.py")
d = importlib.util.module_from_spec(spec)
sys.argv = ['x', path]
spec.loader.exec_module(d)

StringArray, objs = d.main(path)

idxs = [i for i, s in enumerate(StringArray) if s == target]
print('string %r -> indexes %s (table size %d)' % (target, idxs, len(StringArray)))
if not idxs:
    sys.exit(0)

for oi, o in enumerate(objs):
    # vdata references
    hits = []
    for vi, (t, ix) in enumerate(o['vdata']):
        if t == 3 and ix in idxs:
            hits.append(('vdata', vi))
    if not hits:
        continue
    print('==== obj#%d %s (ct=%d parent=%d) references:' % (oi, o['name'], o['ct'], o['parent']), hits)
    try:
        d.disasm(o, StringArray)
    except Exception as e:
        print('  <disasm error: %s>' % e)
    print()
