#!/usr/bin/env python3
"""Map ROM data addresses between builds using literal pools of matched functions.

For every matched function pair, each `ldr rN, [pc, #imm]` is followed in both
ROMs; if both pool words are ROM pointers (0x08xxxxxx) they form a vote
ref_ptr -> tgt_ptr. Output: ref_off tgt_off votes agreeing name(s)
usage: match_data.py ref.gba tgt.gba ref.sym match.txt out.txt
"""
import struct
import sys
from collections import Counter, defaultdict

def main(ref_rom, tgt_rom, symfile, matchfile, out):
    ref = open(ref_rom, 'rb').read()
    tgt = open(tgt_rom, 'rb').read()
    votes = defaultdict(Counter)
    for l in open(matchfile):
        name, roff, size, toff, score, p = l.split()
        if toff == '-' or float(score) < 0.6:   # the ldr itself must match as well
            continue
        roff, size, toff = int(roff, 16), int(size), int(toff, 16)
        for i in range(0, size - 1, 2):
            hw = struct.unpack_from('<H', ref, roff + i)[0]
            if (hw & 0xF800) != 0x4800:
                continue
            imm = hw & 0xFF
            if struct.unpack_from('<H', tgt, toff + i)[0] != hw:
                continue  # instruction differs; skip
            pool = ((i + 4) & ~3) + imm * 4
            if pool + 4 > size + 64:
                continue
            rw = struct.unpack_from('<I', ref, roff + pool)[0] if roff + pool + 4 <= len(ref) else 0
            tw = struct.unpack_from('<I', tgt, toff + pool)[0] if toff + pool + 4 <= len(tgt) else 0
            if (rw >> 24) == 8 and (tw >> 24) == 8:
                votes[rw & 0xFFFFFF][tw & 0xFFFFFF] += 1
    names = defaultdict(list)
    for l in open(symfile):
        o, s, k, n = l.split()
        names[int(o, 16)].append(n)
    n_ok = 0
    with open(out, 'w') as f:
        for r in sorted(votes):
            c = votes[r]
            t, v = c.most_common(1)[0]
            total = sum(c.values())
            if (r in names and r & 1) or not r & 1:   # a data label (event script, text): the target may be odd
                rr, tt = r, t
            else:                             # bit 0 marks a Thumb function pointer
                rr, tt = r & ~1, t & ~1
            f.write(f"{rr:07x} {tt:07x} {v} {total} {','.join(names.get(rr, [])) or '-'}\n")
            n_ok += 1
    print(f"distinct ROM pointers seen: {n_ok}")

main(*sys.argv[1:6])
