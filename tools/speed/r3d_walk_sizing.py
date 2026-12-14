#!/usr/bin/env python3
# The polygon-line sizing of the walker (r3d8 stage 0, DEVNOTES "The general stepping walker: sizing"): reads the
# r3df-ww / r3df-wwv / r3df-wws lines a PC run with r3dstats=1 prints (r3df_raster.c, ww_count: every polygon-band
# the frame draws, classified per line with the band walker's own side functions; counting builds only) and prints
# the class table per scene, the visits table and each scene's classes by size.
# usage: python3 tools/speed/r3d_walk_sizing.py MKDS=mkds.err NSMB=nsmb.err ...   (TESTING.md, "The walker sizing")
import sys, re, collections
B = dict(WBUF=0, GOUR=1, TEX=2, SHADOW=3, TRANS=4, WIRE=5, LX=6, LH=7, RX=8, RH=9, LXA=10, RXA=11, LLIN=12, RLIN=13,
         LEQW=14, REQW=15, LNOSTEP=16, RNOSTEP=17, SHIFT=18, RANGE=19, CROSS=20, NONE=21, LSPAN=22, WIDE=23, HIDE=24,
         XQUAD=25, EDGE=26, DRAW=27, W2=28)
def has(k, *n): return all(k >> B[x] & 1 for x in n)
def load(fn):
    t = {}; v = []; frames = None
    for ln in open(fn):
        m = re.match(r'r3df-ww key=0x([0-9a-f]+) lines=(\d+) px=(\d+)', ln)
        if m: t[int(m.group(1), 16)] = (int(m.group(2)), int(m.group(3)))
        m = re.match(r'r3df-wwv cont=(\d) lines=(\d+) cls=(\d+) visits=(\d+)', ln)
        if m: v.append(tuple(int(x) for x in m.groups()))
        m = re.match(r'r3df frames=(\d+)', ln)
        if m: frames = int(m.group(1))
        m = re.match(r'r3df-wws segs first=(\d+) cont=(\d+)', ln)
        if m: segs = (int(m.group(1)), int(m.group(2)))
    return t, v, frames, segs
scenes = sys.argv[1:]
data = {s.split('=')[0]: load(s.split('=')[1]) for s in scenes}
def row(name, f):
    out = [name]
    for s, (t, v, fr, sg) in data.items():
        tot = sum(l for l, p in t.values())
        n = sum(l for k, (l, p) in t.items() if f(k))
        out.append('%8.0f %5.1f%%' % (n / fr, 100.0 * n / tot if tot else 0))
    print('| ' + ' | '.join(out) + ' |')
