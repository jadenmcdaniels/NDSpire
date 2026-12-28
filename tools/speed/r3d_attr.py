#!/usr/bin/env python3
"""Where the 3D rasteriser's model cycles go, from one calc_speed.sh run made with the plugin's causes=1
(TIMINGS="$(cat tools/speed/present_timings.txt),pages=1,dlines=1,causes=1").

    r3d_attr.py RUN_DIR [--frames N] [--all] [--lines] [--pc SYMBOL...]

Per function of the 3draster bucket (tools/speed/buckets.txt): instructions, cycles, and the cycles split into
  base   pipeline cycles (instructions, taken branches, load-use, LDM/STM, multiplies)
  ifetch instruction-fetch misses (the line fill and its wait for the bus), with the miss count
  dread  data read misses (the same), with the miss count
  wbuf   cycles stalled on a full write buffer, with the store-miss count
all divided by N (default: the run's frame count, so the numbers are per DS frame like report.txt).
--pc lists the instructions of the named functions that miss (what a load reads or a store writes is then read off
the disassembly: RUN_DIR/game_test).
The data side by region comes from model.out.dlines / .slines (32-byte lines) and the ELF's data symbols: ring line
blocks split into colour / depth / attributes by offset."""
import bisect
import collections
import os
import re
import subprocess
import sys


