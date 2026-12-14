#!/usr/bin/env python3
"""The per-site I/O thunks' model cost by register, a drawing frame and an idle frame (dec05 irq2, item 2).

    python3 tools/cpu/io_thunks.py RUN [cpu=0|1] [top=N]

RUN is a run directory of tools/cpu/cpu_ctx_run.sh (or calc_speed.sh with TIMINGS ...,fsplit=N and jitmap=RUN/jit.map)
of a qemu-build program whose jit.map has the "t" lines (jit.c jit_map_write: "t CPU SITE THUNK ADDR TYPE"). A
thunk's code runs from THUNK (the bl's target at SITE) to the next code the map knows (a block or another thunk: the
arena is filled in order), at most JIT_THK_WORDS words. Per register (ADDR: the access the thunk was made for; a
family thunk serves its neighbours too and is listed under the first) and class: thunks, calls (executions of the
first instruction), host instructions, model cycles, fetch and data misses and ms a frame, the thunk code alone
(the C functions a thunk calls are cpu_pcs.py's: list=REGEX).
"""
import bisect
import collections
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from cpu_pcs import read_class  # noqa: E402

THK_WORDS = 48
NAMES = {0x04000208: 'IME', 0x04000210: 'IE', 0x04000214: 'IF', 0x04000400: 'GXFIFO', 0x040001a4: 'ROMCTRL',
         0x04100010: 'card data', 0x04000600: 'GXSTAT', 0x040000dc: 'DMA3CNT', 0x04000180: 'IPCSYNC'}


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 1
    run = sys.argv[1]
    opt = dict(a.split('=', 1) for a in sys.argv[2:] if '=' in a)
    want_cpu = int(opt['cpu']) if 'cpu' in opt else None
    top = int(opt.get('top', '25'))
    mhz = float(opt.get('mhz', '396'))
    starts, thunks = set(), []
    for l in open(os.path.join(run, 'jit.map')):
        p = l.split()
        if not p:
            continue
        if p[0] == 'b':
            starts.add(int(p[2], 16))
        elif p[0] == 't':
            to = int(p[3], 16)
            if to:
                starts.add(to)
                thunks.append((int(p[1]), int(p[2], 16), to, int(p[4], 16), int(p[5])))
    if not thunks:
        print('no "t" lines in %s/jit.map (a program from before dec05 irq2?)' % run)
        return 1
    order = sorted(starts)
    for cls in ('heavy', 'light'):
        pcs, nfr = read_class(run, cls)
        nfr = max(nfr, 1)
        agg = collections.defaultdict(lambda: [0, 0, 0, 0, 0, 0, 0])
        tot = [0] * 7
        for cpu, site, to, addr, typ in thunks:
            if want_cpu is not None and cpu != want_cpu:
                continue
            i = bisect.bisect_right(order, to)
            end = min(order[i] if i < len(order) else to + 4 * THK_WORDS, to + 4 * THK_WORDS)
            first = pcs.get(to)
            row = [1, first[0] if first else 0, 0, 0, 0, 0, 0]
            for a in range(to, end, 4):
                e = pcs.get(a)
                if e:
                    row[2] += e[0]
                    row[3] += e[1]
                    row[4] += e[2]
                    row[5] += e[3]
            key = (cpu, addr if typ == 0 else -1)
            for k in range(6):
                agg[key][k] += row[k]
                tot[k] += row[k]
        print('\n== %s frame (%d frames): the thunks\' own code, a frame' % ({'heavy': 'drawing', 'light': 'idle'}[cls], nfr))
        print('%-4s %-10s %-10s %6s %9s %10s %10s %8s %8s %7s' % ('cpu', 'address', 'register', 'thunks', 'calls',
                                                                  'insns', 'cycles', 'imiss', 'dmiss', 'ms'))
        rows = sorted(agg.items(), key=lambda kv: -kv[1][3])
        for (cpu, addr), r in rows[:top]:
            name = NAMES.get(addr, '') if addr >= 0 else '(code page)'
            print('%-4d %-10s %-10s %6d %9.1f %10.1f %10.1f %8.1f %8.1f %7.3f' % (
                cpu, '%08x' % addr if addr >= 0 else '-', name, r[0], r[1] / nfr, r[2] / nfr, r[3] / nfr, r[4] / nfr,
                r[5] / nfr, r[3] / nfr / mhz / 1000.0))
        sel = [r for (cpu, addr), r in agg.items() if addr in (0x04000208, 0x04000210, 0x04000214)]
        s = [sum(r[k] for r in sel) for k in range(6)]
        print('IME + IE + IF: %d thunks, %.1f calls, %.1f instructions, %.1f cycles (%.3f ms) a frame; all thunks %.1f cycles (%.3f ms)' % (
            s[0], s[1] / nfr, s[2] / nfr, s[3] / nfr, s[3] / nfr / mhz / 1000.0, tot[3] / nfr, tot[3] / nfr / mhz / 1000.0))
    return 0


if __name__ == '__main__':
    sys.exit(main())
