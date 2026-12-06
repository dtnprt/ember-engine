#!/usr/bin/env python3
"""Compare match_funcs output against ground-truth symbols of the target build.
usage: validate_match.py ref.sym truth.sym match.txt
Duplicate (static) names are compared by occurrence index."""
import sys
from collections import defaultdict

def load(path):
    d = defaultdict(list)
    for l in open(path):
        o, s, k, n = l.split()
        if k == 'T':
            d[n].append(int(o, 16))
    for v in d.values():
        v.sort()
    return d

ref, truth = load(sys.argv[1]), load(sys.argv[2])
occ = {(n, o): i for n, v in ref.items() for i, o in enumerate(v)}
ok = bad = unres = 0
by = defaultdict(lambda: [0, 0])
for l in open(sys.argv[3]):
    n, o, s, t, sc, p = l.split()
    if t == '-':
        unres += 1; continue
    tl = truth.get(n, [])
    i = occ[(n, int(o, 16))]
    if i >= len(tl):
        continue
    g = tl[i] == int(t, 16)
    by[p][0] += g; by[p][1] += 1
    ok += g; bad += not g
print(f"correct {ok}  wrong {bad}  unresolved {unres}  precision {ok/(ok+bad):.2%}")
for p in sorted(by):
    print(f"  pass {p}: {by[p][0]}/{by[p][1]}")
