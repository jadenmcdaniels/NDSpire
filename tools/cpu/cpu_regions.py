#!/usr/bin/env python3
"""Executed instructions, cycles and misses a frame by address range, per frame class (dec05, lane cpuprof).

    python3 tools/cpu/cpu_regions.py RUN NAME=LO-HI [NAME=LO-HI ...]      (hex; HI exclusive)
e.g. the ARM9 arena's stubs, its part inside the on-chip SRAM, the rest of it, and the ARM7's arena:
    python3 tools/cpu/cpu_regions.py build/speed-arm/runs/tw-fast stubs9=9385000-9386de0 zone9=9386de0-9398000 \\
        beyond9=9398000-9585000 arena7=92f3000-9373000
The ARM9 arena starts at the stubs' copy (the second address of stub symbols in RUN/symbols.txt); the ctx header's
"st" values and jit.map give the rest. Everything outside the ranges is "rest".
"""
import sys
sys.path.insert(0, __file__.rsplit('/', 1)[0])
import cpu_pcs


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    run = sys.argv[1]
    rng = []
    for a in sys.argv[2:]:
        n, r = a.split('=')
        lo, hi = r.split('-')
        rng.append((n, int(lo, 16), int(hi, 16)))
    for cls in ('heavy', 'light'):
        pcs, nfr = cpu_pcs.read_class(run, cls)
        tot = {n: [0, 0, 0, 0, 0] for n, _, _ in rng}
        tot['rest'] = [0, 0, 0, 0, 0]
        for pc, v in pcs.items():
            name = 'rest'
            for n, lo, hi in rng:
                if lo <= pc < hi:
                    name = n
                    break
            t = tot[name]
            for j in range(4):
                t[j] += v[j]
            t[4] += 1
        print('== %s frame (%d frames), a frame' % ({'heavy': 'drawing', 'light': 'idle'}[cls], nfr))
        print('%-10s %10s %11s %8s %8s %8s %8s %9s' % ('region', 'insns', 'cycles', 'ms', 'cyc/in', 'imiss', 'dmiss', 'pcs'))
        for n, t in tot.items():
            if t[0]:
                print('%-10s %10.0f %11.0f %8.3f %8.2f %8.0f %8.0f %9d' % (n, t[0] / nfr, t[1] / nfr, t[1] / nfr / 396000.0,
                                                                            t[1] / t[0], t[2] / nfr, t[3] / nfr, t[4]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
