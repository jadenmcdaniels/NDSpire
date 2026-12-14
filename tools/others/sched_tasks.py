#!/usr/bin/env python3
"""Scheduler events a frame by task (dec05, lane `others`): how often each NooDS task function ran, per frame class,
from a model run's per-PC counts (the entry of each `Core::Core(...)::{lambda(void*, int)#N}` task function; the
numbers follow the setTask order in src/noods/core/core.cpp).

    python3 tools/others/sched_tasks.py RUN

RUN: a tools/others/run.sh run (model.out.heavy / model.out.light, symbols.txt). Each event is one round of the
slice driver (stub_run): this is why slices end.
"""
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'cpu'))
import cpu_pcs  # noqa: E402

NAMES = {1: 'UPDATE_RUN', 2: 'RESET_CYCLES', 3: 'CART9_WORD_READY', 4: 'CART7_WORD_READY', 5: 'DMA9_TRANSFER',
         6: 'DMA7_TRANSFER', 7: 'TIMER9_OVERFLOW', 8: 'TIMER7_OVERFLOW', 9: 'NDS_SCANLINE256', 10: 'NDS_SCANLINE355',
         11: 'GBA_SCANLINE240', 12: 'GBA_SCANLINE308', 13: 'GPU3D_COMMANDS', 14: 'ARM9_INTERRUPT',
         15: 'ARM7_INTERRUPT', 16: 'NDS_SPU_SAMPLE'}


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    run = sys.argv[1]
    syms = []
    for l in open(os.path.join(run, 'symbols.txt')):
        p = l.rstrip('\n').split(' ', 2)
        if len(p) == 3 and p[1] in 'tTwW':
            syms.append((int(p[0], 16), p[2]))
    for cls in ('heavy', 'light'):
        pcs, nfr = cpu_pcs.read_class(run, cls)
        if not nfr:
            continue
        out = []
        for a, n in syms:
            m = re.search(r'Core::Core\(.*\{lambda\(void\*, int\)#(\d+)\}', n)
            if m and a in pcs and pcs[a][0]:
                out.append((pcs[a][0] / nfr, NAMES.get(int(m.group(1)), 'task#' + m.group(1))))
        out.sort(reverse=True)
        print('%s frames (%d): events a frame %.1f: %s' % (cls, nfr, sum(c for c, _ in out),
                                                           ' '.join('%s=%.1f' % (n, c) for c, n in out)))


if __name__ == '__main__':
    main()
