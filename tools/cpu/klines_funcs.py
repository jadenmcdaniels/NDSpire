#!/usr/bin/env python3
"""Per-function instructions, cycles and entries (count at the function's first instruction) of one frame class,
from a model run's model.out.light / model.out.heavy 'pcs' section and symbols.txt.
usage: klines_funcs.py RUNDIR light|heavy NFRAMES [regex...]"""
import bisect
import re
import sys

run, cls, nfr = sys.argv[1], sys.argv[2], int(sys.argv[3])
pats = [re.compile(p) for p in sys.argv[4:]]
syms = []
for ln in open(run + '/symbols.txt'):
    f = ln.rstrip('\n').split(' ', 2)
    if len(f) == 3 and f[1] in 'tTwW':
        syms.append((int(f[0], 16), f[2]))
syms.sort()
addrs = [a for a, _ in syms]
agg = {}
started = False
for ln in open(run + '/model.out.' + cls):
    if ln.startswith('pcs'):
        started = True
        continue
    if not started:
        continue
    f = ln.split()
    if len(f) != 3:
        continue
    pc, n, c = int(f[0], 16), int(f[1]), int(f[2])
    k = bisect.bisect_right(addrs, pc) - 1
    if k < 0:
        continue
    a, name = syms[k]
    g = agg.setdefault((a, name), [0, 0, 0])
    g[0] += n
    g[1] += c
    if pc == a:
        g[2] += n
rows = sorted(agg.items(), key=lambda kv: -kv[1][1])
print('%-60s %10s %10s %8s %8s %8s %6s' % ('function', 'insns/fr', 'cyc/fr', 'calls/fr', 'ins/call', 'cyc/call', 'CPI'))
for (a, name), (n, c, e) in rows:
    if pats and not any(p.search(name) for p in pats):
        continue
    print('%-60s %10.0f %10.0f %8.1f %8.1f %8.1f %6.2f' % (name[:60] + ('@%x' % a if a > 0x9000000 else ''), n / nfr, c / nfr,
          e / nfr, n / e if e else 0, c / e if e else 0, c / n if n else 0))
