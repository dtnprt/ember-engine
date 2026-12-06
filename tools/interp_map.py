#!/usr/bin/env python3
"""Fill unmapped symbols by interpolation: a symbol lying between two mapped symbols that share the
same offset delta gets that delta (confidence 0.70).
usage: interp_map.py ref.sym in.map out.map"""
import sys, bisect
ref_sym, in_map, out_map = sys.argv[1:4]
mapped = {}      # (name) -> (kind, ref, tgt, conf)
rows = []
for l in open(in_map):
    if l.startswith('#'): continue
    n, k, r, t, c = l.split()
    mapped[n] = (k, int(r, 16), int(t, 16), float(c))
    rows.append((int(r, 16), int(t, 16), float(c)))
anchors = sorted((r, t - r) for r, t, c in rows if c >= 0.9)
keys = [a[0] for a in anchors]
added = []
for l in open(ref_sym):
    off, size, kind, name = l.split(); off = int(off, 16)
    if name in mapped: continue
    i = bisect.bisect_left(keys, off)
    if i == 0 or i >= len(keys): continue
    if anchors[i - 1][1] == anchors[i][1]:
        d = anchors[i - 1][1]
        added.append((name, 'T' if kind in 'TA' else 'D', off, off + d, 0.70))
with open(out_map, 'w') as f:
    f.write("# name kind ref_off tgt_off confidence  (ref = FireRed USA Rev 0)\n")
    allrows = [(r, f"{n} {k} {r:07x} {t:07x} {c:.2f}") for n, (k, r, t, c) in mapped.items()]
    allrows += [(o, f"{n} {k} {o:07x} {t:07x} {c:.2f}") for n, k, o, t, c in added]
    for _, s in sorted(allrows): f.write(s + "\n")
print(len(mapped), "mapped +", len(added), "interpolated")
