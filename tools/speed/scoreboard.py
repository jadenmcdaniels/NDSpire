#!/usr/bin/env python3
"""The bench scoreboard (issue #12): one CSV row per scene and commit, in one frozen configuration, so how fast main is
today and how two commits compare can be read off directly (docs/BENCH.md "The scoreboard").

    scoreboard.py csv RUN...                  the rows of bench runs, without commit columns (bench.sh's LABEL.csv)
    scoreboard.py add CSV --config NAME --commit SHA --date TIME --setup FP RUN...
                                              add (or replace) the runs' rows for that commit in CSV; TIME is the
                                              commit's, in UTC as YYYY-MM-DDTHH:MM:SSZ (the commits are ordered by it)
    scoreboard.py show CSV [--config NAME] [[BASE] NEW]
                                              NEW's rows (default: the newest commit's) against BASE's (default: the
                                              commit benched before NEW on the same setup); commits as short SHAs.
                                              BASE and NEW are compared on the newest setup that has both
    scoreboard.py config FILE                 the frozen configuration's name, if FILE still matches its digest
    scoreboard.py digest FILE                 the digest to write into FILE's "# config:" line after a change

RUN is a run directory of tools/speed/calc_speed.sh (bench.sh: build/speed-arm/runs/LABEL/NAME): model.out, engine.
The columns, per DS frame over the timed frames:
    model_ms      mean ARM926 cache-model cycles in ms at MHZ (speed_report.py's msModel)
    model_ms_p95  the 95th percentile frame's model ms
    no_profile    the modules built without their profile (the source no longer matches the counters), if any
    host_insns    mean host ARM instructions (speed_report.py's host/frame)
    imiss, dmiss  I-cache misses, D-cache read misses (speed_report.py's detail report)
setup is a fingerprint of the bench machine's qemu, toolchain and ROMs (scoreboard.sh): rows of different setups are
not compared.
"""
import argparse
import csv
import hashlib
import os
import sys

MHZ = 396.0
CPI = 2.58
# The settings outside the scene lines that the numbers depend on; scoreboard.sh enforces them and the digest covers
# them, so changing one also needs a new config name
FIXED = ('ENGINE=core PGO=1 TIMINGS=fill=103,first=90,beat=2,rowread=15,rowgap=25,wrong=103,wrongfills=1,iline=1,entry=4,write=6,word=3,writeback=26,fastfill=19,ifastfill=23,tlb=1,tlbsec=10,tlbpage=110,tlbspage=24,tlbsdram=407,clockcost=80,repl=random,utlb=8,utlbsec=10,utlbpage=12 '
         'CPI=2.58 MHZ=396 LAYOUT_SEED=')
COLUMNS = ['config', 'commit', 'date', 'setup', 'scene', 'frames', 'model_ms', 'model_ms_p95', 'host_insns', 'imiss',
           'dmiss', 'no_profile']
METRICS = COLUMNS[5:]


def read_model_totals(path):
    """speed_report.read_model's rows, without the per-PC lines this needs none of"""
    rows = {}
    with open(path) as f:
        for line in f:
            p = line.split()
            if p == ['pcs']:
                break
            if p:
                rows[p[0]] = p[1:]
    return rows


def p95(values):
    s = sorted(values)
    return s[max(0, int(len(s) * 0.95) - 1)]   # as speed_report.py takes it


def run_row(run):
    """One scene's metrics from its run directory"""
    try:
        with open(os.path.join(run, 'engine')) as f:
            engine = f.read().strip()
    except OSError:
        engine = 'noods'
    try:
        with open(os.path.join(run, 'nopgo')) as f:   # (tools/speed/bench.sh; none: every module had its profile)
            nopgo = f.read().split()
    except OSError:
        nopgo = []
    rows = read_model_totals(os.path.join(run, 'model.out'))
    cycles = [int(x) for x in rows['frames']]
    insns = [int(x) for x in rows['frame_insns']]
    if not cycles or len(cycles) != len(insns):
        raise SystemExit('scoreboard: %s: no timed frames in model.out' % run)
    tot = rows['cycles']
    stat = dict(zip(tot[1::2], map(int, tot[2::2])))
    n = len(cycles)
    return {
        'scene': os.path.basename(run.rstrip('/')),
        'engine': engine,
        'frames': n,
        'model_ms': '%.2f' % (sum(cycles) / n / (MHZ * 1000)),
        'model_ms_p95': '%.2f' % (p95(cycles) / (MHZ * 1000)),
        'host_insns': '%d' % round(sum(insns) / n),
        'imiss': '%d' % round(stat['imiss'] / n),
        'dmiss': '%d' % round(stat['dmiss'] / n),
        'no_profile': ' '.join(sorted(nopgo)),
    }


