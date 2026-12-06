#!/usr/bin/env python3
"""Locate pointer tables in the target ROM by the content of what they point to.
For each table (name, size in entries) in the reference ROM, find each target blob (first 20 bytes)
in the target ROM; then search the target ROM for the resulting pointer sequence.
usage: find_ptr_tables.py ref.gba tgt.gba ref.sym map_in map_out"""
import struct, sys
ref = open(sys.argv[1], 'rb').read(); tgt = open(sys.argv[2], 'rb').read()
sym = {}
for l in open(sys.argv[3]):
    o, s, k, n = l.split(); sym.setdefault(n, (int(o, 16), int(s)))
TABLES = {'gStdScripts': ('gStdScriptsEnd', 'gStdScripts')}
lines = open(sys.argv[4]).read().splitlines()
have = {l.split()[0] for l in lines if not l.startswith('#')}
out = []
for name, (end_name, _) in TABLES.items():
    if name in have or name not in sym or end_name not in sym: continue
    start = sym[name][0]; n = (sym[end_name][0] - start) // 4
    ptrs = [struct.unpack_from('<I', ref, start + 4 * i)[0] for i in range(n)]
    found = []
    for p in ptrs:
        a = p & 0xFFFFFF
        j = tgt.find(ref[a:a + 24]) if (p >> 24) == 8 else -1
        found.append(0x08000000 + j if j >= 0 and tgt.count(ref[a:a + 24]) == 1 else None)
    # search: any run of two consecutive known entries pins the table
    pos = None
    for i in range(n - 1):
        if found[i] and found[i + 1]:
            pat = struct.pack('<II', found[i], found[i + 1])
            j = tgt.find(pat)
            if j >= 0 and tgt.count(pat) == 1:
                pos = j - 4 * i; break
    if pos is not None:
        out.append(f"{name} D {start:07x} {pos:07x} 0.90")
        if end_name not in have: out.append(f"{end_name} D {sym[end_name][0]:07x} {pos + 4 * n:07x} 0.90")
        print(name, "found at", hex(pos), "entries", n)
    else:
        print(name, "NOT found")
with open(sys.argv[5], 'w') as f:
    f.write("\n".join(lines + out) + "\n")
