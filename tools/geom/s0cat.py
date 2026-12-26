#!/usr/bin/env python3
"""dec06-geom stage 0: geometry's model time per DS frame by kind of work (one calc_speed.sh run made with
TIMINGS="$(cat tools/speed/present_timings.txt),fsplit=...,causes=1", e.g. tools/others/run.sh plain):

    python3 tools/geom/s0cat.py RUN [all|heavy|light]

Runs tools/geom/geomsplit.py RUN 400 PART and sums its function lines into the kinds below (the first pattern that
matches a function's name wins); prints instructions, cycles, ms, fetch and data stall ms per kind, and the
functions of each kind with their ms. Reads only files of RUN."""
import os
import re
import subprocess
import sys

KINDS = [
    ('skim (off-screen vertices passed over)', r'skim|geom_skim'),
    ('delivery: recording, CPU words, FIFO, IRQ, DL-cache', r'lazyRun|writeGxFifo|skipCommand|skipRun|gxIrqLevel|lazyEnd|lazyFlush|'
     r'writeGxStat|skipMatrix|runCommands|addEntry|gxDrain|Gpu3D::write|geomPlan|setSkip|ringToRec|recToRing|'
     r'materialiseIn|swapBuffers|snapTake|skipOne|readGxStat|readRamCount|directRun|directPass|directSkip|directCatch|'
     r'tryDlRef|dlCloseOpen|gxqClose|gxqMaybeOpen|dlBuild|dlSkipCmds'),
    ('tests and matrix reads in skip mode', r'skipTest|boxTestCmd|posTestCmd|vecTestCmd|readClipMtx|readVecMtx|mtxCatchUp|mtxApply'),
    ('matrix commands + clip rebuild', r'mtx[A-Z][a-zA-Z0-9]*Cmd|geomMatMul|geom_matmul|geom_clip_check|geomScaleRows|geomTransRow|Matrix::'),
    ('lighting (NORMAL, light terms)', r'normalCmd|geomNormalSlow|geom_c_normalCmd|lightOf|updateLightTerms|light[A-Z][a-z]*Cmd|difAmbCmd|speEmiCmd|shininessCmd|normalTexCoord'),
    ('vertex: transform, setup (addVertex)', r'addVertex|geom_c_addVertex|runVertexPairs|vtx[A-Z0-9a-z]*Cmd|texCoordCmd'),
    ('polygon: cull, inside test, W shift', r'addPolygon|geom_poly|geom_c_addPolygon|wsAdd|finishList'),
    ('clipping', r'clipPolygon|geomPolyClip|geom_clip_poly|intersection|GeomDiv32'),
    ('viewport transform (processVertices)', r'processVert|geomVertexSlow|geom_c_processVertices|geom_c_vertexSlow'),
    ('replay / direct command loop', r'Gpu3D::replay|geom_replay_hot|directFast|geom_c_directFast|snapRestore|materialiseOut'),
    ('other state commands', r'execCommandSlow|beginVtxsCmd|polygonAttr|texImageParam|viewportCmd|swapBuffersCmd'),
    ('other', r'.'),
]


def main():
    run = sys.argv[1]
    part = sys.argv[2] if len(sys.argv) > 2 else 'all'
    here = os.path.dirname(os.path.abspath(__file__))
    out = subprocess.run([sys.executable, os.path.join(here, 'geomsplit.py'), run, '400', part],
                         capture_output=True, text=True, check=True).stdout.split('\n')
    print(out[0])
    rows = []
    total = None
    for l in out[2:]:
        m = re.match(r'\s*(\d+)\s+(\d+)\s+([\d.]+) \|\s+(\d+)\s+([\d.]+)\s+(\d+) \|\s+(\d+)\s+([\d.]+)\s+(\d+) \|\s+([\d.]+)\s+(.*)$', l)
        if not m:
            continue
        v = [float(m.group(k)) for k in range(1, 11)]
        name = m.group(11)
        if name == 'geometry, all':
            total = v
            continue
        rows.append((name, v))
    acc = {k: [0.0] * 10 for k, _ in KINDS}
    members = {k: [] for k, _ in KINDS}
    for name, v in rows:
        for k, pat in KINDS:
            if re.search(pat, name):
                acc[k] = [a + b for a, b in zip(acc[k], v)]
                members[k].append((v[2], name))
                break
    print('%10s %10s %6s %6s %6s  %s' % ('insns', 'cycles', 'ms', 'fetch', 'data', 'kind'))
    for k, _ in sorted(KINDS, key=lambda kv: -acc[kv[0]][1]):
        a = acc[k]
        if not a[1]:
            continue
        print('%10d %10d %6.2f %6.2f %6.2f  %s' % (a[0], a[1], a[2], a[4], a[7], k))
        ms = sorted(members[k], reverse=True)
        print('%39s%s' % ('', ', '.join('%s %.2f' % (re.sub(r'\(.*', '', n).replace('Gpu3D::', ''), x) for x, n in ms[:8] if x >= 0.005)))
    if total:
        print('%10d %10d %6.2f %6.2f %6.2f  geometry, all' % (total[0], total[1], total[2], total[4], total[7]))


if __name__ == '__main__':
    main()
