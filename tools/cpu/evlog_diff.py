#!/usr/bin/env python3
"""Compare two device event logs (headless evlog=FILE, PC builds; interp_glue.cpp) by the ORDER of events, not their
times: exact mode against slice mode. Per stream - the ARM9's I/O loads/stores and IRQ entries (9), the ARM7's (7),
the scheduler's tasks and IF changes (T) - the entries are compared without their time stamps; the first entry
where a stream differs is printed with the entries before it in both logs and its frame and time.
  python3 tools/cpu/evlog_diff.py A.log B.log [STREAMS] [--skip ADDR,...] [--ctx N]
STREAMS: any of 9 7 T (default 97T). --skip drops I/O addresses whose loads differ by timing alone (timers, VCOUNT);
--noloads compares stores and IRQ entries only (the path a program took), --noirq drops IRQ entries, IF changes and
the interrupt tasks.
Log lines: "F frame t" (frame start), "T task t", "IF9|IF7 irf t", "R9|R7 addr size value t" (a load whose value
differs from the last one that CPU read there), "W9|W7 addr size value t", "X9|X7 ie&if t" (IRQ entry)."""
import collections, sys
TASKS = ('UPDATE_RUN RESET_CYCLES CART9_WORD_READY CART7_WORD_READY DMA9_TRANSFER0 DMA9_TRANSFER1 DMA9_TRANSFER2 '
         'DMA9_TRANSFER3 DMA7_TRANSFER0 DMA7_TRANSFER1 DMA7_TRANSFER2 DMA7_TRANSFER3 NDS_SCANLINE256 NDS_SCANLINE355 '
         'GBA_SCANLINE240 GBA_SCANLINE308 GPU3D_COMMANDS ARM9_INTERRUPT ARM7_INTERRUPT NDS_SPU_SAMPLE GBA_SPU_SAMPLE '
         'TIMER9_OVERFLOW0 TIMER9_OVERFLOW1 TIMER9_OVERFLOW2 TIMER9_OVERFLOW3 TIMER7_OVERFLOW0 TIMER7_OVERFLOW1 '
         'TIMER7_OVERFLOW2 TIMER7_OVERFLOW3 WIFI_COUNT_MS WIFI_TRANS_REPLY WIFI_TRANS_ACK AES_UPDATE NDMA9_UPDATE '
         'NDMA7_UPDATE SDMMC_READ_BLOCK SDMMC_WRITE_BLOCK').split()
argv = sys.argv[1:]
skip, ctx, pos, noloads, noirq = set(), 8, [], 0, 0
i = 0
while i < len(argv):
    if argv[i] == '--skip': skip = {int(x, 16) for x in argv[i + 1].split(',')}; i += 2
    elif argv[i] == '--ctx': ctx = int(argv[i + 1]); i += 2
    elif argv[i] == '--noloads': noloads = 1; i += 1
    elif argv[i] == '--noirq': noirq = 1; i += 1
    else: pos.append(argv[i]); i += 1
streams = pos[2] if len(pos) > 2 else '97T'

def stream_of(k):
    if k[0] in 'RWX': return k[1]
    return 'T'

def entries(path, s):
    """(key, time, frame) of stream s"""
    frame = -1
    for l in open(path):
        f = l.split()
        if not f: continue
        if f[0] == 'F': frame = int(f[1]); continue
        if stream_of(f[0]) != s: continue
        if f[0][0] in 'RW' and int(f[1], 16) in skip: continue
        if noloads and f[0][0] == 'R': continue
        if noirq and (f[0][0] == 'X' or f[0][:2] == 'IF' or f[0] == 'T' and f[1] in ('17', '18')): continue
        if f[0] == 'T': f[1] = TASKS[int(f[1])] if int(f[1]) < len(TASKS) else f[1]
        yield ' '.join(f[:-1]), int(f[-1]), frame

for s in streams:
    a, b = entries(pos[0], s), entries(pos[1], s)
    ha, hb = collections.deque(maxlen=ctx), collections.deque(maxlen=ctx)
    n = 0
    while True:
        x, y = next(a, None), next(b, None)
        if x is None and y is None: print('stream %s: identical (%d entries)' % (s, n)); break
        if x is None or y is None or x[0] != y[0]:
            print('stream %s: first difference at entry %d' % (s, n))
            for name, h, e in ((pos[0], ha, x), (pos[1], hb, y)):
                print('  %s:' % name)
                for k, t, fr in h: print('      %-36s t=%-10d frame %d' % (k, t, fr))
                print('    > %-36s t=%-10d frame %d' % e if e else '    > (end)')
            break
        ha.append(x); hb.append(y); n += 1
