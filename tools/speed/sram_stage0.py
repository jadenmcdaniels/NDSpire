#!/usr/bin/env python3
"""Model-only pricing of on-chip SRAM pages (EXP-0116): finished bench runs again, with other pages on-chip.

  python3 tools/speed/sram_stage0.py [-j JOBS] [--elf PROGRAM[,PROGRAM...]] [--args "WORD..."] [--plugin OPTS] OUT VARIANT[,VARIANT...] RUN...

Each RUN is a finished tools/speed/bench.sh run (ENGINE=core, pages=1,dlines=1,wpages=2, memlog=1). It runs again in
OUT/VARIANT/... from its own saved state, with its own program, arguments and timings, plus the variant's pages marked
as SRAM in the ARM926 plugin (fast=) and their megabytes split into pages (tlbsplit=). Nothing in the program
changes. VARIANT `as-is` marks nothing: with --elf the runs are another program's (one a RUN's seed, by the RUN's -sN), from
the same state and against the same pictures: a quick look at a change; the bench has the last word. The pictures must hash as the RUN's, which the PC referee checked. Prints model ms a frame against the RUN."""
import argparse, concurrent.futures, os, re, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sram_objects

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
QEMU = os.environ.get('QEMU', os.path.expanduser('~/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm'))
P = 4096
# name: (pages as (object, first byte, bytes), harness arguments)
JOBS = ('r3df_ringmem', 0x7B40)     # r3df_raster.c: scan_mem overlays r3df_ringmem, its jobs[512] start here
VARIANTS = {
    'as-is': ([], []),
    'jobs6': ([JOBS + (6 * P,)], []),
    'jobs13': ([('r3df_ringmem', 0, 13 * P)], []),
    'g2d': ([('g2d_strip', 0, 0x880), ('g2d_fstate', 0x7400, 0xA00), ('g2d_fstate', 0xA400, 0x800)], []),
    'stack-off': ([], ['sramdata=0x1c6']),
    'gpu3d-off': ([], ['sramdata=0x5c4']),   # the 3D engine's page, alone in its megabyte: what it gives after its walks
    'stack2': ([('core.r3drows', 0x3000, P)], []),   # the core stack's second 4 KB (its top page is on-chip already)
    'jobs9+g2d': ([JOBS + (8 * P,), ('g2d_strip', 0, 0x880), ('g2d_fstate', 0x7400, 0xA00),
                   ('g2d_fstate', 0xA400, 0x800)], []),
}


def find(r, name):
    for _, base, n in r['objs']:
        if n == name:
            return base
    return next(a for a, n, _ in r['syms'] if n == name)


def frames(run):
    return next([int(x) for x in l.split()[1:]] for l in open(os.path.join(run, 'model.out')) if l.startswith('frames '))


def hashes(run):
    return re.findall(r'^frame \d+ top=\S+ bottom=\S+', open(os.path.join(run, 'run.txt'), errors='replace').read(), re.M)


def program(run):
    """the program this run is made with: --elf's for the RUN's seed, else the RUN's own"""
    m = re.search(r'-s(\d+)$', os.path.basename(os.path.dirname(run)))
    return os.path.join(run, 'game_test') if not ELF else ELF[int(m[1]) if m and len(ELF) > 1 else 0]


def nm(elf):
    return subprocess.run(['arm-none-eabi-nm', '-S', '-C', elf], capture_output=True, text=True).stdout


