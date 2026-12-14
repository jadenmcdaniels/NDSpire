#!/usr/bin/env python3
"""The CPU track's bench table from a bench's run directories (FUNCS=40 runs): per scene the total, the interp
bucket in instructions and in model ms (the ARM926 cache model), the frame's and the interp bucket's I-cache and
D-cache read misses per frame, model cycles per instruction of the run loops, and host instructions per guest
instruction (bucket / guest; the ARM9 and ARM7 run loops / their CPU's guest instructions).
  python3 tools/cpu/interp_table.py RUNDIR [RUNDIR ...]     (RUNDIR = build/speed-arm/runs/LABEL)
With the M3c merged driver (interp_drive), ELF=FILE[,FILE per RUNDIR] (a copy of the benched build/arm-qemu/nds4nspire.elf)
splits it per CPU through its dispatch tables (body_split).
Guest instructions per frame: docs/CPU-M3-REPORT.md (exact-mode counts of the bench windows); GUEST=mkds:g9/g7,...
overrides them (slice mode)."""
import bisect, os, re, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr
GUEST = {'mkds': (192679, 43160), 'nsmb': (133298, 35607), 'platinum': (164743, 23909)}
if os.environ.get('GUEST'):
    for item in os.environ['GUEST'].split(','):
        n, v = item.split(':'); a, b = v.split('/'); GUEST[n] = (int(a), int(b))
RUN9 = ('interp_run9',)
RUN7 = ('interp_run7',)

def misses(run, syms, frames):
    """I and D read misses per frame of the interp bucket, from model.out.misses (per-pc totals of the run)"""
    p = os.path.join(run, 'model.out.misses')
    if not os.path.exists(p): return None, None
    addrs = [a for a, _ in syms]
    im = dm = 0
    for l in open(p):
        f = l.split()
        if len(f) < 3 or f[0] == 'pc': continue
        i = bisect.bisect_right(addrs, int(f[0], 16)) - 1
        if i >= 0 and sr.part(syms[i][1]) == 'interp':
            im += int(f[1]); dm += int(f[2])
    return im / frames, dm / frames

def body_split(elf, run, n):
    """M3c merged driver: interp_drive holds both CPUs' handler bodies. The two dispatch tables (p9_L / p7_L in the
    ELF) give every handler's entry address per body; each PC of interp_drive is charged to the body of the closest
    handler entry at or below it (the driver code before the first entry to neither). Returns per-frame
    (ARM9 instructions, ARM9 cycles, ARM7 instructions, ARM7 cycles)."""
    import subprocess
    nm = subprocess.run(['arm-none-eabi-nm', '-S', elf], capture_output=True, text=True).stdout.split('\n')
    tabs = {}; drive = None
    for l in nm:
        f = l.split()
        if len(f) == 4 and re.match(r'p[79]_L\.\d+$', f[3]): tabs[f[3][:2]] = (int(f[0], 16), int(f[1], 16))
        if len(f) == 4 and f[3] == 'interp_drive': drive = (int(f[0], 16), int(f[1], 16))
        if len(f) == 3 and f[2] == 'interp_drive' and not drive: drive = (int(f[0], 16), 0)
    entries = []
    for who, (a, sz) in tabs.items():
        out = subprocess.run(['arm-none-eabi-objdump', '-s', '--start-address=0x%x' % a, '--stop-address=0x%x' % (a + sz), elf],
                             capture_output=True, text=True).stdout
        words = []
        for l in out.split('\n'):
            m = re.match(r'\s*([0-9a-f]+) ((?:[0-9a-f]{8} ?){1,4})', l)
            if m: words += [int(w[6:8] + w[4:6] + w[2:4] + w[0:2], 16) for w in m.group(2).split()]
        entries += [(w, who) for w in words]
    entries = sorted(set(entries))
    ea = [e for e, _ in entries]
    rows, per_pc = sr.read_model(os.path.join(run, 'model.out'))
    acc = {'p9': [0, 0], 'p7': [0, 0]}
    lo = drive[0]; hi = drive[0] + (drive[1] or 1 << 20)
    for pc, cnt, cyc in per_pc:
        if not (lo <= pc < hi): continue
        i = bisect.bisect_right(ea, pc) - 1
        if i < 0: continue
        acc[entries[i][1]][0] += cnt; acc[entries[i][1]][1] += cyc
    return acc['p9'][0] / n, acc['p9'][1] / n, acc['p7'][0] / n, acc['p7'][1] / n

ELF = os.environ.get('ELF', '')
print('| scene | total | interp bucket | interp model ms (CPI-2.58 ms) | frame I / D-read misses | interp I / D-read misses | '
      'host/guest (bucket) | ARM9 loop per ARM9 insn (model CPI) | ARM7 loop per ARM7 insn (model CPI) | rest of bucket |')
print('|---|---|---|---|---|---|---|---|---|---|')
for rd in sys.argv[1:]:
    label = os.path.basename(rd.rstrip('/'))
    for name in ('mkds', 'nsmb', 'platinum'):
        run = os.path.join(rd, name)
        if not os.path.exists(os.path.join(run, 'model.out')): continue
        r = sr.analyze(run)
        n = r['n']
        b = r['parts']['interp'] / n
        bms = r['pcycles']['interp'] / n / (sr.MHZ * 1000)
        syms = sr.read_symbols(os.path.join(run, 'symbols.txt'))
        im, dm = misses(run, syms, n)
        g9, g7 = GUEST[name]
        def fn(prefixes):
            c = sum(v for k, v in r['funcs'].items() if k.startswith(prefixes)) / n
            cy = sum(v for k, v in r['fcycles'].items() if k.startswith(prefixes)) / n
            return c, (cy / c if c else 0)
        r9, c9 = fn(RUN9); r7, c7 = fn(RUN7)
        if ELF and 'interp_drive' in r['funcs']:
            elf = ELF.split(',')[sys.argv[1:].index(rd)] if ',' in ELF else ELF
            a9, y9, a7, y7 = body_split(elf, run, n)
            r9, c9, r7, c7 = a9, (y9 / a9 if a9 else 0), a7, (y7 / a7 if a7 else 0)
        st = r['stat']
        print('| %s %s | %s | %.2fM | %.1f (%.1f) | %.0fK / %.0fK | %.0fK / %.0fK | %.1f | %.1f (%.2f) | %.1f (%.2f) | %.2fM |' % (
            name, label, '{:,}'.format(int(round(r['ins_avg']))), b / 1e6, bms, sr.ms(b), st['imiss'] / n / 1e3, st['dmiss'] / n / 1e3,
            (im or 0) / 1e3, (dm or 0) / 1e3, b / (g9 + g7), r9 / g9, c9, r7 / g7 if r7 else 0, c7, (b - r9 - r7) / 1e6))
