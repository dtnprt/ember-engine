#!/usr/bin/env python3
"""Match Thumb functions of a reference ROM (with symbols) in a target ROM.

Pass 1: anchor on the first K masked halfwords (BL displacements masked), accept
        unique best candidates.
Pass 2: drop matches that break ordering (longest increasing subsequence), then
        resolve ambiguous/missing functions using the position window given by
        their resolved neighbours (code order is preserved between builds).
Writes: name ref_off size target_off score pass
"""
import bisect
import sys
import warnings
import numpy as np

warnings.filterwarnings('ignore', category=RuntimeWarning)  # uint64 wraparound is intended
K = 8
MULT = np.uint64(1000003)

def load_hw(path):
    return np.frombuffer(open(path, 'rb').read(), dtype='<u2').copy()

def mask_hw(h):
    m = h.copy()
    m[(h & 0xF800) == 0xF000] = 0xF000   # BL, high half
    m[(h & 0xF800) == 0xF800] = 0xF800   # BL, low half
    return m

def window_hash(m, k):
    n = len(m) - k + 1
    h = np.zeros(n, dtype=np.uint64)
    for i in range(k):
        h = h * MULT + m[i:i + n].astype(np.uint64)
    return h

def lis_indices(vals):
    tails, tidx, prev = [], [], [-1] * len(vals)
    for i, v in enumerate(vals):
        p = bisect.bisect_left(tails, v)
        if p == len(tails):
            tails.append(v); tidx.append(i)
        else:
            tails[p] = v; tidx[p] = i
        prev[i] = tidx[p - 1] if p > 0 else -1
    keep, k = set(), tidx[-1] if tidx else -1
    while k != -1:
        keep.add(k); k = prev[k]
    return keep

def drop_inconsistent(funcs, res):
    """Reject matches whose offset delta differs from both neighbours when those agree."""
    idx = [i for i, r in enumerate(res) if r]
    dropped = 0
    delta = {i: res[i][0] - funcs[i][0] for i in idx}
    for k in range(1, len(idx) - 1):
        a, b, c = idx[k - 1], idx[k], idx[k + 1]
        if delta[a] == delta[c] and delta[b] != delta[a]:
            res[b] = None
            dropped += 1
    return dropped

def score(ref, tgt, roff, toff, n):
    t = tgt[toff // 2: toff // 2 + n]
    if len(t) < n:
        return 0.0
    return float((t == ref[roff // 2: roff // 2 + n]).mean())

def match(ref_rom, tgt_rom, symfile, min_size=2 * K):
    ref = mask_hw(load_hw(ref_rom))
    tgt = mask_hw(load_hw(tgt_rom))
    th = window_hash(tgt, K)
    order = np.argsort(th, kind='stable')
    ths = th[order]

    funcs = []
    for line in open(symfile):
        off, size, kind, name = line.split()
        if kind == 'T' and int(size) >= min_size:
            funcs.append((int(off, 16), int(size), name))
    funcs.sort()

    cand = []
    for off, size, name in funcs:
        hv = np.uint64(0)
        for x in ref[off // 2: off // 2 + K]:
            hv = hv * MULT + np.uint64(x)
        lo, hi = np.searchsorted(ths, hv, 'left'), np.searchsorted(ths, hv, 'right')
        n = size // 2
        sc = sorted(((score(ref, tgt, off, int(c) * 2, n), int(c) * 2) for c in order[lo:hi]), reverse=True)
        cand.append(sc)

    # pass 1
    res = [None] * len(funcs)
    for i, sc in enumerate(cand):
        if sc and (len(sc) == 1 or sc[0][0] > sc[1][0]):
            res[i] = (sc[0][1], sc[0][0], 1)
    # order filter
    idx = [i for i, r in enumerate(res) if r]
    keep = lis_indices([res[i][0] for i in idx])
    for j, i in enumerate(idx):
        if j not in keep:
            res[i] = None

    drop_inconsistent(funcs, res)

    # pass 2: windowed resolution, repeated until stable
    for rnd in range(6):
        changed = False
        if rnd:
            changed = drop_inconsistent(funcs, res) > 0
        for i, (off, size, name) in enumerate(funcs):
            if res[i]:
                continue
            lo_t = next((res[j][0] + funcs[j][1] for j in range(i - 1, -1, -1) if res[j]), 0)
            hi_t = next((res[j][0] for j in range(i + 1, len(funcs)) if res[j]), len(tgt) * 2)
            win = [(s, t) for s, t in cand[i] if lo_t <= t and t + size <= hi_t]
            if win and (len(win) == 1 or win[0][0] > win[1][0]):
                res[i] = (win[0][1], win[0][0], 2); changed = True
                continue
            if not win:
                # no anchor hit: probe the neighbour-implied position (same delta)
                pj = next((j for j in range(i - 1, -1, -1) if res[j]), None)
                if pj is not None:
                    d = res[pj][0] - funcs[pj][0]
                    t = off + d
                    if lo_t <= t and t + size <= hi_t:
                        s = score(ref, tgt, off, t, size // 2)
                        if s >= 0.6:
                            res[i] = (t, s, 3); changed = True
        if not changed:
            break
    return funcs, res

def main(ref_rom, tgt_rom, symfile, out):
    funcs, res = match(ref_rom, tgt_rom, symfile)
    n = len(funcs)
    by = {1: 0, 2: 0, 3: 0}
    with open(out, 'w') as f:
        for (off, size, name), r in zip(funcs, res):
            if r:
                by[r[2]] += 1
            f.write(f"{name} {off:07x} {size} {'-' if not r else format(r[0], '07x')} "
                    f"{0 if not r else r[1]:.3f} {0 if not r else r[2]}\n")
    got = sum(by.values())
    print(f"functions >= {2*K} bytes: {n}; resolved {got} ({got/n:.1%}); by pass {by}")

if __name__ == '__main__':
    main(*sys.argv[1:5])
