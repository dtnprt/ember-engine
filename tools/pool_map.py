#!/usr/bin/env python3
"""Map still-unmapped data symbols through the literal pools of every mapped function (interpolated ones too):
a pool word of a reference function that points at the symbol, read at the same place in the target function,
gives the target address when the instruction loading it is identical (confidence 0.90 if all votes agree).
usage: pool_map.py ref.gba tgt.gba ref.sym in.map out.map"""
import struct, sys
from collections import Counter, defaultdict
ref = open(sys.argv[1], 'rb').read(); tgt = open(sys.argv[2], 'rb').read()
lines = open(sys.argv[4]).read().splitlines()
have = set(); funcs = []
for l in lines:
    if not l or l.startswith('#'): continue
    n, k, r, t, c = l.split(); have.add(n)
    if k == 'T': funcs.append((int(r, 16), int(t, 16)))
size = {}; want = {}
for l in open(sys.argv[3]):
    off, sz, kind, name = l.split(); off = int(off, 16)
    if kind == 'T' or kind == 'A': size[off] = int(sz)
    elif name not in have and not name.startswith('$'): want.setdefault(off, []).append(name)
votes = defaultdict(Counter)
for r, t in funcs:
    n = size.get(r, 0)
    for i in range(0, n - 1, 2):
        hw = struct.unpack_from('<H', ref, r + i)[0]
        if hw & 0xF800 != 0x4800 or t + i + 2 > len(tgt) or struct.unpack_from('<H', tgt, t + i)[0] != hw: continue
        pool = ((i + 4) & ~3) + (hw & 0xFF) * 4
        if r + pool + 4 > len(ref) or t + pool + 4 > len(tgt): continue
        rw = struct.unpack_from('<I', ref, r + pool)[0]; tw = struct.unpack_from('<I', tgt, t + pool)[0]
        if rw >> 24 == 8 and tw >> 24 == 8 and (rw & 0xFFFFFF) in want: votes[rw & 0xFFFFFF][tw & 0xFFFFFF] += 1
new = []
for r, c in votes.items():
    tt, v = c.most_common(1)[0]
    if v != sum(c.values()): continue
    for name in want[r]: new.append(f"{name} D {r:07x} {tt:07x} 0.90")
open(sys.argv[5], 'w').write("\n".join(lines + new) + "\n")
print(f"pool-matched {len(new)} data symbols")
