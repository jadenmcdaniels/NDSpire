#!/usr/bin/env python3
"""Where a build's symbols moved against a base build (perf/snd-hle2: the key-off placement check).

    python3 tools/speed/symdiff.py BASE.elf NEW.elf [NM]

Prints, from `nm -n -S` of both ELFs:
  shifts        the first symbol of each run of equal address deltas (NEW - BASE) in BASE's address order: a run
                at +0 is code or data that kept its base address; a multiple of 4096 keeps its cache sets
  size changes  symbols present in both whose size differs, and the total
  new symbols   symbols only in NEW, marked "(cold)" inside nds_cold_begin..nds_cold_end (the cold tail,
                src/core/sram/cold_tail_*.ld)
NM defaults to arm-none-eabi-nm (the Ndless toolchain on PATH).
"""
import subprocess
import sys


def load(nm, elf):
    out = subprocess.run([nm, '-n', '-S', elf], capture_output=True, text=True, check=True).stdout
    d = {}
    for line in out.splitlines():
        p = line.split()
        if len(p) == 4:
            a, sz, t, n = p
        elif len(p) == 3:
            a, t, n = p
            sz = '0'
        else:
            continue
        d.setdefault(n, (int(a, 16), int(sz, 16), t))
    return d


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    nm = sys.argv[3] if len(sys.argv) > 3 else 'arm-none-eabi-nm'
    b = load(nm, sys.argv[1])
    n = load(nm, sys.argv[2])
    print('== shifts (first symbol of each new delta)')
    prev = None
    for k, v in sorted(b.items(), key=lambda x: x[1][0]):
        if k not in n:
            print('gone', k)
            continue
        d = n[k][0] - v[0]
        if d != prev:
            print('%08x %+6d %s %s' % (v[0], d, v[2], k))
            prev = d
    print('== size changes')
    tot = 0
    for k, v in sorted(b.items(), key=lambda x: x[1][0]):
        if k in n and n[k][1] != v[1]:
            print('%08x %s %d -> %d (%+d) %s' % (v[0], v[2], v[1], n[k][1], n[k][1] - v[1], k))
            tot += n[k][1] - v[1]
    print('total', tot)
    print('== new symbols')
    cb = n.get('nds_cold_begin', (0,))[0]
    ce = n.get('nds_cold_end', (0,))[0]
    for k in sorted((k for k in n if k not in b), key=lambda k: n[k][0]):
        a, sz, t = n[k]
        print('new %08x %s %6d %s%s' % (a, t, sz, k, '  (cold)' if cb <= a < ce else ''))


if __name__ == '__main__':
    main()
