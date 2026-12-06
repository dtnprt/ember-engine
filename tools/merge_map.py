#!/usr/bin/env python3
"""Merge function matches and data-pointer votes into one symbol map.
usage: merge_map.py match.txt data.txt out.map
Line format: <name> <kind T|D> <ref_off> <tgt_off> <confidence 0..1>
Confidence: functions = masked-halfword similarity; data = vote agreement ratio.
"""
import sys
from collections import defaultdict

match, data, out = sys.argv[1:4]
seen = defaultdict(int)
lines = []
for l in open(match):
    n, ro, sz, to, sc, p = l.split()
    if to != '-' and float(sc) >= 0.6:
        lines.append((int(ro, 16), f"{n} T {ro} {to} {float(sc):.2f}"))
for l in open(data):
    r, t, v, tot, names = l.split()
    if names == '-':
        continue
    conf = int(v) / int(tot)
    for n in names.split(','):
        lines.append((int(r, 16), f"{n} D {r} {t} {conf:.2f}"))
lines.sort()
with open(out, 'w') as f:
    f.write("# name kind ref_off tgt_off confidence  (ref = FireRed USA Rev 0)\n")
    for _, s in lines:
        f.write(s + "\n")
print(len(lines), "entries")
