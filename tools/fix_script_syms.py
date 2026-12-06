#!/usr/bin/env python3
"""Correct the target offsets of event-script / movement symbols in a symbol map.

Scripts are byte-aligned, so interpolated offsets are often a few bytes off. For each
script symbol the first commands are decoded from the reference ROM (pointer arguments
masked) and the pattern is searched near the mapped target offset.

usage: fix_script_syms.py ref.gba target.gba in.map out.map
"""
import re
import sys

ref = open(sys.argv[1], 'rb').read()
tgt = open(sys.argv[2], 'rb').read()
cmds = []
for line in open(__file__.rsplit('/', 2)[0] + '/src/scriptcmds.inc'):
    m = re.match(r'\{"([^"]*)","([^"]*)"\}', line.strip())
    if m:
        cmds.append((m.group(1), m.group(2)))


def script_pattern(off, maxlen=24):
    """bytes + mask (True = must match) for the first commands of a script"""
    pat, mask, p = [], [], off
    while len(pat) < maxlen and p < len(ref):
        op = ref[p]
        if op >= len(cmds):
            break
        sizes = cmds[op][1]
        if 'V' in sizes:
            pat.append(op); mask.append(True)
            break
        pat.append(op); mask.append(True); p += 1
        for s in sizes:
            n = int(s)
            for k in range(n):
                pat.append(ref[p + k]); mask.append(n != 4)      # 4-byte args are pointers: differ
            p += n
        if cmds[op][0] in ('end', 'return', 'goto', 'releaseall', 'release'):
            break
    return pat, mask


def movement_pattern(off, maxlen=16):
    pat = []
    p = off
    while len(pat) < maxlen and p < len(ref):
        pat.append(ref[p])
        if ref[p] == 0xFE:
            break
        p += 1
    return pat, [True] * len(pat)


def matches(at, pat, mask):
    if at < 0 or at + len(pat) > len(tgt):
        return False
    return all(not m or tgt[at + i] == b for i, (b, m) in enumerate(zip(pat, mask)))


out, fixed, unresolved, checked = [], 0, [], 0
for line in open(sys.argv[3]):
    parts = line.split()
    if len(parts) >= 5 and parts[1] == 'D':
        name = parts[0]
        is_mv = name.startswith('Movement_') or '_Movement_' in name
        is_sc = 'EventScript' in name or name.endswith('_MapScripts') is False and '_Script_' in name
        if is_mv or 'EventScript' in name:
            r, t = int(parts[2], 16), int(parts[3], 16)
            pat, mask = movement_pattern(r) if is_mv else script_pattern(r)
            checked += 1
            if len(pat) >= 2 and not matches(t, pat, mask):
                best = None
                for d in sorted(range(-96, 97), key=abs):
                    if matches(t + d, pat, mask):
                        best = t + d
                        break
                if best is not None:
                    parts[3] = '%07x' % best
                    line = ' '.join(parts) + '\n'
                    fixed += 1
                else:
                    unresolved.append(name)
    out.append(line)
open(sys.argv[4], 'w').writelines(out)
print('checked %d script/movement symbols, fixed %d, unresolved %d' % (checked, fixed, len(unresolved)))
for n in unresolved[:20]:
    print('  unresolved:', n)
