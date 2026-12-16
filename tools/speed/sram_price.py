#!/usr/bin/env python3
"""perf/sram-rank: every 4 KB page's price in the on-chip SRAM, from calib-model runs made with the plugin's
pages=1,dlines=1,wpages=2 and the harness's memlog=1. Older wpages=1 runs include teardown.

  python3 tools/speed/sram_price.py ELF RUN... [--top N] [--csv FILE]

For each run, a page's misses and fill stall come from RUN/model.out.pages. A miss's cost from SDRAM and from the
SRAM is the run's own average (stall / misses over the pages that fill slow, and over those that fill fast: the
mover's pages, stall / miss under 60 cycles), instruction and data side apart. A page that fills fast is priced as
what removing it costs: misses x (slow - fast); a page that fills slow as what moving it gives: its stall - misses x
fast. Model ms a frame = cycles / frames / 396,000. Write-buffer and TLB effects are not in this price (a fill is
the only thing an SRAM page changes in the plugin, src/core/sram's TLB splits aside).

Pages are named by what lies there: the hot stretch's pages (nds_hot_begin + k x 4 KB, k = 1..16), each JIT arena's
pages from its start (jit9 / jit7: stubs' copy and zone first), the smallest heap object over the page (memlog's
mem: lines), else the ELF's data symbol over it, else the stack (0x407xxxxx) or 'other'."""
import bisect, collections, os, re, subprocess, sys

MHZ = 396000.0


TEXT_END = [0]


def elf_symbols(elf):
    sec = subprocess.run(['arm-none-eabi-readelf', '-SW', elf], capture_output=True, text=True).stdout
    for l in sec.split('\n'):
        m = re.search(r'\] \.text\s+PROGBITS\s+([0-9a-f]+) [0-9a-f]+ ([0-9a-f]+)', l)
        if m:
            TEXT_END[0] = int(m.group(1), 16) + int(m.group(2), 16)
    out = subprocess.run(['arm-none-eabi-nm', '-S', '-C', elf], capture_output=True, text=True).stdout
    syms = []
    for l in out.split('\n'):
        p = l.split(None, 3)
        if len(p) == 4 and len(p[1]) == 8 and p[3] not in ('nds_hot_begin', 'nds_hot_end'):
            a, n = int(p[0], 16), int(p[1], 16)
            if n >= 64 and a >= TEXT_END[0] and p[3] != 'arena_shim_heap':
                syms.append((a, n, p[3]))
        elif len(p) >= 3 and p[-1] in ('nds_hot_begin', 'nds_hot_end'):
            syms.append((int(p[0], 16), 0, p[-1]))
    return syms


def read_run(run):
    frames = None
    for l in open(os.path.join(run, 'model.out')):
        if l.startswith('frames '):
            frames = len(l.split()) - 1
            break
    pages = []
    for l in open(os.path.join(run, 'model.out.pages')):
        k, a, n, s = l.split()
        pages.append((k[0], int(a, 16), int(n), int(s)))
    objs, ar = [], {}
    for l in open(os.path.join(run, 'run.txt'), errors='replace'):
        m = re.match(r'mem: (\S+) ([0-9a-f]+) (\d+)', l)
        if m:
            objs.append((m.group(1), int(m.group(2), 16), int(m.group(3))))
    return frames, pages, objs


