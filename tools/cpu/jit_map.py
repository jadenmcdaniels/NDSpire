#!/usr/bin/env python3
"""The ARM9 arena's I-misses by what the missed lines hold (stage 6). RUN = build/speed-arm/runs/LABEL/SCENE of a bench
run made with ` jitmap=FILE` among the scene's arguments (headless; qemu builds write every live block at detach: src/core/jit/jit.c
jit_map_write), MAP = that FILE.
  python3 tools/cpu/jit_map.py RUN MAP          the misses by block part (head = P..P+HEAD-1, body, tail = the exits after
                                                the body), by instruction kind, by guest 4 KB page, the top blocks; the
                                                words of a fetched line that run / stay idle; what moving the heads or the
                                                conditional exits out of line would leave (lines holding hot words)
Every word of a missed line is weighted by the line's misses; "used" bounds a word's share by its executions.
HEAD=16 in the environment for a map of a build before dec12 block-head (the four-word head; 8 = key + bl stub_hit)."""
import bisect, collections, os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr

run, mp = sys.argv[1], sys.argv[2]
HEAD = int(os.environ.get('HEAD', '8'))   # bytes before the body: src/core/jit/jit_int.h JB_BODY
sr.use_engine(run)
rws, per_pc = sr.read_model(os.path.join(run, 'model.out'))
frames = len(rws['frames'])
blocks, code, part = [], {}, {}
cur = None
for l in open(mp):
    p = l.split()
    if not p: continue
    if p[0] == 'b':
        cur = None
        if p[1] != '0': continue
        P, ln, key, recs = int(p[2], 16), int(p[3]), int(p[4], 16), int(p[5])
        ex = sorted(int(t[1:], 16) for t in p[6:] if t[0] == 'x')
        tail = min([o - 8 for o in ex] + [ln])   # the end exit's sub + b and what follows
        blocks.append((P, ln, key, recs, ex))
        for w in range(0, ln, 4): part[P + w] = 'head' if w < HEAD else 'body' if w < tail else 'tail'
        cur = P
    elif p[0] == 'w' and cur is not None:
        for k, t in enumerate(p[1:]): code[cur + 4 * k] = int(t, 16)
blocks.sort()
starts = [b[0] for b in blocks]
def blk(pc):
    i = bisect.bisect_right(starts, pc) - 1
    return i if i >= 0 and pc < blocks[i][0] + blocks[i][1] else None
exe = {pc: n for pc, n, c in per_pc if n and pc in part}
missl = collections.Counter(); bmiss = collections.Counter()
for l in open(os.path.join(run, 'model.out.misses')):
    p = l.split()
    if len(p) < 3 or p[0] == 'pc': continue
    pc = int(p[0], 16)
    if pc in part:
        missl[pc >> 5] += int(p[1])
        i = blk(pc)
        if i is not None: bmiss[i] += int(p[1])
tot = sum(missl.values()) or 1
mpart = collections.Counter()
for l in open(os.path.join(run, 'model.out.misses')):
    p = l.split()
    if len(p) >= 3 and p[0] != 'pc' and int(p[0], 16) in part: mpart[part[int(p[0], 16)]] += int(p[1])
print('%s: %d ARM9 blocks, %d frames; arena I-misses a frame %.0f (at: %s)' % (run, len(blocks), frames, tot / frames,
      ', '.join('%s %.1f%%' % (k, 100.0 * mpart[k] / tot) for k in ('head', 'body', 'tail'))))
used = collections.Counter(); idle = collections.Counter()
for ln, m in missl.items():
    for w in range(8):
        a = (ln << 5) + 4 * w
        k = part.get(a, 'none')
        u = min(1.0, exe.get(a, 0) / m)
        used[k] += m * u; idle[k] += m * (1 - u)
print('  a fetched line\'s 8 words, used / idle: ' + ', '.join('%s %.2f / %.2f' % (k, used[k] / tot, idle[k] / tot)
                                                              for k in ('head', 'body', 'tail', 'none')))

def kind(a, w):
    if part.get(a) == 'head': return 'head'
    if (w & 0x0F000000) == 0x0B000000: return 'bl'
    if (w & 0x0F000000) == 0x0A000000: return 'b'
    if (w & 0x0FFFF000) == 0x024CC000: return 'sub r12'
    if (w >> 26) & 3 == 1 and ((w >> 16) & 15) == 11: return 'ldr/str [r11]'
    if (w >> 26) & 3 == 1: return 'ldr/str other'
    if (w >> 25) & 7 == 4: return 'ldm/stm'
    if (w >> 26) & 3 == 0: return 'alu to r0-r3' if ((w >> 12) & 15) <= 3 else 'alu'
    return 'other'
if code:
    fk = collections.Counter(); ek = collections.Counter(); sk = collections.Counter()
    for a, w in code.items():
        k = kind(a, w); sk[k] += 1; ek[k] += exe.get(a, 0); fk[k] += missl.get(a >> 5, 0)
    tw = sum(fk.values()) or 1
    print('  %-14s %8s %10s %9s' % ('kind', 'words', 'run/frame', 'fetched'))
    for k in sorted(sk, key=lambda k: -fk[k]):
        print('  %-14s %8d %10.0f %8.1f%%' % (k, sk[k], ek[k] / frames, 100.0 * fk[k] / tw))
pg = collections.Counter()
for i, m in bmiss.items(): pg[blocks[i][2] >> 12] += m
print('  by guest 4 KB page: ' + ', '.join('%08x %.1f%%' % (k << 12, 100.0 * m / tot) for k, m in pg.most_common(8)))
print('  top blocks (guest pc, records, bytes, misses / frame, body entries / frame):')
ent = collections.Counter()
for pc, n in exe.items():
    i = blk(pc)
    if i is not None and pc == blocks[i][0] + HEAD: ent[i] += n
for i, m in bmiss.most_common(int(os.environ.get('TOP', '12'))):
    b = blocks[i]
    print('    %08x %3d %5d %7.0f %7.0f' % (b[2], b[3], b[1], m / frames, ent[i] / frames))

# moving words out of line: the lines that hold a word run at least once a frame, the moved words packed elsewhere
thr = frames
def packed(drop_head, drop_cx):
    a1 = a2 = 0; l1 = set(); l2 = set()
    for P, ln, key, recs, ex in blocks:
        end = min(ln, ex[0]) if (drop_cx and ex) else ln
        for w in range(0, ln, 4):
            hot = exe.get(P + w, 0) >= thr
            if (w < HEAD and drop_head) or w >= end:
                if hot: l2.add(a2 >> 5)
                a2 += 4
            else:
                if hot: l1.add(a1 >> 5)
                a1 += 4
    return len(l1) + len(l2)
print('  lines holding a word run once a frame or more: as now %d, conditional exits out of line %d, heads out of line '
      '%d, both %d' % (packed(0, 0), packed(0, 1), packed(1, 0), packed(1, 1)))
