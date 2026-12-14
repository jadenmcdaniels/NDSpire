#!/usr/bin/env python3
"""Which guest blocks own a host function's cost (dec05, lane cpuprof): the ctx rows of the functions matching
REGEX, summed by owner block (its guest address) and activity.

    python3 tools/cpu/cpu_owner.py RUN REGEX [N]      e.g. '^jit_c_fallback$', '^jit_block_at$'
"""
import sys, re, collections
sys.path.insert(0, 'tools/cpu')
import cpu_ctx
P = cpu_ctx.Profile(sys.argv[1]); rx = re.compile(sys.argv[2]); top = int(sys.argv[3]) if len(sys.argv) > 3 else 12
for cls in ('heavy', 'light'):
    i = 0 if cls == 'light' else 1; n = P.frames[cls]
    c = collections.defaultdict(lambda: [0, 0, 0, 0]); tot = [0, 0, 0, 0]
    for cpu, cx, owner, fn, lv, hv in P.rows:
        if not rx.search(fn): continue
        v = (lv, hv)[i]; k = (cpu, P.keys[owner][1] if owner in P.keys else owner, P.activity(cpu, cx))
        for j in range(4): c[k][j] += v[j]; tot[j] += v[j]
    print('== %s frame: %s: %.1f insns %.1f cycles (%.3f ms) a frame; by owner block and activity' % ({'heavy': 'drawing', 'light': 'idle'}[cls], sys.argv[2], tot[0] / n, tot[1] / n, tot[1] / n / 396000.0))
    for k, v in sorted(c.items(), key=lambda z: -z[1][1])[:top]:
        print('  cpu%d %08x %-16s %9.1f insns %10.1f cycles %7.3f ms' % (k[0], k[1], k[2], v[0] / n, v[1] / n, v[1] / n / 396000.0))
