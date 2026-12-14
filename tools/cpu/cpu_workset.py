#!/usr/bin/env python3
"""The translated code one frame uses (dec05, lane cpuprof): the blocks run in a frame grouped by how often they
are entered in that frame, with their host bytes (jit.map) and guest instructions, per frame class and CPU.

    python3 tools/cpu/cpu_workset.py TRACE RUN        TRACE from the -DCPUPROF_TRACE PC build, RUN of cpu_ctx_run.sh
"""
import sys, collections
sys.path.insert(0, 'tools/cpu')
import cpu_trace
tr = cpu_trace.Trace(sys.argv[1], sys.argv[2])
size = {}; recs = {}
for l in open(sys.argv[2] + '/jit.map'):
    if l.startswith('b '):
        p = l.split(); size[(int(p[1]), int(p[4], 16))] = size.get((int(p[1]), int(p[4], 16)), 0) + int(p[3]); recs[(int(p[1]), int(p[4], 16))] = int(p[5])
w = tr.w; n = tr.n; cls = tr.cls
fidx = -1; cur = [collections.Counter(), collections.Counter()]; curn = [collections.Counter(), collections.Counter()]
agg = collections.defaultdict(lambda: [0.0] * 6); nf = [0, 0]
seen_before = [set(), set()]; newb = collections.Counter()
def close(fc):
    nf[fc] += 1
    for k in (0, 1):
        for key, e in cur[k].items():
            b = 0 if e == 1 else 1 if e == 2 else 2 if e <= 8 else 3 if e <= 64 else 4
            a = agg[(fc, k, b)]
            a[0] += 1; a[1] += size.get((k, key), 0); a[2] += e; a[3] += curn[k][key]
            if key not in seen_before[k]:
                seen_before[k].add(key); newb[(fc, k)] += 1; newb[(fc, k, 'bytes')] += size.get((k, key), 0)
        cur[k].clear(); curn[k].clear()
for i in range(n):
    x = w[4 * i + 3]; t = x >> 24
    if t == 66 and fidx >= 0:
        m = (x >> 16) & 0xFF; k = m >> 7
        cur[k][w[4 * i]] += 1; curn[k][w[4 * i]] += x & 0xFFFF
    elif t == 70:
        if fidx >= 0 and fidx < len(cls): close(cls[fidx])
        fidx += 1
        if fidx >= len(cls): break
names = ['1 entry', '2', '3-8', '9-64', '65+']
for fc in (1, 0):
    print('== %s frame (%d frames): blocks run in the frame by entries in that frame: blocks, host bytes, entries, guest insns (a frame)' % (['idle', 'drawing'][fc], nf[fc]))
    for k in (0, 1):
        tot = [0.0] * 4
        for b in range(5):
            a = agg[(fc, k, b)]
            print('  cpu%d %-8s %8.1f blocks %9.0f B %9.1f entries %9.1f g.insns' % (k, names[b], a[0] / nf[fc], a[1] / nf[fc], a[2] / nf[fc], a[3] / nf[fc]))
            for j in range(4): tot[j] += a[j]
        print('  cpu%d %-8s %8.1f blocks %9.0f B %9.1f entries %9.1f g.insns; blocks never run before in the window: %.1f a frame (%.0f B)' % (k, 'all', tot[0] / nf[fc], tot[1] / nf[fc], tot[2] / nf[fc], tot[3] / nf[fc], newb[(fc, k)] / nf[fc], newb[(fc, k, 'bytes')] / nf[fc]))
