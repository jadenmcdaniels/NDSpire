#!/usr/bin/env python3
"""dec05-geom: where the geometry engine's model cycles go on the heavy (drawing) frames of one calc_speed.sh run
made with TIMINGS="$(cat tools/speed/present_timings.txt),fsplit=6000000,causes=1":

    python3 tools/geom/geomsplit.py RUN [FUNCS [heavy|light|all]]

Per geometry function and in total, per heavy frame: host instructions, model cycles, and of those the cycles
stalled on instruction fetch misses and on data read misses (the rest: the instructions themselves, multiplies,
load-use and branch cycles, write-buffer waits). The plugin's causes are whole-run sums per instruction: each
instruction's fetch and data stalls go to the heavy frames in the proportion of its misses there
(model.out.heavy.misses against model.out.misses). Reads only files of RUN.
Round 2: "light" = the same for the other frames, "all" = for every frame of the run (per DS frame: with the lazy
path a stretch is delivered in one frame and built at its swap in another, so only "all" compares two designs)."""
import bisect
import collections
import os
import re
import sys

ENGINE = re.compile(r'^(geom_|gx_)|Gpu3D::|^Vertex::|^Matrix::|^Vector::|intersectionPlane|^geomMat')
MHZ = 396.0


def symbols(run):
    syms = []
    for l in open(os.path.join(run, 'symbols.txt')):
        p = l.split(None, 2)
        if len(p) == 3 and p[1] in 'tTwW':
            try:
                syms.append([int(p[0], 16), p[2].strip()])
            except ValueError:
                pass
    syms.sort()
    return [s[0] for s in syms], [s[1] for s in syms]


def table(path, cols):
    """pc -> the first cols numbers of each line after the header"""
    out = {}
    if not os.path.exists(path):
        return out
    for l in open(path).read().split('\n')[1:]:
        p = l.split()
        if len(p) > cols:
            out[int(p[0], 16)] = [int(v) for v in p[1:1 + cols]]
    return out


def main():
    run = sys.argv[1]
    nfun = int(sys.argv[2]) if len(sys.argv) > 2 else 16
    which = sys.argv[3] if len(sys.argv) > 3 else 'heavy'
    part = '' if which == 'all' else '.' + which
    starts, names = symbols(run)

    def fn(pc):
        k = bisect.bisect_right(starts, pc) - 1
        return names[k] if k >= 0 else '?'

    txt = open(os.path.join(run, 'model.out' + part)).read()
    head, pcs = txt.split('pcs', 1)
    rows = {l.split()[0]: l.split()[1:] for l in head.split('\n') if l.strip()}
    frames = len(rows['frame_insns'])
    miss_all = table(os.path.join(run, 'model.out.misses'), 2)
    miss_heavy = table(os.path.join(run, 'model.out' + part + '.misses'), 2)
    causes = table(os.path.join(run, 'model.out.causes'), 5)
    ins = collections.Counter()
    cyc = collections.Counter()
    ist = collections.Counter()
    dst = collections.Counter()
    nim = collections.Counter()
    ndm = collections.Counter()
    for l in pcs.split('\n'):
        p = l.split()
        if len(p) < 3:
            continue
        pc, n, cy = int(p[0], 16), int(p[1]), int(p[2])
        f = fn(pc)
        if not ENGINE.search(f):
            continue
        ins[f] += n
        cyc[f] += cy
        c = causes.get(pc)
        mh = miss_heavy.get(pc, [0, 0])
        ma = miss_all.get(pc, [0, 0])
        nim[f] += mh[0]
        ndm[f] += mh[1]
        if c:
            if ma[0]:
                ist[f] += c[0] * mh[0] / ma[0]
            if ma[1]:
                dst[f] += c[1] * mh[1] / ma[1]

    def line(name, f=None):
        keys = [f] if f else list(ins)
        i = sum(ins[k] for k in keys) / frames
        c = sum(cyc[k] for k in keys) / frames
        a = sum(ist[k] for k in keys) / frames
        d = sum(dst[k] for k in keys) / frames
        print('%10d %10d %7.2f | %8d %6.2f %7d | %8d %6.2f %7d | %6.2f  %s' % (
            i, c, c / MHZ / 1000, a, a / MHZ / 1000, sum(nim[k] for k in keys) / frames,
            d, d / MHZ / 1000, sum(ndm[k] for k in keys) / frames, (c - a - d) / MHZ / 1000, name))

    print('%s: %d %s frames; geometry per %s frame' % (run, frames, which, which if part else 'DS'))
    print('     insns     cycles      ms | fetch cy     ms  misses |  data cy     ms  misses | rest ms  function')
    line('geometry, all')
    for f, _ in cyc.most_common(nfun):
        line(f[:60], f)


if __name__ == '__main__':
    main()
