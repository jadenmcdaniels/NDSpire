#!/usr/bin/env python3
"""geom2: from bench run directories (tools/speed/bench.sh, report.txt), one line per run: host instructions and model
ms per DS frame, I-cache / D-cache read misses per frame, the geom bucket (instructions, model ms) and geometry with
Matrix::operator* (which the buckets count as "other").
    python3 tools/geom/gsum.py build/speed-arm/runs/LABEL/NAME ..."""
import sys, re, os
print('%-10s %11s %8s %8s %8s | %9s %7s | %9s %7s' % ('run', 'host/frame', 'model ms', 'I-miss', 'D-miss', 'geom', 'geom ms',
      '+Matrix', 'ms'))
for d in [a for a in sys.argv[1:] if os.path.isdir(a)]:
    t = open(os.path.join(d, 'report.txt')).read()
    host = int(re.search(r'mean (\d+)', t).group(1))
    m = re.search(r'cycles per frame = ([\d.]+) ms.*?per frame (\d+) I-cache misses, (\d+) D-cache read misses', t)
    g = re.search(r'^\s+geom\s+(\d+)\s+[\d.]+%\s+[\d.]+ ms\s+([\d.]+) ms', t, re.M)
    mx = re.search(r'^\s+(\d+)\s+[\d.]+%\s+([\d.]+)\s+\S+\s+Matrix::operator\*', t, re.M)
    gi, gm = (int(g.group(1)), float(g.group(2))) if g else (0, 0.0)
    mi, mc = (int(mx.group(1)), float(mx.group(2))) if mx else (0, 0.0)
    print('%-10s %11d %8.1f %8d %8d | %9d %7.1f | %9d %7.1f' % (os.path.basename(d.rstrip('/')), host, float(m.group(1)),
          int(m.group(2)), int(m.group(3)), gi, gm, gi + mi, gm + mi * mc / 396e3))
