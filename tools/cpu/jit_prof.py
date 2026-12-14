#!/usr/bin/env python3
"""Per-function profile of the CPU side of a bench run (ENGINE=core): every function of the CPU buckets (jit9, jit7,
stubs incl. stub9_/stub7_, jitc, interp) and, with ALL=1, every function, with host instructions, model cycles,
I-cache misses and D-cache read misses per frame, and the I-cache lines each function touched (distinct 32-byte lines
with an instruction executed) against its misses.
  python3 tools/cpu/jit_prof.py RUN [N]           (RUN = build/speed-arm/runs/LABEL/SCENE)"""
import bisect, collections, os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr
run = sys.argv[1]
N = int(sys.argv[2]) if len(sys.argv) > 2 else 60
sr.use_engine(run)
rows, per_pc = sr.read_model(os.path.join(run, 'model.out'))
frames = len(rows['frames'])
syms = sr.read_symbols(os.path.join(run, 'symbols.txt'))
addrs = [a for a, _ in syms]
def fn(pc):
    i = bisect.bisect_right(addrs, pc) - 1
    return syms[i][1] if i >= 0 else '?'
def bucket(name):
    if re.match(r'^(stub9_|stub7_)', name): return 'stubs'
    return sr.part(name)
CPU = ('jit9', 'jit7', 'stubs', 'jitc', 'interp')
ins = collections.Counter(); cyc = collections.Counter(); lines = collections.defaultdict(set)
for pc, n, c in per_pc:
    f = fn(pc); ins[f] += n; cyc[f] += c; lines[f].add(pc >> 5)
im = collections.Counter(); dm = collections.Counter()
mp = os.path.join(run, 'model.out.misses')
if os.path.exists(mp):
    for l in open(mp):
        p = l.split()
        if len(p) < 3 or p[0] == 'pc': continue
        f = fn(int(p[0], 16)); im[f] += int(p[1]); dm[f] += int(p[2])
allf = os.environ.get('ALL')
tot = collections.Counter()
for f in ins:
    b = bucket(f)
    tot[b, 'i'] += ins[f]; tot[b, 'c'] += cyc[f]; tot[b, 'im'] += im[f]; tot[b, 'dm'] += dm[f]; tot[b, 'l'] += len(lines[f])
print('%s: %d frames' % (run, frames))
print('bucket      insns/frame   model ms  I-miss/fr  D-miss/fr  lines')
for b in CPU + ('io', 'sched', 'other'):
    print('%-8s %12.0f %10.2f %10.0f %10.0f %6d' % (b, tot[b, 'i'] / frames, tot[b, 'c'] / frames / (sr.MHZ * 1000),
          tot[b, 'im'] / frames, tot[b, 'dm'] / frames, tot[b, 'l']))
s = sum(tot[b, 'i'] for b in CPU); c = sum(tot[b, 'c'] for b in CPU)
print('CPU      %12.0f %10.2f %10.0f %10.0f' % (s / frames, c / frames / (sr.MHZ * 1000), sum(tot[b, 'im'] for b in CPU) / frames,
      sum(tot[b, 'dm'] for b in CPU) / frames))
print('\n  insns/fr   cyc/ins  I-miss/fr D-miss/fr lines  bucket  function')
sel = [f for f in ins if allf or bucket(f) in CPU]
sel.sort(key=lambda f: -cyc[f])
for f in sel[:N]:
    print('%10.0f %8.2f %10.0f %9.0f %5d  %-7s %s' % (ins[f] / frames, cyc[f] / max(ins[f], 1), im[f] / frames, dm[f] / frames,
          len(lines[f]), bucket(f), f[:90]))
