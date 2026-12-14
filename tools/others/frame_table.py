#!/usr/bin/env python3
"""The frame table of one scene with its what-if runs (dec05, lane `others`): per subsystem (or per function) host
instructions a frame and model ms a frame with the calculator's caches, with no fetch misses, with no data misses
and with none, and the split of the model ms into fetch misses, data misses and the instructions themselves (the
dec05-main-split.md notes' table, for any scene and either frame class).

    python3 tools/others/frame_table.py BASE WI_I WI_D WI_ID [class=heavy|light|all] [funcs=N] [match=REGEX]

BASE, WI_*: run directories of tools/others/run.sh (ctx / wi kinds: split_report.sh made BASE/heavy and BASE/light
from the plugin's fsplit files). WI_I = isize=4194304 (no fetch misses), WI_D = dsize=4194304 (no data misses),
WI_ID = both. class=all (default) weights the two classes by their frame counts. funcs=N: the N functions with the
most model ms instead of the subsystems (match=REGEX: only functions whose name matches). The what-ifs are never a
measurement of the calculator: they are the same instructions on a model with 4 MB caches.
  fetch = model - no-I, data = model - no-D, instr = none (the instructions' own cycles: pipeline, multiplies,
  load-use, write-buffer waits for stores that do not miss). The three do not add up exactly to the model ms:
  fetch and data misses overlap a little (a fetch miss can hide behind a data miss's bus wait).
"""
import collections
import os
import re
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr  # noqa: E402

MHZ = 396.0


def load(run, cls):
    """{name: (insns, cycles)} totals and frame count for class cls of run, per subsystem and per function"""
    parts_i, parts_c, func_i, func_c, n = collections.Counter(), collections.Counter(), collections.Counter(), \
        collections.Counter(), 0
    for c in (['heavy', 'light'] if cls == 'all' else [cls]):
        d = os.path.join(run, c)
        if not os.path.exists(os.path.join(d, 'model.out')):
            continue
        r = sr.analyze(d)
        n += r['n']
        parts_i.update(r['parts'])
        parts_c.update(r['pcycles'])
        func_i.update(r['funcs'])
        func_c.update(r['fcycles'])
    return parts_i, parts_c, func_i, func_c, n


def main():
    a = [x for x in sys.argv[1:] if '=' not in x]
    opt = dict(x.split('=', 1) for x in sys.argv[1:] if '=' in x)
    if len(a) != 4:
        sys.exit(__doc__)
    cls = opt.get('class', 'all')
    runs = [load(r, cls) for r in a]
    n = runs[0][4]
    if not n:
        sys.exit('no frames of class %s in %s' % (cls, a[0]))
    for r, path in zip(runs[1:], a[1:]):
        if r[4] != n:
            sys.exit('%s has %d frames of class %s, the base %d' % (path, r[4], cls, n))
    nf = int(opt.get('funcs', '0'))
    k = 2 if nf else 0
    names = runs[0][k].keys()
    if nf and 'match' in opt:
        m = re.compile(opt['match'])
        names = [x for x in names if m.search(x)]

    def ms(cyc):
        return cyc / n / (MHZ * 1000.0)

    rows = []
    for name in names:
        ins = runs[0][k][name] / n
        c = [ms(r[k + 1].get(name, 0)) for r in runs]
        rows.append((c[0], name, ins, c))
    rows.sort(reverse=True)
    if nf:
        rows = rows[:nf]
    print('%s frames: %d (%s)' % (cls, n, a[0]))
    print('%-34s %11s %8s %8s %8s %8s %8s %8s %8s' % ('', 'insns', 'model', 'no-I', 'no-D', 'none', 'fetch', 'data',
                                                     'instr'))
    tot = [0.0] * 4
    tins = 0
    for _, name, ins, c in rows:
        print('%-34s %11s %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f' % (name[:34], '{:,.0f}'.format(ins), c[0], c[1],
                                                                       c[2], c[3], c[0] - c[1], c[0] - c[2], c[3]))
        tins += ins
        tot = [x + y for x, y in zip(tot, c)]
    if not nf:
        print('%-34s %11s %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f' % ('TOTAL', '{:,.0f}'.format(tins), tot[0], tot[1],
                                                                       tot[2], tot[3], tot[0] - tot[1], tot[0] - tot[2],
                                                                       tot[3]))
        print('emulated FPS at 396 MHz if every frame were this class: model %.2f, no-I %.2f, no-D %.2f, none %.2f'
              % tuple(1000.0 / x for x in tot))


if __name__ == '__main__':
    main()
