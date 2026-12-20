#!/usr/bin/env python3
"""Compares two tools/speed/bench.sh tables (build/bench/LABEL.txt) and prints a Markdown table for a PR comment.

    ci/bench_compare.py BASE.txt PR.txt [--base-name NAME] [--pr-name NAME]

Per scene: host instructions per DS frame and the ARM926 model's ms per frame, before and after, and the change.
A scene whose model time grew by more than THRESHOLD percent (environment, default 1.0) is marked. The bench is
deterministic (instruction counts from qemu and the cache model, not wall time), so small changes are real.
"""
import argparse
import os
import sys

THRESHOLD = float(os.environ.get('THRESHOLD', '1.0'))


def read_table(path):
    rows = {}
    for line in open(path):
        f = line.split()
        # "scene frms host/frame ms@CPI msModel ..." (tools/speed/speed_report.py print_table)
        if len(f) >= 5 and f[1].isdigit():
            try:
                rows[f[0]] = (float(f[2]), float(f[4]))
            except ValueError:
                continue
    return rows


def pct(a, b):
    return 100.0 * (b - a) / a if a else 0.0


def main():
    ap = argparse.ArgumentParser(description='Compare two tools/speed/bench.sh tables.')
    ap.add_argument('base')
    ap.add_argument('pr')
    ap.add_argument('--base-name', default='base')
    ap.add_argument('--pr-name', default='PR')
    a = ap.parse_args()
    base_name, pr_name = a.base_name, a.pr_name
    base, pr = read_table(a.base), read_table(a.pr)
    if not base or not pr:
        sys.exit('bench_compare: no scene rows in %s' % (a.base if not base else a.pr))
    out = ['| scene | host/frame %s | host/frame %s | change | ms/frame %s | ms/frame %s | change |'
           % (base_name, pr_name, base_name, pr_name),
           '|---|---:|---:|---:|---:|---:|---:|']
    worse = []
    for scene in list(base) + [s for s in pr if s not in base]:
        if scene not in base or scene not in pr:
            b, p = base.get(scene), pr.get(scene)
            out.append('| %s | %s | %s | | %s | %s | |' % (
                scene, '%.0f' % b[0] if b else '-', '%.0f' % p[0] if p else '-',
                '%.1f' % b[1] if b else '-', '%.1f' % p[1] if p else '-'))
            continue
        (bi, bm), (pi, pm) = base[scene], pr[scene]
        dm = pct(bm, pm)
        mark = ' :warning:' if dm > THRESHOLD else ''
        if mark:
            worse.append(scene)
        out.append('| %s | %.0f | %.0f | %+.2f%% | %.1f | %.1f | %+.2f%%%s |'
                   % (scene, bi, pi, pct(bi, pi), bm, pm, dm, mark))
    print('\n'.join(out))
    print()
    if worse:
        print('Model time up by more than %.1f%% on: %s.' % (THRESHOLD, ', '.join(worse)))
    else:
        print('No scene\'s model time grew by more than %.1f%%.' % THRESHOLD)


if __name__ == '__main__':
    main()
