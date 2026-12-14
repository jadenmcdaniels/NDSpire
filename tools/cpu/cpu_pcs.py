#!/usr/bin/env python3
"""Per-instruction counts of host functions in a drawing frame and in an idle frame (dec05, lane cpuprof).

    python3 tools/cpu/cpu_pcs.py RUN list=REGEX        every function matching: calls (executions of its first
                                                       instruction), instructions, cycles, misses a frame
    python3 tools/cpu/cpu_pcs.py RUN SYMBOL [SYMBOL..] the listing of each function: every instruction with its
                                                       executions, cycles, fetch misses and data misses a frame
RUN is a run directory made with fsplit=N (tools/cpu/cpu_ctx_run.sh or calc_speed.sh with TIMINGS ...,fsplit=N):
model.out.heavy / .light and their .misses files, symbols.txt, game_test (the ELF). The JIT's stubs run from their copy
at the start of the ARM9's arena (symbols.txt has both); a listing shows the copy's counts on the ELF's
disassembly. Needs arm-none-eabi-objdump on PATH.
"""
import bisect
import collections
import os
import re
import subprocess
import sys


def read_class(run, cls):
    pcs = {}
    seen = False
    nfr = 0
    for l in open(os.path.join(run, 'model.out.' + cls)):
        if seen:
            p = l.split()
            if len(p) == 3:
                pcs[int(p[0], 16)] = [int(p[1]), int(p[2]), 0, 0]
        elif l.startswith('frame_insns'):
            nfr = len(l.split()) - 1
        elif l.strip() == 'pcs':
            seen = True
    mp = os.path.join(run, 'model.out.' + cls + '.misses')
    if os.path.exists(mp):
        for l in open(mp):
            p = l.split()
            if len(p) >= 3 and p[0] != 'pc':
                try:
                    e = pcs.get(int(p[0], 16))
                except ValueError:
                    continue
                if e:
                    e[2], e[3] = int(p[1]), int(p[2])
    return pcs, nfr


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    run = sys.argv[1]
    syms = []
    for l in open(os.path.join(run, 'symbols.txt')):
        p = l.rstrip('\n').split(' ', 2)
        if len(p) == 3 and p[1] in 'tTwW':
            syms.append((int(p[0], 16), p[2]))
    syms.sort()
    addrs = [a for a, _ in syms]
    data = {c: read_class(run, c) for c in ('heavy', 'light')}
    for arg in sys.argv[2:]:
        if arg.startswith('list='):
            rx = re.compile(arg[5:])
            for cls in ('heavy', 'light'):
                pcs, nfr = data[cls]
                tot = collections.defaultdict(lambda: [0, 0, 0, 0, 0])
                for pc, v in pcs.items():
                    i = bisect.bisect_right(addrs, pc) - 1
                    if i < 0 or not rx.search(syms[i][1]):
                        continue
                    t = tot[syms[i][1]]
                    for j in range(4):
                        t[1 + j] += v[j]
                    if pc == syms[i][0]:
                        t[0] += v[0]
                print('\n== %s frame (%d frames): a frame' % ({'heavy': 'drawing', 'light': 'idle'}[cls], nfr))
                print('%-36s %9s %10s %10s %8s %8s %8s %9s %9s' % ('function', 'calls', 'insns', 'cycles', 'imiss', 'dmiss', 'ms', 'insn/call', 'cyc/call'))
                for name, t in sorted(tot.items(), key=lambda z: -z[1][2]):
                    c = t[0] / nfr
                    print('%-36s %9.1f %10.1f %10.1f %8.1f %8.1f %8.3f %9s %9s' % (
                        name[:36], c, t[1] / nfr, t[2] / nfr, t[3] / nfr, t[4] / nfr, t[2] / nfr / 396000.0,
                        '%.1f' % (t[1] / t[0]) if t[0] else '', '%.1f' % (t[2] / t[0]) if t[0] else ''))
            continue
        # a listing: the ELF's disassembly of the symbol, with the counts of every copy of it
        where = [a for a, n in syms if n == arg]
        if not where:
            print('no symbol ' + arg)
            continue
        elf = os.path.join(run, 'game_test')
        base = min(where)
        nxt = addrs[bisect.bisect_right(addrs, base)]
        out = subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', '--start-address=0x%x' % base,
                              '--stop-address=0x%x' % nxt, elf], capture_output=True, text=True).stdout
        print('\n== %s (%s), a frame: drawing: runs cycles imiss dmiss | idle: runs cycles imiss dmiss' % (arg, ' '.join('%08x' % a for a in where)))
        for l in out.split('\n'):
            m = re.match(r'^\s*([0-9a-f]+):\s+(.*)$', l)
            if not m:
                continue
            off = int(m.group(1), 16) - base
            cells = []
            for cls in ('heavy', 'light'):
                pcs, nfr = data[cls]
                v = [0, 0, 0, 0]
                for a in where:
                    e = pcs.get(a + off)
                    if e:
                        for j in range(4):
                            v[j] += e[j]
                cells.append('%9.1f %9.1f %7.1f %7.1f' % tuple(x / nfr for x in v))
            print('%5x: %s | %s  %s' % (off, cells[0], cells[1], m.group(2).expandtabs(8)[:60]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