def scene_lines(path):
    lines = []
    with open(path) as f:
        for line in f:
            if line.strip() and not line.lstrip().startswith('#'):
                lines.append(' '.join(line.split()))
    return lines


ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

TIMINGS_TXT = os.path.join(ROOT, 'tools', 'calib', 'measured_timings.txt')


def digest(path):
    """Of FIXED, the scene lines and the files their args= name (the key scripts, paths from the repository's root)"""
    h = hashlib.sha256()
    for line in [FIXED] + scene_lines(path):
        h.update(line.encode() + b'\n')
        for word in line.split()[4:]:
            if word.startswith('args='):
                try:
                    with open(os.path.join(ROOT, word[5:]), 'rb') as f:
                        h.update(f.read())
                except OSError:
                    raise SystemExit('scoreboard: %s: cannot read %s' % (path, word[5:]))
    return h.hexdigest()[:12]


def config_name(path):
    """(name, digest) from FILE's "# config: NAME DIGEST" line; exits if the scene lines no longer match it"""
    stated = None
    with open(path) as f:
        for line in f:
            p = line.split()
            if p[:2] == ['#', 'config:'] and len(p) == 4:
                stated = p[2], p[3]
    if not stated:
        raise SystemExit('scoreboard: %s has no "# config: NAME DIGEST" line' % path)
    actual = digest(path)
    if stated[1] != actual:
        raise SystemExit('scoreboard: %s changed since config %s was frozen (digest %s, stated %s): give it a new '
                         'name and this digest' % (path, stated[0], actual, stated[1]))
    with open(TIMINGS_TXT) as f:
        timings = f.read().strip()
    if ' TIMINGS=%s ' % timings not in FIXED:
        raise SystemExit('scoreboard: tools/calib/measured_timings.txt, which bench.sh takes, is not the timings config %s '
                         'was frozen with (FIXED in scoreboard.py): put them there and give the config a new name and '
                         'digest' % stated[0])
    return stated[0]


def read_csv(path):
    if not os.path.exists(path):
        return []
    with open(path, newline='') as f:
        r = csv.DictReader(f)
        if r.fieldnames != COLUMNS:
            raise SystemExit('scoreboard: %s: columns %s, expected %s' % (path, r.fieldnames, COLUMNS))
        return list(r)


def write_csv(path, rows):
    tmp = path + '.new'
    with open(tmp, 'w', newline='') as f:
        w = csv.DictWriter(f, COLUMNS, lineterminator='\n')
        w.writeheader()
        w.writerows(rows)
    os.replace(tmp, path)


def cmd_csv(a):
    w = csv.DictWriter(sys.stdout, ['scene'] + METRICS, extrasaction='ignore', lineterminator='\n')
    w.writeheader()
    for run in a.runs:
        w.writerow(run_row(run))


def cmd_add(a):
    new = []
    for run in a.runs:
        r = run_row(run)
        if r['engine'] != 'core':
            raise SystemExit('scoreboard: %s was benched with ENGINE=%s, not core' % (run, r['engine']))
        r.update(config=a.config, commit=a.commit, date=a.date, setup=a.setup)
        new.append({k: r[k] for k in COLUMNS})
    key = lambda r: (r['config'], r['commit'], r['setup'], r['scene'])   # noqa: E731
    replaced = {key(r) for r in new}
    rows = [r for r in read_csv(a.csv) if key(r) not in replaced]
    write_csv(a.csv, rows + new)


def benched(rows):
    """The (commit, setup) pairs in the commits' order: by commit time, then by place in the file"""
    first = {}
    for i, r in enumerate(rows):
        first.setdefault((r['commit'], r['setup']), (r['date'], i))
    return sorted(first, key=first.get)


def pct(base, new):
    b, n = float(base), float(new)
    return '%+.1f%%' % (100 * (n - b) / b) if b else '-'


