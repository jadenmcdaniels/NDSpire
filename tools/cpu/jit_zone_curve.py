#!/usr/bin/env python3
"""The hot zone's size curve (stage 6): from a bench run made with a big zone and the on-chip SRAM off (e.g. ` jitzone=16,4
jitheat=2,0`), the I-misses a frame in each 4 KB page of each arena from its start (the stubs' copy, then the zone, best
blocks first), and what N pages filled from SRAM would give back at the plugin's remap model (a line fill 29 cycles
instead of 118: 89 cycles a miss; M7's linear estimate, DEVNOTES "M7 on-chip SRAM": it held to 0.1 ms).
  python3 tools/cpu/jit_zone_curve.py RUN [RUN ...]      (RUN = build/speed-arm/runs/LABEL/SCENE)"""
import collections, os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr
for run in sys.argv[1:]:
    sr.use_engine(run)
    rws, per_pc = sr.read_model(os.path.join(run, 'model.out'))
    frames = len(rws['frames'])
    ar = {}
    for l in open(os.path.join(run, 'run.txt'), errors='replace'):
        m = re.search(r'jit: ARM([79]) blocks .* zone (\d+) used (\d+) .* arena ([0-9a-f]+) bytes (\d+) stubs (\d+)', l)
        if m: ar[m.group(1)] = (int(m.group(4), 16), int(m.group(6)), int(m.group(2)), int(m.group(3)))
    pages = {c: collections.Counter() for c in ar}
    for l in open(os.path.join(run, 'model.out.misses')):
        p = l.split()
        if len(p) < 3 or p[0] == 'pc': continue
        pc = int(p[0], 16)
        for c, (base, stubs, zone, used) in ar.items():
            if base <= pc < base + 64 * 4096: pages[c][(pc - base) >> 12] += int(p[1])
    print('%s (%d frames):' % (run, frames))
    for c in sorted(ar):
        base, stubs, zone, used = ar[c]
        cum = 0; out = []
        for n in range(1, 17):
            cum += pages[c][n - 1]
            if n in (1, 2, 4, 5, 8, 16): out.append('%d: %.0f misses, %.2f ms' % (n, cum / frames, cum / frames * 89 / 396000.0))
        print('  ARM%s (stubs %d B, zone %d B used %d B), pages from the arena\'s start: %s' % (c, stubs, zone, used, '; '.join(out)))
