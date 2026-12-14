#!/usr/bin/env python3
"""The translated code of a bench run by guest instruction set and guest region (cpu4, measurement only).
  python3 tools/cpu/jit_share.py RUN MAP [RUN MAP ...]
RUN = build/speed-arm/runs/LABEL/SCENE of a bench run whose scene line carried ` jitmap=MAP` (headless, qemu builds:
every live block at detach, src/core/jit/jit.c jit_map_write). Per CPU and per class (Thumb / ARM blocks, by the key's
bit 0; then by guest region): live blocks, their host bytes and guest records, host bytes a record, and a frame's
block entries (the executions of the body's first word), guest records entered (entries x records: an upper bound,
a conditional exit leaves early), host instructions run, I-misses and model cycles in the block's words.
The map is the arena at detach: after a flush in the window the same host addresses held other blocks, whose
executions are counted under the final block at that address (the static columns are exact, the per-frame split is
approximate when the run's `jit:` line shows flushes); what lies outside every final block is printed as `unmapped`.
HEAD=16 in the environment for a map of a build before dec12 block-head (the body's offset, jit_int.h JB_BODY: 8)."""
import bisect, collections, os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr
HEAD = int(os.environ.get('HEAD', '8'))

def region(cpu, pc):
    t = pc >> 24
    if cpu == 0 and t < 2: return 'itcm'
    if t == 2: return 'main'
    if t == 3: return 'wram7' if pc >= 0x03800000 or cpu == 1 else 'wram'
    if t == 0 or t == 0xFF: return 'bios'
    return 'other'

def one(run, mp):
    sr.use_engine(run)
    rws, per_pc = sr.read_model(os.path.join(run, 'model.out'))
    frames = len(rws['frames'])
    exe = {}                                  # (the plugin lists a pc once per word it held: sum them)
    for pc, n, c in per_pc:
        if n:
            o = exe.get(pc, (0, 0)); exe[pc] = (o[0] + n, o[1] + c)
    miss = {}
    for l in open(os.path.join(run, 'model.out.misses')):
        p = l.split()
        if len(p) >= 3 and p[0] != 'pc': miss[int(p[0], 16)] = miss.get(int(p[0], 16), 0) + int(p[1])
    blocks = []
    for l in open(mp):
        p = l.split()
        if p and p[0] == 'b':
            blocks.append((int(p[1]), int(p[2], 16), int(p[3]), int(p[4], 16), int(p[5]),
                           sum(1 for t in p[6:] if t[0] == 's'), sum(1 for t in p[6:] if t[0] == 'x')))
    # arena totals from the symbols (jit9_code / jit7_code)
    syms = sr.read_symbols(os.path.join(run, 'symbols.txt'))
    names = [s[1] for s in syms]; addrs = [s[0] for s in syms]
    arena = {}
    for cpu, nm in ((0, 'jit9_code'), (1, 'jit7_code')):
        if nm in names:
            i = names.index(nm)
            arena[cpu] = (addrs[i], addrs[i + 1] if i + 1 < len(addrs) else addrs[i] + (4 << 20))
    T = collections.defaultdict(lambda: [0] * 9)   # blocks bytes recs entries grecs insns imiss cycles sites
    covered = collections.defaultdict(lambda: [0, 0, 0])
    for cpu, P, ln, key, recs, nsites, nex in blocks:
        ent = exe.get(P + HEAD, (0, 0))[0]
        ins = im = cy = 0
        for a in range(P, P + ln, 4):
            n, c = exe.get(a, (0, 0))
            ins += n; cy += c; im += miss.get(a, 0)
        cls = (cpu, 'thumb' if key & 1 else 'arm', region(cpu, key & ~1))
        for k in (cls, (cpu, cls[1], 'all'), (cpu, 'both', 'all')):
            t = T[k]
            t[0] += 1; t[1] += ln; t[2] += recs; t[3] += ent; t[4] += ent * recs; t[5] += ins; t[6] += im; t[7] += cy
            t[8] += nsites
        covered[cpu][0] += ins; covered[cpu][1] += im; covered[cpu][2] += cy
    print('%s (%d frames)' % (run, frames))
    for cpu in (0, 1):
        if cpu not in arena: continue
        lo, hi = arena[cpu]
        ai = am = ac = 0
        for pc, (n, c) in exe.items():
            if lo <= pc < hi: ai += n; ac += c
        for pc, m in miss.items():
            if lo <= pc < hi: am += m
        ci, cm, cc = covered[cpu]
        print('  ARM%d arena blocks: a frame %.0f host insns, %.0f I-misses, %.2f model ms; unmapped (flushed before detach) '
              '%.1f%% of insns, %.1f%% of misses' % (9 if cpu == 0 else 7, ai / frames, am / frames, ac / frames / 396e3,
                                                       100.0 * (ai - ci) / max(ai, 1), 100.0 * (am - cm) / max(am, 1)))
        print('    %-6s %-6s %6s %8s %7s %6s | a frame: %8s %8s %8s %8s %7s %6s' % (
            'set', 'region', 'blocks', 'bytes', 'records', 'B/rec', 'entries', 'g-recs', 'h-insns', 'I-miss', 'ms', 'h/g'))
        keys = sorted(k for k in T if k[0] == cpu)
        keys.sort(key=lambda k: (k[2] != 'all', k[1] == 'both', -T[k][6]))
        for k in keys:
            t = T[k]
            print('    %-6s %-6s %6d %8d %7d %6.1f | %17.0f %8.0f %8.0f %8.0f %7.2f %6.2f' % (
                k[1], k[2], t[0], t[1], t[2], t[1] / max(t[2], 1), t[3] / frames, t[4] / frames, t[5] / frames,
                t[6] / frames, t[7] / frames / 396e3, t[5] / max(t[4], 1)))

a = sys.argv[1:]
for i in range(0, len(a) - 1, 2): one(a[i], a[i + 1])