def cmd_show(a):
    rows = read_csv(a.csv)
    configs = list(dict.fromkeys(r['config'] for r in rows))
    if not rows:
        raise SystemExit('scoreboard: %s has no rows yet (tools/speed/scoreboard.sh)' % a.csv)
    config = a.config or configs[-1]
    rows = [r for r in rows if r['config'] == config]
    if not rows:
        raise SystemExit('scoreboard: no rows of config %s (there are: %s)' % (config, ', '.join(configs)))
    order = benched(rows)

    def find(commit):
        hits = [k for k in order if k[0].startswith(commit) or commit.startswith(k[0])]
        if not hits:
            raise SystemExit('scoreboard: commit %s has no %s rows' % (commit, config))
        return hits
    if len(a.commits) > 2:
        raise SystemExit('scoreboard show: at most two commits, BASE NEW')
    news = find(a.commits[-1]) if a.commits else order[-1:]
    new = news[-1]
    if len(a.commits) == 2:
        # a commit can have rows of several setups: take the newest one that both have
        bases = find(a.commits[0])
        both = [(b, n) for n in reversed(news) for b in reversed(bases) if b[1] == n[1]]
        if not both:
            raise SystemExit('scoreboard: %s and %s were benched on different setups (%s; %s): not comparable'
                             % (bases[-1][0], new[0], ', '.join(b[1] for b in bases), ', '.join(n[1] for n in news)))
        base, new = both[0]
    else:
        before = [k for k in order[:order.index(new)] if k[1] == new[1]]
        base = before[-1] if before else None
    of = lambda k: {r['scene']: r for r in rows if (r['commit'], r['setup']) == k}   # noqa: E731
    nr = of(new)
    br = of(base) if base else {}
    day = lambda rs: next(iter(rs.values()))['date'][:10]   # noqa: E731
    print('scoreboard %s, setup %s: %s (%s)%s' % (config, new[1], new[0], day(nr),
                                                   ' against %s (%s)' % (base[0], day(br))
                                                   if base else ', the first commit benched'))
    print('%-12s %9s %9s %8s %12s %8s %8s   %s' % ('scene', 'model ms', 'p95 ms', 'change', 'host/frame', 'change',
                                                   'I-miss', 'D-miss' if not base else 'D-miss   (base model ms)'))
    for scene, r in nr.items():
        b = br.get(scene)
        print('%-12s %9s %9s %8s %12s %8s %8s %8s%s'
              % (scene, r['model_ms'], r['model_ms_p95'], pct(b['model_ms'], r['model_ms']) if b else '',
                 r['host_insns'], pct(b['host_insns'], r['host_insns']) if b else '', r['imiss'], r['dmiss'],
                 '   (%s)' % b['model_ms'] if b else ''))
    lost = lambda rs: {m for r in rs.values() for m in r['no_profile'].split()}   # noqa: E731
    if lost(nr):
        print('%s was built without the profile of: %s' % (new[0], ' '.join(sorted(lost(nr)))))
    if base and lost(nr) != lost(br):
        print('%s was built without the profile of: %s. Part of the change can be the profile, not the code '
              '(tools/pgo_cc.sh)' % (base[0], ' '.join(sorted(lost(br))) or 'none'))


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    sub = p.add_subparsers(dest='cmd', required=True)
    s = sub.add_parser('csv')
    s.add_argument('runs', nargs='+')
    s = sub.add_parser('add')
    s.add_argument('csv')
    for k in ('config', 'commit', 'date', 'setup'):
        s.add_argument('--' + k, required=True)
    s.add_argument('runs', nargs='+')
    s = sub.add_parser('show')
    s.add_argument('csv')
    s.add_argument('--config')
    s.add_argument('commits', nargs='*')
    s = sub.add_parser('config')
    s.add_argument('file')
    s = sub.add_parser('digest')
    s.add_argument('file')
    a = p.parse_args(argv)
    if a.cmd == 'csv':
        cmd_csv(a)
    elif a.cmd == 'add':
        cmd_add(a)
    elif a.cmd == 'show':
        cmd_show(a)
    elif a.cmd == 'config':
        print(config_name(a.file))
    else:
        print(digest(a.file))


if __name__ == '__main__':
    main()
