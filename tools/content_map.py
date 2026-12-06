#!/usr/bin/env python3
"""Map still-unmapped data symbols by content: if a symbol's bytes (>= 32 bytes) occur exactly once in the
target ROM (and the symbol's own bytes occur exactly once in the reference ROM), assign that offset
(confidence 0.95). Works for graphics, palettes, tables without pointers.
usage: content_map.py ref.gba tgt.gba ref.sym in.map out.map"""
import sys
ref = open(sys.argv[1], 'rb').read(); tgt = open(sys.argv[2], 'rb').read()
lines = open(sys.argv[4]).read().splitlines()
have = {l.split()[0] for l in lines if l and not l.startswith('#')}
new = []; tried = 0
for l in open(sys.argv[3]):
    off, size, kind, name = l.split(); off = int(off, 16); size = int(size)
    if kind != 'D' or size < 32 or size % 4 or off % 4 or name in have: continue
    blob = ref[off:off + size]
    if len(set(blob)) < 3: continue          # all-zero / all-FF filler is ambiguous
    tried += 1
    needle = blob[:min(size, 64)]
    j = tgt.find(needle)
    if j < 0 or tgt.find(needle, j + 1) >= 0: continue
    if j % 4 or tgt[j:j + size] != blob: continue
    if ref.count(needle) != 1: continue
    new.append(f"{name} D {off:07x} {j:07x} 0.95")
open(sys.argv[5], 'w').write("\n".join(lines + new) + "\n")
print(f"content-matched {len(new)} of {tried} candidate data symbols")