def main():
    args = sys.argv[1:]
    run = args[0]
    frames = None
    want_pc = []
    show_all = False
    line_store = False
    i = 1
    while i < len(args):
        if args[i] == '--frames':
            frames = float(args[i + 1]); i += 2
        elif args[i] == '--all':
            show_all = True; i += 1
        elif args[i] == '--lines':
            line_store = True; i += 1
        elif args[i] == '--pc':
            want_pc = args[i + 1:]; i = len(args)
        else:
            i += 1
    here = os.path.dirname(os.path.abspath(__file__))
    buckets = []
    for l in open(os.path.join(here, 'buckets.txt')):
        p = l.split(None, 2)
        if len(p) == 3 and not l.startswith('#'):
            buckets.append((p[1], re.compile(p[2].strip())))

    def bucket(name):
        for b, rx in buckets:
            if rx.search(name):
                return b
        return 'other'

    elf = os.path.join(run, 'game_test')
    nm = subprocess.run(['arm-none-eabi-nm', '-S', '-C', elf], capture_output=True, text=True).stdout
    # (the qemu builds' .bss is executable, the JIT arenas live there: nm prints its objects as 't'; code is what lies
    # in .text)
    tlo = thi = 0
    for l in subprocess.run(['arm-none-eabi-readelf', '-S', '-W', elf], capture_output=True, text=True).stdout.split('\n'):
        m = re.search(r'\] \.text\s+PROGBITS\s+([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)', l)
        if m:
            tlo = int(m.group(1), 16); thi = tlo + int(m.group(2), 16)
    text, data = [], []
    for l in nm.split('\n'):
        p = l.split(None, 3)
        if len(p) == 4 and re.fullmatch(r'[0-9a-f]{8}', p[1] or ''):
            a, s, t, n = int(p[0], 16), int(p[1], 16), p[2], p[3]
            (text if tlo <= a < thi else data).append((a, s, n))
    text.sort(); data.sort()
    tstart = [t[0] for t in text]; dstart = [d[0] for d in data]

    def fn_of(pc):
        k = bisect.bisect_right(tstart, pc) - 1
        if k >= 0 and pc < text[k][0] + max(text[k][1], 4):
            return text[k][2]
        return '?'

    def data_of(a):
        k = bisect.bisect_right(dstart, a) - 1
        if k >= 0 and a < data[k][0] + data[k][1]:
            return data[k][2], a - data[k][0]
        return None, 0

    lines = open(os.path.join(run, 'model.out')).read().split('\n')
    end = lines.index('pcs')
    rows = {l.split()[0]: l.split()[1:] for l in lines[:end] if l.strip()}
    if frames is None:
        frames = float(len(rows['frames']))
    F = collections.defaultdict(lambda: [0] * 9)   # insns cycles istall dstall wstall imiss dmiss smiss fwait
    per_pc = {}
    for l in lines[end + 1:]:
        p = l.split()
        if len(p) == 3:
            pc = int(p[0], 16)
            f = F[fn_of(pc)]
            f[0] += int(p[1]); f[1] += int(p[2])
            per_pc[pc] = [int(p[1]), int(p[2]), 0, 0, 0, 0, 0, 0, 0]
    for l in open(os.path.join(run, 'model.out.causes')).read().split('\n')[1:]:
        p = l.split()
        if len(p) == 6:
            pc = int(p[0], 16)
            f = F[fn_of(pc)]
            f[2] += int(p[1]); f[3] += int(p[2]); f[7] += int(p[3]); f[4] += int(p[4]); f[8] += int(p[5])
            if pc in per_pc:
                q = per_pc[pc]; q[2] += int(p[1]); q[3] += int(p[2]); q[7] += int(p[3]); q[4] += int(p[4]); q[8] += int(p[5])
    for l in open(os.path.join(run, 'model.out.misses')).read().split('\n')[1:]:
        p = l.split()
        if len(p) == 4:
            pc = int(p[0], 16)
            f = F[fn_of(pc)]
            f[5] += int(p[1]); f[6] += int(p[2])
            if pc in per_pc:
                per_pc[pc][5] += int(p[1]); per_pc[pc][6] += int(p[2])

    def row(name, f):
        base = f[1] - f[2] - f[3] - f[4]
        return '%9d %9d %9d | %8d %6d | %8d %6d | %8d %7d | %7d  %s' % (
            f[0] / frames, f[1] / frames, base / frames, f[2] / frames, f[5] / frames, f[3] / frames, f[6] / frames,
            f[4] / frames, f[7] / frames, f[8] / frames, name)

    print('per frame (/ %g):' % frames)
    print('%9s %9s %9s | %8s %6s | %8s %6s | %8s %7s | %7s  %s' % ('insns', 'cycles', 'base', 'ifetch', 'imiss',
          'dread', 'dmiss', 'wbuf', 'smiss', 'buswait', 'function'))
    tot = [0] * 9
    by_b = collections.defaultdict(lambda: [0] * 9)
    for name, f in F.items():
        b = bucket(name)
        for k in range(9):
            by_b[b][k] += f[k]
    names = [n for n in F if show_all or bucket(n) == '3draster']
    for name in sorted(names, key=lambda n: -F[n][1]):
        f = F[name]
        if f[1] / frames < 500:
            continue
        print(row(name, f))
    for k in range(9):
        tot[k] = by_b['3draster'][k]
    print(row('== 3draster total', tot))
    print()
    for b in sorted(by_b, key=lambda b: -by_b[b][1]):
        print(row('[' + b + ']', by_b[b]))

    # the data side by region
    def regions(path):
        acc = collections.Counter()
        if not os.path.exists(path):
            return acc
        for l in open(path):
            p = l.split()
            if len(p) != 2:
                continue
            a, n = int(p[0], 16), int(p[1])
            name, off = data_of(a)
            if name in ('ringB', 'r3df_ringmem'):
                o = off % 3104
                name = 'ringB.col' if o < 1024 else 'ringB.dep' if o < 2048 else 'ringB.att' if o < 3072 else 'ringB.pad'
                # r3d5: a pass in line mode draws in slot 0 and keeps its span records in slots 2.. (--lines)
                if line_store:
                    name = ('ring0.' + name[6:]) if off < 3104 else 'ring1' if off < 6208 else 'ring.records' if off < 6208 + 131072 else 'ring.materials+luts'
            elif name == 'arena_shim_heap':
                name = 'heap %08x' % (a & ~0xFFFFF)
            elif name is None:
                name = '? %08x' % (a & ~0xFFFFF)
            acc[name] += n
        return acc
    for title, fn in (('data read misses', 'model.out.dlines'), ('store misses', 'model.out.slines')):
        acc = regions(os.path.join(run, fn))
        if not acc:
            continue
        print('\n%s by region, per frame (whole program):' % title)
        for name, n in acc.most_common(28):
            print('%9.0f  %s' % (n / frames, name))

    if want_pc:
        dis = ''.join(subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', '--disassemble=' + s, elf],
                                     capture_output=True, text=True).stdout for s in want_pc)
        print('\nper instruction, per frame: insns cycles | ifetch dread wbuf | imiss dmiss smiss')
        for l in dis.split('\n'):
            m = re.match(r'\s*([0-9a-f]+):\s*(.*)', l)
            if not m:
                if l.endswith('>:'):
                    print(l)
                continue
            q = per_pc.get(int(m.group(1), 16))
            if not q:
                continue
            print('%8d %8d | %7d %7d %7d | %6d %6d %6d  %s' % (q[0] / frames, q[1] / frames, q[2] / frames, q[3] / frames,
                  q[4] / frames, q[5] / frames, q[6] / frames, q[7] / frames, l.strip()))


if __name__ == '__main__':
    main()
