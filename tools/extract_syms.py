#!/usr/bin/env python3
"""Turn `arm-none-eabi-readelf -sW pokefirered.elf` output into a compact symbol list.

Output lines: <rom_offset_hex> <size_dec> <kind> <name>
kind: T = Thumb function, A = ARM function, D = data object, L = size-less label.
Symbols located in ROM (0x08000000..0x09FFFFFF) are kept.
"""
import sys

def main(readelf_path, out_path):
    syms = {}
    for line in open(readelf_path):
        p = line.split()
        if len(p) != 8 or not p[0].endswith(':'):
            continue
        _, val, size, typ, _bind, _vis, _ndx, name = p
        if typ not in ('FUNC', 'OBJECT', 'NOTYPE'):
            continue
        addr = int(val, 16)
        size = int(size, 0)
        base = addr & ~1 if typ == 'FUNC' else addr   # bit 0 marks Thumb code; labels and data keep their address
        if not (0x08000000 <= base < 0x0A000000):
            continue
        if typ == 'NOTYPE':
            # size-less data labels (e.g. gMapGroups); skip auto labels and local asm labels
            if name.startswith('_0') or name.startswith('.') or name.startswith('sub_') or name.startswith('gUnknown_'):
                continue
            syms[(base - 0x08000000, name)] = (0, 'L')
            continue
        if size == 0:
            continue
        if typ == 'FUNC':
            kind = 'T' if addr & 1 else 'A'
        else:
            kind = 'D'
        syms[(base - 0x08000000, name)] = (size, kind)
    out = sorted((o, s, k, n) for (o, n), (s, k) in syms.items())
    with open(out_path, 'w') as f:
        for off, size, kind, name in out:
            f.write(f"{off:07x} {size} {kind} {name}\n")
    cnt = {}
    for s in out:
        cnt[s[2]] = cnt.get(s[2], 0) + 1
    print(len(out), cnt)

main(sys.argv[1], sys.argv[2])
