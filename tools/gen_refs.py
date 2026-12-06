#!/usr/bin/env python3
"""Write data/firered_us_rev0.refs from a clean FireRed (USA) Rev 0 ROM. The file holds offsets and checksums only,
no ROM bytes:
  chunk <crc32 of each 4 KiB block of the code area>   -> recognises ROM hacks built on this ROM
  ref <symbol> <offsets of code literals pointing at it> -> follows tables a hack moved elsewhere
Usage: gen_refs.py rom.gba data/firered_de_rev0.map > data/firered_us_rev0.refs"""
import sys, struct, zlib, hashlib
rom = open(sys.argv[1], 'rb').read()
assert hashlib.sha1(rom).hexdigest() == '41cb23d8dccc8ebd7c649cd8fbb58eeace6e2fdc', 'need FireRed (USA) Rev 0'
CODE = 0x1EA000
print('# ember-engine: FireRed (USA) Rev 0 code references (offsets/checksums only)')
print('chunk 4096 ' + ' '.join('%08x' % zlib.crc32(rom[i:i + 4096]) for i in range(0, CODE, 4096)))
idx = {}
for i, w in enumerate(struct.unpack('<%dI' % (CODE // 4), rom[:CODE])):
    idx.setdefault(w, []).append(i * 4)
seen = set()
for line in open(sys.argv[2]):
    t = line.split()
    if len(t) < 5 or t[0].startswith('#') or t[1] not in 'DL' or t[0] in seen: continue
    seen.add(t[0])
    refs = idx.get(0x8000000 + int(t[2], 16), [])
    if 0 < len(refs) <= 16: print('ref %s %s' % (t[0], ' '.join('%x' % r for r in refs)))