def label(kind, a, objs, syms, hot):
    if hot[0] <= a < hot[0] + 16 * 4096:
        return 'stretch pg%02d' % ((a - hot[0]) // 4096 + 1)
    if hot[0] + 16 * 4096 <= a < hot[1]:
        return 'stretch tail'
    if a < TEXT_END[0]:
        return 'text %x' % a
    at = {o[0]: (o[1], o[2]) for o in objs}
    for c, key in (('9', 'jit9.stubs'), ('7', 'jit7.zone')):
        if key in at:
            b = at[key][0]
            if b <= a < b + 0x200000:
                return 'jit%s pg%02d' % (c, (a - b) // 4096 + 1)
    best = None
    for name, b, sz in objs:
        if name.startswith('jit') or name == 'core' or name == 'blk.ctx':
            continue
        if b <= a + 4095 and a < b + sz and (best is None or sz < best[2]):
            best = (name, b, sz)
    if best:
        return '%s pg%d' % (best[0], (a - (best[1] & ~0xFFF)) >> 12)
    for name, b, sz in objs:
        if name in ('core', 'blk.ctx') and b <= a + 4095 and a < b + sz:
            return '%s pg%d' % (name, (a - (b & ~0xFFF)) >> 12)
    for b, sz, name in syms:
        if sz and b <= a + 4095 and a < b + sz:
            return '%s pg%d' % (name, (a - (b & ~0xFFF)) >> 12)
    if a >= 0x40000000:
        return 'stack %x' % a
    return 'other %x' % a


def main():
    args = sys.argv[1:]
    top, csv = 60, None
    if '--top' in args:
        i = args.index('--top'); top = int(args[i + 1]); del args[i:i + 2]
    if '--csv' in args:
        i = args.index('--csv'); csv = args[i + 1]; del args[i:i + 2]
    if len(args) < 2:
        sys.exit(__doc__)
    elf, runs = args[0], args[1:]
    syms = elf_symbols(elf)
    hb = [s[0] for s in syms if s[2] == 'nds_hot_begin'][0]
    he = [s[0] for s in syms if s[2] == 'nds_hot_end'][0]
    table = collections.defaultdict(dict)   # label -> run -> (ms, fast, kind, misses/frame)
    costs = {}
    for run in runs:
        frames, pages, objs = read_run(run)
        agg = {(k, f): [0, 0] for k in 'id' for f in (0, 1)}
        for k, a, n, s in pages:
            f = n and s / n < 60
            agg[(k, f)][0] += n; agg[(k, f)][1] += s
        cost = {(k, f): (agg[(k, f)][1] / agg[(k, f)][0] if agg[(k, f)][0] else 0) for k in 'id' for f in (0, 1)}
        costs[run] = cost
        for k, a, n, s in pages:
            if not n:
                continue
            f = s / n < 60
            if f:
                cyc = n * (cost[(k, False)] - cost[(k, True)])
            else:
                cyc = s - n * cost[(k, True)]
            lab = label(k, a, objs, syms, (hb, he))
            ms = cyc / frames / MHZ
            old = table[lab].get(run)
            if old:
                table[lab][run] = (old[0] + ms, old[1] or f, old[2] + k, old[3] + n / frames)
            else:
                table[lab][run] = (ms, f, k, n / frames)
    names = [os.path.basename(r.rstrip('/')) for r in runs]
    for run, nm in zip(runs, names):
        c = costs[run]
        print('%s: a miss costs I %.1f / %.1f, D %.1f / %.1f cycles (SDRAM / SRAM)' % (
            nm, c[('i', False)], c[('i', True)], c[('d', False)], c[('d', True)]))
    print('%-28s %4s ' % ('page', 'now') + ' '.join('%9s' % n for n in names) + '   (ms a frame: SRAM pages = lost '
          'if removed, others = given back if moved)')
    rows = []
    for lab, d in table.items():
        f = any(v[1] for v in d.values())
        rows.append((max(v[0] for v in d.values()), lab, f, d))
    rows.sort(key=lambda r: -r[0])
    cur = sorted([r for r in rows if r[2]], key=lambda r: r[1])
    cand = [r for r in rows if not r[2]][:top]
    for title, sel in (('in the SRAM now', cur), ('candidates (SDRAM now), by the largest price', cand)):
        print('-- ' + title)
        for mx, lab, f, d in sel:
            print('%-28s %4s ' % (lab, 'SRAM' if f else '') + ' '.join(
                '%9.3f' % d[r][0] if r in d else '%9s' % '-' for r in runs))
    if csv:
        with open(csv, 'w') as fo:
            fo.write('page,now,' + ','.join(names) + ',' + ','.join(n + '_mpf' for n in names) + '\n')
            for mx, lab, f, d in rows:
                fo.write('%s,%s,' % (lab, 'sram' if f else 'sdram') + ','.join(
                    '%.4f' % d[r][0] if r in d else '' for r in runs) + ',' + ','.join(
                    '%.1f' % d[r][3] if r in d else '' for r in runs) + '\n')


if __name__ == '__main__':
    main()
