#!/usr/bin/env python3
"""What the data still in normal memory would give back on-chip, per object and per 32-byte line (EXP-0116).

  python3 tools/speed/sram_objects.py [--top N] [--windows BYTES] [--obj REGEX] NAME=RUN[+RUN...] ...

Each NAME is a scene, its RUNs the same scene at several layouts (averaged). A run is made with the plugin's
pages=1,dlines=1,wpages=2 and the harness's memlog=1 (tools/speed/sram_price.py prices whole pages from the same files;
this one sees through a page to the lines in it, so data that is hot but spread thin shows up). A line is named by the
smallest heap object over it (memlog's mem: lines), else the ELF symbol at or before it, both from the run's own
files. Pages that fill fast (on-chip already) are left out. Price: read misses x (the run's own mean SDRAM fill - its
mean SRAM fill), ms a frame at 396 MHz. Stores, TLB walks and changed cache conflicts are not in it: a ceiling."""
import argparse, bisect, collections, os, re, sys

FIXED = re.compile(r'^(mem\.(ram|wram|vram|instrTcm|bios|gbaBios|wifi)|r3df\.arena|jit[79]|heap |blk\.codepages)')


def load(run):
    p = lambda n: os.path.join(run, n)
    syms = set()
    for l in open(p('symbols.txt'), errors='replace'):
        w = l.split(None, 2)
        if len(w) == 3 and re.fullmatch('[0-9a-f]{8}', w[0]):
            name = w[2].strip()
            if name[:2] not in ('$d', '$a', '$t'):
                syms.add((int(w[0], 16), name, w[1]))
    syms = sorted(syms)
    objs = [(int(m[3]), int(m[2], 16), m[1]) for l in open(p('run.txt'), errors='replace')
            for m in [re.match(r'mem: (\S+) ([0-9a-f]+) (\d+)', l)] if m]
    objs = sorted(set(objs))
    frames = next(len(l.split()) - 1 for l in open(p('model.out')) if l.startswith('frames '))
    fast, slow, quick = set(), [0, 0], [0, 0]
    for l in open(p('model.out.pages')):
        k, a, n, s = l.split()
        if k[0] == 'd' and int(n):
            t = quick if int(s) / int(n) < 60 else slow
            t[0] += int(n); t[1] += int(s)
            if t is quick:
                fast.add(int(a, 16))
    save = slow[1] / slow[0] - (quick[1] / quick[0] if quick[0] else 23)
    end = next((a for a, n, _ in syms if n == 'arena_shim_heap'), 1 << 32)
    return dict(syms=syms, keys=[s[0] for s in syms], objs=objs, frames=frames, fast=fast, ms=save / frames / 396000, heap=end,
                lines=[(int(a, 16), int(n)) for a, n in (l.split() for l in open(p('model.out.dlines')))])


def owner(r, a):
    for size, base, name in r['objs']:
        if base <= a < base + size:
            return name, a - base
    if a >= r['heap']:
        return 'heap %x' % (a >> 16), a & 0xffff
    i = bisect.bisect_right(r['keys'], a + 31) - 1
    return r['syms'][i][1], a - r['syms'][i][0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--top', type=int, default=45)
    ap.add_argument('--obj', help='list the lines of the objects that match')
    ap.add_argument('--csv', help='every object: name, bytes touched, ms per scene')
    ap.add_argument('scene', nargs='+')
    o = ap.parse_args()
    names, own, line, touched = [], collections.defaultdict(lambda: collections.defaultdict(float)), \
        collections.defaultdict(lambda: collections.defaultdict(float)), collections.defaultdict(set)
    for s in o.scene:
        name, runs = s.split('=', 1)
        names.append(name)
        runs = runs.split('+')
        for run in runs:
            r = load(run)
            print('%-18s %s: %d on-chip data pages in megabytes %s' % (name, run, len(r['fast']), ' '.join(
                '%x:%d' % kv for kv in sorted(collections.Counter(a >> 20 for a in r['fast']).items()))))
            for a, n in r['lines']:
                if a & ~0xfff in r['fast']:
                    continue
                nm, off = owner(r, a)
                v = n * r['ms'] / len(runs)
                own[nm][name] += v
                line[nm, off >> 5][name] += v
                touched[nm].add(off >> 5)
    mean = lambda d: sum(d[n] for n in names) / len(names)
    row = lambda d: ' '.join('%7.3f' % d[n] for n in names)
    print('\n%-46s %8s %s' % ('ms a frame if on-chip', 'touched', ' '.join('%7s' % n[:7] for n in names)))
    for title, sel in (('can move', lambda n: not FIXED.match(n)), ('guest memory, code arenas, other heap', FIXED.match)):
        t = collections.defaultdict(float)
        for nm, d in own.items():
            if sel(nm):
                for n in names:
                    t[n] += d[n]
        print('%-46s %8s %s' % ('ALL: ' + title, '', row(t)))
    for nm in sorted((n for n in own if not FIXED.match(n)), key=lambda n: -mean(own[n]))[:o.top]:
        print('%-46s %8d %s' % (nm[:46], len(touched[nm]) * 32, row(own[nm])))
    if o.obj:
        for (nm, l), d in sorted(line.items()):
            if re.search(o.obj, nm) and mean(d) >= 0.0005:
                print('%-40s +%06x %s' % (nm[:40], l * 32, row(d)))
    if o.csv:
        with open(o.csv, 'w') as f:
            f.write('object,offset,' + ','.join(names) + '\n')
            for (nm, l), d in sorted(line.items()):
                f.write('"%s",%d,%s\n' % (nm, l * 32, ','.join('%.6f' % d[n] for n in names)))


if __name__ == '__main__':
    main()
