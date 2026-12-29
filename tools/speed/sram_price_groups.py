#!/usr/bin/env python3
"""perf/sram-rank: tools/speed/sram_price.py's per-page CSV summed into the SRAM uses and the candidates.
  python3 tools/speed/sram_price_groups.py PRICE.csv
Each row: its KB, ms a frame per run column (SRAM rows: lost if removed; SDRAM rows: given back if moved), and ms per
KB on the first column. A pattern row sums every page whose label matches; 'best N' rows take the N pages with the
largest first-column price."""
import csv, re, sys

rows = list(csv.DictReader(open(sys.argv[1])))
runs = [k for k in rows[0].keys() if k not in ('page', 'now') and not k.endswith('_mpf')]


def val(r, k):
    return float(r[k]) if r[k] else 0.0


GROUPS = [
    ('now', 'hot stretch pages 1-7 (level 1)', r'stretch pg0[1-7]$', None),
    ('now', 'hot stretch pages 8-12', r'stretch pg(0[89]|1[0-2])$', None),
    ('now', 'hot stretch pages 13-14', r'stretch pg1[34]$', None),
    ('now', 'hot stretch page 15', r'stretch pg15$', None),
    ('now', 'hot stretch page 16', r'stretch pg16$', None),
    ('now', 'ARM9 arena pages 1-2 (stubs copy, zone start; level 1)', r'jit9 pg0[12]$', None),
    ('now', 'ARM9 zone pages 3-6', r'jit9 pg0[3-6]$', None),
    ('now', 'ARM9 zone pages 7-10', r'jit9 pg(0[7-9]|10)$', None),
    ('now', 'ARM7 zone pages 1-4 (lent to the ARM9 key on)', r'jit7 pg0[1-4]$', None),
    ('now', 'ARM9 CPU state, first page', r'blk9\.banks pg0$', None),
    ('now', '3D engine first lines (gpu3D head)', r'core\.gpu2D\[1\] pg71$', None),
    ('now', 'scheduler (events, tasks, globalCycles)', r'core\.globalCycles pg0$', None),
    ('now', '3D rows block page 0 (depth rows 0-3)', r'core\.r3drows pg0$', None),
    ('now', 'sound unit first lines (Spu head)', r'core\.rtc pg0$', None),
    ('cand', '3D rows block page 1 (depth rows 3-5, trans)', r'core\.r3drows pg1$', None),
    ('cand', 'stack top page (OS stack; not the mover\'s)', r'stack 40800000$', None),
    ('cand', 'ARM9 CPU state page 2 (lookaside 1)', r'blk9\.la pg1$', None),
    ('cand', 'ARM9 lookaside pages 2-4', r'blk9\.la pg[234]$', None),
    ('cand', 'ARM7 CPU state page', r'blk7\.banks pg0$', None),
    ('cand', 'divider + DMA page', r'core\.dldi pg0$', None),
    ('cand', 'guest DTCM top page (game stack)', r'mem\.dataTcm pg4$', None),
    ('cand', 'ARM9 arena beyond the zone, best 4 pages', r'jit9 pg(1[1-9]|[2-9][0-9]|[0-9]{3})$', 4),
    ('cand', 'job ring ringB, all (194 KB)', r'(?:ringB|r3df_ringmem) pg', None),
    ('cand', 'job ring ringB, best 4 pages', r'(?:ringB|r3df_ringmem) pg', 4),
    ('cand', '3D lists (gpu3D past its head), all', r'core\.gpu3D pg', None),
    ('cand', '3D lists, best 4 pages', r'core\.gpu3D pg', 4),
    ('cand', '3D framebuffers + renderer (gpu3DRenderer), all', r'core\.gpu3DRenderer pg', None),
    ('cand', '3D framebuffers, best 4 pages (one fb band = 1 page)', r'core\.gpu3DRenderer pg', 4),
    ('cand', 'NSMB 2D fast state g2d_fstate page 0 (.bss)', r'g2d_fstate pg0$', None),
    ('cand', 'heap objects not named (texture arena etc.), best 4', r'other ', 4),
    ('cand', 'plain .text code pages, best 4 (needs a relink)', r'text ', 4),
]

print('%-58s %6s ' % ('use', 'KB') + ' '.join('%8s' % r for r in runs) + ' %9s' % ('ms/KB ' + runs[0]))
for kind, name, pat, best in GROUPS:
    sel = [r for r in rows if re.search(pat, r['page'])]
    if not sel:
        print('%-58s  (no pages)' % name)
        continue
    if best:
        sel = sorted(sel, key=lambda r: -val(r, runs[0]))[:best]
    kb = 4 * len(sel)
    tot = [sum(val(r, k) for r in sel) for k in runs]
    tag = 'SRAM ' if kind == 'now' else 'cand '
    print('%-58s %6d ' % (tag + name, kb) + ' '.join('%8.3f' % t for t in tot) + ' %9.4f' % (tot[0] / kb))
