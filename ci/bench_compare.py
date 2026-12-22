#!/usr/bin/env python3
"""Compares two tools/speed/bench.sh tables (build/bench/LABEL.txt) and prints a Markdown table for a PR comment.

    ci/bench_compare.py BASE.txt PR.txt [--base-name NAME] [--pr-name NAME] [--engine NAME]

Per scene: host instructions per DS frame and the ARM926 model's ms per frame, before and after, and the change.
A scene whose model time grew by more than THRESHOLD percent (environment, default 1.0) is marked. The bench is
deterministic (instruction counts from qemu and the cache model, not wall time), but code placement alone moves model
ms: each scene's change is judged against its noise band (tools/speed/noise.txt, tools/speed/noise_band.sh; issue
#11), and only a change beyond it counts as faster or slower. The bands hold for the engine they were measured with
(bench.sh's ENGINE): tables of another engine are not judged. --engine names the engine of a table that does not
state its own (one from before bench.sh's tables did).
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools', 'speed'))
from speed_report import bands_for, differ, nopgo_note, pair_engines, verdict  # noqa: E402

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
    ap.add_argument('--engine')
    a = ap.parse_args()
    base_name, pr_name = a.base_name, a.pr_name
    base, pr = read_table(a.base), read_table(a.pr)
    if not base or not pr:
        sys.exit('bench_compare: no scene rows in %s' % (a.base if not base else a.pr))
    engines = pair_engines(a.base, a.pr, a.engine)
    apart = {scene: pair for scene, pair in engines.items() if differ(pair)}
    for pair in dict.fromkeys(apart.values()):
        print('Not compared%s: %s was benched as %s and %s as %s (tools/speed/shipped.txt), so a difference would not be '
              'the change\'s.\n' % ('' if len(apart) == len(engines) else ' (%s)' % ', '.join(
                  s for s in apart if apart[s] == pair), base_name, pair[0], pr_name, pair[1]))
    if apart and len(apart) == len(engines):
        print('%s alone:\n' % pr_name)
        print('| scene | host/frame | ms/frame |\n|---|---:|---:|')
        for scene, (insns, ms) in pr.items():
            print('| %s | %.0f | %.2f |' % (scene, insns, ms))
        return
    judged = {scene: bands_for(pair) for scene, pair in engines.items() if scene not in apart}
    bands = {scene: b[scene] for scene, (b, _) in judged.items() if scene in b}
    why = next((w for _, w in judged.values() if w), None)
    out = ['| scene | host/frame %s | host/frame %s | change | ms/frame %s | ms/frame %s | change | noise band |'
           % (base_name, pr_name, base_name, pr_name),
           '|---|---:|---:|---:|---:|---:|---:|---|']
    worse, faster, slower, unbanded = [], [], [], []
    for scene in list(base) + [s for s in pr if s not in base]:
        if scene not in base or scene not in pr:
            b, p = base.get(scene), pr.get(scene)
            out.append('| %s | %s | %s | | %s | %s | | |' % (
                scene, '%.0f' % b[0] if b else '-', '%.0f' % p[0] if p else '-',
                '%.2f' % b[1] if b else '-', '%.2f' % p[1] if p else '-'))
            continue
        (bi, bm), (pi, pm) = base[scene], pr[scene]
        if scene in apart:
            out.append('| %s | %.0f | %.0f | | %.2f | %.2f | | not compared |' % (scene, bi, pi, bm, pm))
            continue
        dm = pct(bm, pm)
        mark = ' :warning:' if dm > THRESHOLD else ''
        if mark:
            worse.append(scene)
        band = bands[scene][1] if scene in bands else None
        v = verdict(dm, band)
        {'faster': faster, 'slower': slower, 'no band': unbanded}.get(v, []).append(scene)
        out.append('| %s | %.0f | %.0f | %+.2f%% | %.2f | %.2f | %+.2f%%%s | %s |'
                   % (scene, bi, pi, pct(bi, pi), bm, pm, dm, mark,
                      '-' if band is None else '&plusmn;%.2f%%: %s' % (band, v)))
    print('\n'.join(out))
    print()
    if worse:
        print('Model time up by more than %.1f%% on: %s.' % (THRESHOLD, ', '.join(worse)))
    else:
        print('No scene\'s model time grew by more than %.1f%%.' % THRESHOLD)
    print()
    note = nopgo_note(a.base, a.pr)
    if note:
        print('%s%s.\n' % (note[0].upper(), note[1:]))
    if bands:
        print('Beyond the layout noise band (tools/speed/noise.txt): faster on %s; slower on %s. Changes inside a '
              'scene\'s band can be code placement alone.' % (', '.join(faster) or 'none', ', '.join(slower) or 'none'))
        if unbanded:
            print()
            print('No band measured, so not judged: %s.' % ', '.join(unbanded))
    elif why:
        print('%s%s. A small change can be code placement alone.' % (why[0].upper(), why[1:]))
    else:
        print('No noise bands measured (tools/speed/noise_band.sh): a small change can be code placement alone.')


if __name__ == '__main__':
    main()
