#!/usr/bin/env python3
"""The table of tools/cpu/gmmu_whatif.sh: model ms a frame (396 MHz) of each variant beside the plain run, over all timed
frames and apart for drawing and light ones (more / at most 6,000,000 instructions in the PLAIN run)."""
import sys
pre, scenes, base, names = sys.argv[1], sys.argv[2].split(), sys.argv[3], sys.argv[4:]

def load(d):
    r = {}
    for l in open(d + '/model.out'):
        k = l.split(' ', 1)[0].strip()
        if k == 'pcs': break
        if k in ('frames', 'frame_insns'): r[k] = [int(x) for x in l.split()[1:]]
        if k == 'gmmu': r[k] = l.split()[2:]
    r['pics'] = [l for l in open(d + '/run.txt') if l.startswith('frame ')]
    return r

for s in scenes:
    b = load('%s-%s/%s' % (pre, base, s))
    ins = b['frame_insns']   # (both lines hold each frame's own count)
    ms = lambda r: [x / 396e3 for x in r['frames']]
    draw = [i for i, k in enumerate(ins) if k > 6000000]
    light = [i for i, k in enumerate(ins) if k <= 6000000]
    mean = lambda v, ix: sum(v[i] for i in ix) / len(ix) if ix else float('nan')
    m0 = ms(b)
    al = range(len(m0))
    print('%s: %d frames (%d drawing), base %.3f ms, drawing %.3f, light %.3f' %
          (s, len(m0), len(draw), mean(m0, al), mean(m0, draw), mean(m0, light)))
    for v in names:
        r = load('%s-%s/%s' % (pre, v, s))
        m = ms(r)
        if len(m) != len(m0): sys.exit('%s %s: another number of frames' % (s, v))
        print('  %-10s %.3f ms, saved %+.3f (%.1f%%), drawing %+.3f, light %+.3f%s' %
              (v, mean(m, al), mean(m0, al) - mean(m, al), 100 * (1 - sum(m) / sum(m0)), mean(m0, draw) - mean(m, draw),
               mean(m0, light) - mean(m, light), '' if r['pics'] == b['pics'] else '  PICTURES DIFFER'))
        g = r.get('gmmu', [])
        g = dict(zip(g[::2], g[1::2]))
        print('             a frame: ' + ' '.join('%s %.0f' % (k, int(x) / len(m)) for k, x in g.items() if k not in ('ram', 'dtcm')))
