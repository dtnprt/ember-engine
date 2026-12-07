#!/usr/bin/env python3
"""Symbol map for a ROM that pret builds byte-identically (FireRed Rev 1, LeafGreen Rev 0/1):
pair every symbol of its .sym (tools/extract_syms.py) with FireRed (USA) Rev 0 by name. Same-named static
symbols are paired in order. Output lines like build_map.sh: <name> <kind> <us_rev0_off> <target_off> 1.00
usage: sym_to_map.py firered_us_rev0.sym target.sym out.map"""
import sys
from collections import defaultdict

def load(p):
    out = []
    for l in open(p):
        off, _size, kind, name = l.split()
        out.append((name, kind, int(off, 16)))
    return out

ref = defaultdict(list)
for name, _k, off in load(sys.argv[1]):
    ref[name].append(off)
seen = defaultdict(int)
with open(sys.argv[3], 'w') as f:
    f.write('# name kind firered_us_rev0 target confidence (exact: from a matching pret build)\n')
    for name, kind, off in load(sys.argv[2]):
        k = seen[name]; seen[name] += 1
        r = ref[name][k] if k < len(ref[name]) else 0
        f.write('%s %s %07x %07x 1.00\n' % (name, kind, r, off))
