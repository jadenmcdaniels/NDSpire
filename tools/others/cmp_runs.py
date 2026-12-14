#!/usr/bin/env python3
"""Two runs of one binary side by side (dec05, lane `others`): host instructions and model ms a frame per subsystem
(or per function), frames only (the runs' heavy / light class directories of split_report.sh), sorted by B - A.

    python3 tools/others/cmp_runs.py RUN_A RUN_B [funcs=N]

Use it only for two runs of the same binary (another timing switch, another what-if): two builds differ by up to
1.27 ms a frame from code placement alone (FINDINGS "What moving code costs").
"""
import collections
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr  # noqa: E402


def load(run):
    pi, pc, fi, fc, n = collections.Counter(), collections.Counter(), collections.Counter(), collections.Counter(), 0
    for c in ('heavy', 'light'):
        d = os.path.join(run, c)
        if not os.path.exists(os.path.join(d, 'model.out')):
            continue
        r = sr.analyze(d)
        n += r['n']
        pi.update(r['parts'])
        pc.update(r['pcycles'])
        fi.update(r['funcs'])
        fc.update(r['fcycles'])
    if not n:
        sys.exit('%s has no heavy / light directories: run tools/speed/split_report.sh %s 250' % (run, run))
    return pi, pc, fi, fc, n


def main():
    a = [x for x in sys.argv[1:] if '=' not in x]
    opt = dict(x.split('=', 1) for x in sys.argv[1:] if '=' in x)
    if len(a) != 2:
        sys.exit(__doc__)
    ra, rb = load(a[0]), load(a[1])
    nf = int(opt.get('funcs', '0'))
    k = 2 if nf else 0
    rows = []
    for name in set(ra[k]) | set(rb[k]):
        ma, mb = ra[k + 1][name] / ra[4] / 396000.0, rb[k + 1][name] / rb[4] / 396000.0
        rows.append((mb - ma, name, ra[k][name] / ra[4], rb[k][name] / rb[4], ma, mb))
    rows.sort()
    if nf:
        rows = rows[:nf]
    print('A = %s (%d frames), B = %s (%d frames)' % (a[0], ra[4], a[1], rb[4]))
    print('%-34s %11s %11s %8s %8s %8s' % ('', 'insns A', 'insns B', 'ms A', 'ms B', 'B-A'))
    for d, name, ia, ib, ma, mb in rows:
        if not nf and abs(d) < 0.02:
            continue
        print('%-34s %11s %11s %8.2f %8.2f %8.2f' % (name[:34], '{:,.0f}'.format(ia), '{:,.0f}'.format(ib), ma, mb, d))
    ta, tb = sum(ra[1].values()) / ra[4] / 396000.0, sum(rb[1].values()) / rb[4] / 396000.0
    print('%-34s %11s %11s %8.2f %8.2f %8.2f' % ('TOTAL', '', '', ta, tb, tb - ta))


if __name__ == '__main__':
    main()