print('| class | ' + ' | '.join(data) + ' |')
row('all polygon-lines', lambda k: True)
row('W-buffered', lambda k: has(k, 'WBUF'))
row('Z-buffered', lambda k: not has(k, 'WBUF'))
row('flat', lambda k: not has(k, 'GOUR'))
row('Gouraud', lambda k: has(k, 'GOUR'))
row('textured', lambda k: has(k, 'TEX'))
row('untextured', lambda k: not has(k, 'TEX'))
row('shadow / mask (mode 3)', lambda k: has(k, 'SHADOW'))
row('translucent (not mode 3)', lambda k: has(k, 'TRANS'))
row('wireframe', lambda k: has(k, 'WIRE'))
row('crossed quad', lambda k: has(k, 'XQUAD'))
row('edge marking on', lambda k: has(k, 'EDGE'))
row('sides Y-major / vertical both', lambda k: not (has(k,'LX') or has(k,'RX') or has(k,'LH') or has(k,'RH')))
row('one side X-major (no horizontal)', lambda k: (has(k,'LX') != has(k,'RX')) and not (has(k,'LH') or has(k,'RH')))
row('both sides X-major', lambda k: has(k,'LX','RX'))
row('a horizontal side', lambda k: has(k,'LH') or has(k,'RH'))
row('X-major left', lambda k: has(k,'LX'))
row('X-major right', lambda k: has(k,'RX'))
row('attributes over X, either side', lambda k: has(k,'LXA') or has(k,'RXA'))
row('both sides linear (equal W, bits 1-7 clear)', lambda k: has(k,'LLIN','RLIN'))
row('one side linear', lambda k: has(k,'LLIN') != has(k,'RLIN'))
row('perspective sides with equal W (both)', lambda k: has(k,'LEQW','REQW'))
row('perspective, W differs on a side', lambda k: not (has(k,'LLIN') or has(k,'LEQW')) or not (has(k,'RLIN') or has(k,'REQW')))
row('linear span (we0 == we1, bits 0-6 clear)', lambda k: has(k,'LSPAN'))
row('a side outside the factor step (A K >= 2^21 ...)', lambda k: has(k,'LNOSTEP') or has(k,'RNOSTEP'))
row('a side whose numerator can reach 2^23', lambda k: has(k,'SHIFT'))
row('a vertex outside 0..511', lambda k: has(k,'RANGE'))
row('sides cross (x1 > x4)', lambda k: has(k,'CROSS'))
row('no visible span', lambda k: has(k,'NONE'))
row('wide perspective span (max W * width >= 2^23)', lambda k: has(k,'WIDE'))
row('hidden edge pixels clip the span', lambda k: has(k,'HIDE'))
row('r3df_draw_span today', lambda k: has(k,'DRAW'))
row('polygon has a P->w2 bit', lambda k: has(k,'W2'))
print()
# lines a band visit
print('| visits | ' + ' | '.join(data) + ' |')
for name, f in [('all', lambda c, k: True), ('continued (polygon began in an earlier band)', lambda c, k: c == 1),
                ('W flat tex', lambda c, k: k & 15 == 5), ('W Gouraud tex', lambda c, k: k & 15 == 7),
                ('W shadow', lambda c, k: k & 9 == 9), ('Z Gouraud tex', lambda c, k: k & 15 == 6), ('Z flat tex', lambda c, k: k & 15 == 4)]:
    out = [name]
    for s, (t, v, fr, sg) in data.items():
        vis = sum(x[3] for x in v if f(x[0], x[2])); ln = sum(x[3] * x[1] for x in v if f(x[0], x[2]))
        out.append('%6.0f visits %5.1f lines' % (vis / fr, ln / vis if vis else 0))
    print('| ' + ' | '.join(out) + ' |')
out = ['side pairs made (first / continued visits)']
for s, (t, v, fr, sg) in data.items(): out.append('%6.0f / %6.0f' % (sg[0] / fr, sg[1] / fr))
print('| ' + ' | '.join(out) + ' |')
print()
def pcls(k):
    if has(k, 'SHADOW'): return 'shadow'
    return ('W' if has(k,'WBUF') else 'Z') + ('g' if has(k,'GOUR') else 'f') + ('t' if has(k,'TEX') else 'n') + ('T' if has(k,'TRANS') else '')
def geo(k):
    if has(k,'LH') or has(k,'RH'): return 'H'
    n = has(k,'LX') + has(k,'RX')
    return ['YY','XY','XX'][n]
for s, (t, v, fr, sg) in data.items():
    tot = sum(l for l, p in t.values())
    c = collections.Counter(); cp = collections.Counter()
    for k, (l, p) in t.items():
        key = (pcls(k), geo(k), 'hide' if has(k,'HIDE') else '-', 'xa' if (has(k,'LXA') or has(k,'RXA')) else '-', 'lin' if has(k, 'LLIN') or has(k, 'RLIN') else '-')
        c[key] += l; cp[key] += p
    print('%s: %d lines a frame' % (s, tot / fr))
    for key, l in c.most_common(24):
        print('  %-40s %7.0f %5.1f%%  px/line %5.1f' % (' '.join(key), l / fr, 100.0 * l / tot, cp[key] / l))
