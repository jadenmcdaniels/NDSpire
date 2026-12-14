#!/usr/bin/env python3
"""The JIT's bench table from bench run directories (ENGINE=core, FUNCS=40 runs with slices=1 [jit=1]):
per scene the frame total, the CPU buckets (jit9 = the ARM9 arena, jit7 = the ARM7 arena, stubs, jitc = the JIT's C
code: dispatcher, compiler, slow paths, interp = the block interpreter and its glue) in host instructions per frame
and in model ms (the ARM926 cache model), their I-cache and D-cache read misses per frame (model.out.misses), the
plugin's stale-fetch count, and host instructions per guest instruction (the CPU buckets / the guest instructions
of the window; GUEST=mkds:g9/g7,... gives those, from a STATS PC run of the same window in slice mode).
  python3 tools/cpu/jit_table.py RUNDIR [RUNDIR ...]        (RUNDIR = build/speed-arm/runs/LABEL)"""
import bisect, os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr
GUEST = {}
if os.environ.get('GUEST'):
    for item in os.environ['GUEST'].split(','):
        n, v = item.split(':'); a, b = v.split('/'); GUEST[n] = (int(a), int(b))
CPU = ('jit9', 'jit7', 'stubs', 'jitc', 'interp')

def misses(run, syms, frames):
    p = os.path.join(run, 'model.out.misses')
    out = {k: [0, 0] for k in CPU}
    tot = [0, 0]
    if not os.path.exists(p): return out, tot
    addrs = [a for a, _ in syms]
    for l in open(p):
        f = l.split()
        if len(f) < 3 or f[0] == 'pc': continue
        i = bisect.bisect_right(addrs, int(f[0], 16)) - 1
        tot[0] += int(f[1]); tot[1] += int(f[2])
        b = sr.part(syms[i][1]) if i >= 0 else 'other'
        if b in out: out[b][0] += int(f[1]); out[b][1] += int(f[2])
    return {k: (v[0] / frames, v[1] / frames) for k, v in out.items()}, (tot[0] / frames, tot[1] / frames)

print('| scene | total | jit9 | jit7 | stubs | jitc | interp | CPU sum | CPU model ms | CPU I / D misses | frame I / D misses | stale | host per guest |')
print('|---|---|---|---|---|---|---|---|---|---|---|---|---|')
for d in sys.argv[1:]:
    for scene in sorted(os.listdir(d)):
        run = os.path.join(d, scene)
        if not os.path.exists(os.path.join(run, 'model.out')): continue
        sr.use_engine(run)
        r = sr.analyze(run)
        n = r['n']
        syms = sr.read_symbols(os.path.join(run, 'symbols.txt'))
        m, tot = misses(run, syms, n)
        ins = {k: r['parts'].get(k, 0) / n for k in CPU}
        cyc = sum(r['pcycles'].get(k, 0) for k in CPU) / n / (sr.MHZ * 1000)
        cpu = sum(ins.values())
        stale = '?'
        for l in open(os.path.join(run, 'model.out')):
            if l.startswith('stale '): stale = l.split()[1]; break
        g = GUEST.get(scene.split('-')[0])
        hg = '%.1f (%.1f / %.1f)' % (cpu / (g[0] + g[1]), (ins['jit9'] + (ins['stubs'] + ins['jitc'] + ins['interp']) * g[0] / (g[0] + g[1])) / g[0],
                                      (ins['jit7'] + (ins['stubs'] + ins['jitc'] + ins['interp']) * g[1] / (g[0] + g[1])) / g[1]) if g else '-'
        print('| %s %s | %d | %s | %.2fM | %.1f | %dK / %dK | %dK / %dK | %s | %s |' % (
            scene, os.path.basename(d.rstrip('/')), r['ins_avg'], ' | '.join('%.2fM' % (ins[k] / 1e6) for k in CPU), cpu / 1e6, cyc,
            sum(m[k][0] for k in CPU) / 1000, sum(m[k][1] for k in CPU) / 1000, tot[0] / 1000, tot[1] / 1000, stale, hg))