def one(out, variant, run):
    r = sram_objects.load(run)
    if ELF and variant != 'as-is':
        sys.exit('--elf: only the variant as-is')   # (the page addresses are the RUN's program's)
    want, extra = VARIANTS[variant]
    pages = sorted({a for name, off, n in want for b in [find(r, name) + off] for a in range(b & -P, b + n, P)} - r['fast'])
    d = os.path.join(os.path.abspath(out), variant, os.path.basename(os.path.dirname(run)), os.path.basename(run))
    os.makedirs(d, exist_ok=True)
    elf = program(run)
    for f in ('game_test', 'boot.state', 'rom.nds', 'symbols.txt'):
        if os.path.lexists(os.path.join(d, f)):
            os.remove(os.path.join(d, f))
        if f != 'symbols.txt':
            os.symlink(os.path.realpath(elf if f == 'game_test' else os.path.join(run, f)), os.path.join(d, f))
    names = nm(elf)
    open(os.path.join(d, 'symbols.txt'), 'w').write(''.join(
        '%s %s %s\n' % (w[0], w[-2], w[-1]) for w in (re.sub(r'^([0-9a-f]+) [0-9a-f]+ ', r'\1 ', l).split(None, 2)
                                                    for l in names.split('\n')) if len(w) == 3))
    if os.path.lexists(os.path.join(d, 'r')):
        os.remove(os.path.join(d, 'r'))
    os.symlink(ROOT, os.path.join(d, 'r'))
    args = open(os.path.join(run, 'args.guest')).read().split('\n')
    open(os.path.join(d, 'args.guest'), 'w').write('\n'.join([a for a in args if a] + extra + EXTRA) + '\n')
    sym = {w[2]: int(w[0], 16) for w in (re.sub(r'^([0-9a-f]+) [0-9a-f]+ ', r'\1 ', l).split(None, 2)
                                         for l in names.split('\n')) if len(w) == 3}
    size = int(names.split(' arena_shim_heap')[0].split('\n')[-1].split()[1], 16)
    timings = open(os.path.join(ROOT, 'tools/calib/measured_timings.txt')).read().strip()
    heap = sym['arena_shim_heap']
    plug = [os.path.join(ROOT, 'build/speed/arm926.so'), 'mark=%x' % sym['timing_frame_mark'],
            'out=' + os.path.join(d, 'model.out'), timings,
            'jitlo=%x,jithi=%x,inval=%x,fastmark=%x' % (heap, heap + size, sym['jit_write_code'], sym['sram_model_mark'])]
    plug += ['fast=%x-%x' % (a, a + P) for a in pages]
    plug += PLUGIN + ['tlbalt=32:%x:%s40000000' % (heap, ''.join('%x:' % (heap + b) for b in BLOCKS))]
    own = {a >> 20 for a in r['fast']}
    for mb in sorted({a >> 20 for a in pages}):
        if mb not in own:   # (a megabyte the mover maps itself is split by its own marks; its other chunks stay 64 KB)
            plug.append('tlbsplit=%x:%x' % (mb, sum({1 << (a >> 16 & 15) for a in pages if a >> 20 == mb})))
    n = str(FR[os.path.basename(run)])
    cmd = [os.path.join(ROOT, 'tools/speed/qemu_guest.sh'), QEMU, '-cpu', 'arm926', '-plugin', ','.join(plug), '--',
           './game_test', 'rom.nds', n, 'args=args.guest']
    with open(os.path.join(d, 'run.txt'), 'w') as f:
        rc = subprocess.run(cmd, cwd=d, stdout=f, stderr=subprocess.STDOUT).returncode
    if rc or hashes(d) != hashes(run) or not hashes(d):
        return variant, run, len(pages), None, None
    a, b = frames(run), frames(d)
    open(os.path.join(d, 'ms.txt'), 'w').write('%.4f %.4f\n' % (sum(b) / len(b) / 396000, placed(d)))
    return variant, run, len(pages), sum(a) / len(a) / 396000, sum(b) / len(b) / 396000


def placed(run):
    """what the mean over 32 other placements of image, Core and heap adds to a frame (ms): which of the main TLB's sets
    pages share is an accident of qemu's addresses (arm926.c tlbalt)"""
    w = next((l.split() for l in open(os.path.join(run, 'model.out')) if l.startswith('tlbalt ')), None)
    return (int(w[4]) - int(w[2])) / len(frames(run)) / 396000 if w else 0.0


BLOCKS = 0x100000, 0xA40000, 0xFE0000   # (in the heap: the texture arena; the Core with its tail; the rest; the JIT's arenas)
ELF, EXTRA, PLUGIN, FR = [], [], [], {}
for l in open(os.path.join(ROOT, 'tools/speed/games.txt')):
    w = l.split()
    if len(w) > 3 and w[0][0] != '#':
        FR[w[0]] = FR[w[0] + '-t1'] = int(w[2])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('-j', type=int, default=10)
    ap.add_argument('--elf')
    ap.add_argument('--args', default='')
    ap.add_argument('--plugin', default='')
    ap.add_argument('out')
    ap.add_argument('variants')
    ap.add_argument('runs', nargs='+')
    o = ap.parse_args()
    ELF.extend(os.path.abspath(e) for e in (o.elf or '').split(',') if e)
    EXTRA.extend(o.args.split())
    PLUGIN.extend(x for x in o.plugin.split(',') if x)
    jobs = [(v, r.rstrip('/')) for v in o.variants.split(',') for r in o.runs]   # (results print in this order)
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(o.j) as ex:
        for v, run, n, a, b in ex.map(lambda j: one(o.out, *j), jobs):
            tag = '%-10s %-34s %2d pages' % (v, '/'.join(run.split('/')[-2:]), n)
            if a is None:
                bad = 1
                print(tag, 'FAILED or other pictures', flush=True)
            else:
                print('%s  %8.3f -> %8.3f  %+.3f ms' % (tag, a, b, b - a), flush=True)
    sys.exit(bad)


if __name__ == '__main__':
    main()
