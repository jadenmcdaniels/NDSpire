#!/usr/bin/env python3
"""M7 level 2: the on-chip SRAM's page budget (DEVNOTES "M7 ... level 2", FINDINGS Part 38), from the runs
tools/speed/sram_rank.sh makes (tools/speed/sram_scenes.txt: the four scenes with the zones at 16 / 4 pages and the
JIT's counts on, the plugin's pages=1, memlog=1).
  python3 tools/speed/sram_budget.py HOT.txt RUN...
HOT.txt is sram_hot.py's list (no --ld) over the same runs with a budget past the stretch (sram_rank.sh: 160 KB), so
its chunks past level 2's 16 show. Every candidate page is valued as model ms given back a frame with a miss filled
from the SRAM in 34 cycles instead of 118 (the calculator probe, FINDINGS Part 28: 3.51 times faster), per scene and
weighted to the scenes played most (a run named nsmb* 0.4; mkds*, plat*, intro* 0.2 each; several runs of one
game, turn=0 and turn=1 say, share its weight):
  - the hot stretch's 4 KB chunks in the ranking's order (level 1 maps 1-7, level 2 8-16);
  - each JIT arena's pages from its start: the stubs' copy, then the hot zone (ARM9: level 1 maps 1-2; ARM7);
  - the context's and the Core's pages, labelled by the smallest heap object holding the page (memlog): level 2's
    five are blk9.hot pg0 (the ARM9 CPU state's first page), core.gpu2D[1] pg71 (the 3D engine's first lines),
    core.globalCycles pg0 (the scheduler), core.r3drows pg0 (the 3D raster's rows block's first page, raster-mem) and
    the sound unit's first lines (integ/r4; labelled by the smallest object over that page, core.rtc pg0 in the model):
    src/core/cpu/interp_glue.cpp sram_regions2 makes them.
Level 2's best 26 pages, the stretch's chunks and each zone's pages only in order (a chunk or zone page maps only after
the ones before it), every split of the 26 tried; printed against the plan the code has (CURRENT below: stretch 9,
zone9 8, zone7 4 and the five data pages of interp_glue.cpp sram_regions2, found by address in each run's memlog and
labelled like the candidates; the ranking of 3293c47). A plan better by less than 1% of the weighted frame (the project's
noise rule for a gain; the runs' model ms) is noise and the plans stay ("plans: keep"); else ("plans: CHANGE") src/core/sram/sram.c's plans
(s2_pages, d2_pages, sram_zone_pages_l2), interp_glue.cpp sram_regions2 and CURRENT change with it."""
import collections, os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import speed_report as sr

SAVE = 118 - 34
WEIGHT = (('nsmb', 0.4), ('mkds', 0.2), ('plat', 0.2), ('intro', 0.2))
if len(sys.argv) < 3:
    sys.exit(__doc__)
hot, runs = sys.argv[1], sys.argv[2:]
names, games = [], []
for r in runs:
    b = os.path.basename(r.rstrip('/'))
    n = next((k for k, _ in WEIGHT if b.startswith(k)), None)
    if n is None or b in names:
        sys.exit('%s: runs of different names, each mkds*, nsmb*, plat* or intro*' % r)
    names.append(b); games.append(n)
W = {b: dict(WEIGHT)[n] / games.count(n) for b, n in zip(names, games)}
def wv(d): return sum(W[n] * d.get(n, 0) for n in names)

cand = []   # (kind, index, {scene: ms})
# the stretch's chunks: sram_hot.py's units in order, its ms (at the run's own fill - fastfill) per run, cut at 4 KB
chunks, cur, used = [], [0.0] * len(runs), 0
for l in open(hot).read().split('\n')[1:]:
    if not l.strip(): continue
    q = l.split(); s = (int(q[1]) + 7) & ~7; v = [float(x) for x in q[2:2 + len(runs)]]
    while used + s > 4096 and used > 0:
        f = (4096 - used) / s
        cur = [c + x * f for c, x in zip(cur, v)]
        chunks.append(cur); cur = [0.0] * len(runs); v = [x * (1 - f) for x in v]; s -= 4096 - used; used = 0
    cur = [c + x for c, x in zip(cur, v)]
    used += s
    if used >= 4096: chunks.append(cur); cur = [0.0] * len(runs); used = 0
if used: chunks.append(cur)
for k, c in enumerate(chunks): cand.append(('stretch', k + 1, dict(zip(names, c))))
# the arenas' pages and the data pages, from each run's misses per page and its heap objects
zone = {9: collections.defaultdict(dict), 7: collections.defaultdict(dict)}
code_labels = {}
data = collections.defaultdict(dict)
for nm, run in zip(names, runs):
    rows, _ = sr.read_model(os.path.join(run, 'model.out'))
    frames = len(rows['frames'])
    ms = lambda m: m * SAVE / frames / (sr.MHZ * 1000)
    ar, objs = {}, []
    for l in open(os.path.join(run, 'run.txt'), errors='replace'):
        m = re.match(r'mem: (\S+) ([0-9a-f]+) (\d+)', l)
        if not m: continue
        if m.group(1) in ('jit9.stubs', 'jit7.stubs'): ar[int(m.group(1)[3])] = int(m.group(2), 16)
        objs.append((m.group(1), int(m.group(2), 16), int(m.group(3))))
    if len(ar) != 2: sys.exit('%s: no mem: jit9.stubs / jit7.stubs lines (memlog=1, jit=1)' % run)
    pg = collections.Counter()
    for l in open(os.path.join(run, 'model.out.pages')):
        k, a, n, _ = l.split(); pg[int(a, 16)] += int(n)
    for c, base in ar.items():
        for p in range(16): zone[c][p + 1][nm] = ms(pg[base + p * 4096])
    def label_of(a):   # a page by the smallest heap object over it (memlog), and its index from that object's page
        best = None
        for oname, b, sz in objs:
            if oname.startswith('jit'): continue
            if b <= a + 4095 and a < b + sz and (best is None or sz < best[2]): best = (oname, b, sz)
        if best and (best[0].startswith('blk') or best[0].startswith('core')):
            return '%s pg%d' % (best[0], (a - (best[1] & ~0xFFF)) >> 12)
        return None
    for a, n in pg.items():
        if any(base <= a < base + 0x300000 for base in ar.values()): continue
        lab = label_of(a)
        if lab: data[lab][nm] = data[lab].get(nm, 0) + ms(n)
    # the code's five data pages by address (interp_glue.cpp sram_regions2: the page of each region's start), labelled
    # as the candidates are: a layout change moves the labels, not the pages
    at = {o[0]: (o[1], o[2]) for o in objs}
    def region_page(lo, hi):   # sram.c sram_region_page: the page holding the most of [lo, hi)
        best, most, a = lo & ~0xFFF, 0, lo & ~0xFFF
        while a < hi:
            n = min(a + 4096, hi) - max(a, lo)
            if n > most: best, most = a, n
            a += 4096
        return best
    def reg(k0, k1=None, ln=None):   # [k0's start, k1's end) or k0's start + ln (sram_regions2's regions)
        if k0 not in at or (k1 and k1 not in at): return None
        lo = at[k0][0]
        hi = at[k1][0] + at[k1][1] if k1 else lo + (ln if ln else at[k0][1])
        return label_of(region_page(lo, hi))
    # (raster-mem: the ARM9 state's first page, the 3D engine's, the scheduler's, the ARM7 state's and the 3D raster's
    # rows block's first page. Before it the list was the ARM9 state's first two pages, then the 3D engine's, the
    # scheduler's and the ARM7 state's: the divider's page came 20th of 19 and was never mapped; this list had named it
    # instead of the ARM9 state's second page)
    rows = at.get('core.r3drows')
    # (integ/r4: the default 0x1c6 gives up the ARM7 state's page for the sound unit's first lines, Spu's first 0x600
    # bytes: sramdata bit 256)
    code_pages = [reg('blk9.hot'), reg('core.gpu3D', ln=0x400), reg('core.events', 'core.globalCycles'),
                  label_of(rows[0]) if rows else None, reg('core.spu', ln=0x600)]
    code_labels.setdefault(nm, code_pages)
for c in (9, 7):
    for p in sorted(zone[c]): cand.append(('zone%d' % c, p, zone[c][p]))
for lab, d in data.items(): cand.append(('data', lab, d))

print('model ms given back a page a frame (a fill from SRAM 34 cycles), weighted (%s); runs %s'
      % (', '.join('%s %.2f' % (n, W[n]) for n in names), ' '.join(runs)))
for kind in ('stretch', 'zone9', 'zone7'):
    print(kind, ' '.join('%d:%.2f' % (c[1], wv(c[2])) for c in cand if c[0] == kind and c[1] <= 24))
top = sorted([c for c in cand if c[0] == 'data'], key=lambda c: -wv(c[2]))[:16]
print('data', '; '.join('%s %.2f (%s)' % (c[1], wv(c[2]), '/'.join('%.2f' % c[2].get(n, 0) for n in names)) for c in top))
l1 = [c for c in cand if (c[0] == 'stretch' and c[1] <= 7) or (c[0] == 'zone9' and c[1] <= 2)]
print('level 1 (stretch 1-7, ARM9 arena 1-2), per scene:', ' '.join('%s %.2f' % (n, sum(c[2].get(n, 0) for c in l1)) for n in names))
def plan_value(a, b, c, labs):
    """level 2 = the stretch's chunks 8..7+a, the ARM9 zone's pages 3..2+b, the ARM7 zone's 1..c and the data pages
    labs: its ms given back, weighted and per scene"""
    sel = [x for x in cand if (x[0] == 'stretch' and 8 <= x[1] < 8 + a) or (x[0] == 'zone9' and 3 <= x[1] < 3 + b)
           or (x[0] == 'zone7' and 1 <= x[1] <= c) or (x[0] == 'data' and x[1] in labs)]
    return wv_sum(sel), sel
def wv_sum(sel): return sum(wv(x[2]) for x in sel)
datas = sorted([c for c in cand if c[0] == 'data'], key=lambda c: -wv(c[2]))
nst = sum(c[0] == 'stretch' for c in cand) - 7
def best(max_stretch):
    """the best 26 pages with the chunks and zone pages in order (exact: every split of the 26 tried)"""
    top = None
    for a in range(0, min(nst, max_stretch) + 1):
        for b in range(0, 14 + 1):
            for c in range(0, 16 + 1):
                d = 26 - a - b - c
                if d < 0 or d > len(datas): continue
                v, sel = plan_value(a, b, c, [x[1] for x in datas[:d]])
                if top is None or v > top[0] + 1e-9: top = (v, a, b, c, d, sel)
    return top
# the plan in src/core/sram/sram.c (s2_pages: the stretch's 16 pages; sram_zone_pages_l2 { 10, 4 }) and
# interp_glue.cpp sram_regions2 (its five pages by the labels they get here)
CURRENT = (9, 8, 4, [l for l in code_labels[names[0]] if l])
if any(code_labels[n] != code_labels[names[0]] for n in names):
    print('note: the code\'s data pages are labelled differently in the runs:', code_labels)
cv, csel = plan_value(*CURRENT)
b16, ball = best(9), best(99)
def show(t): return 'stretch %d, zone9 %d, zone7 %d, data %d (%s)' % (t[1], t[2], t[3], t[4], ', '.join(x[1] for x in t[5] if x[0] == 'data'))
print('level 2 now (sram.c, interp_glue.cpp): stretch %d, zone9 %d, zone7 %d, data %s: %.2f ms weighted; per scene %s'
      % (CURRENT[0], CURRENT[1], CURRENT[2], ', '.join(CURRENT[3]), cv,
         ' '.join('%s %.2f' % (n, sum(x[2].get(n, 0) for x in csel)) for n in names)))
print('best with the stretch at 16 pages: %s: %.2f (%+.2f)' % (show(b16), b16[0], b16[0] - cv))
print('best with a longer stretch: %s: %.2f (%+.2f)' % (show(ball), ball[0], ball[0] - cv))
# the weighted frame (model ms, the runs' report.txt): a better plan by less than 1% of it is noise (the project rule
# for a gain), so the plans stay
frame = 0.0
for nm, run in zip(names, runs):
    m = re.search(r'cycles per frame = ([0-9.]+) ms', open(os.path.join(run, 'report.txt')).read())
    frame += W[nm] * float(m.group(1)) if m else 0.0
LIMIT = 0.01 * frame
print('plans: %s' % ('keep (the best gives back %.2f ms a weighted frame more: under 1%% of the weighted frame, %.2f ms)'
      % (ball[0] - cv, frame)
      if ball[0] - cv < LIMIT else 'CHANGE to the best above (sram.c s2_pages / d2_pages / '
      'sram_zone_pages_l2, interp_glue.cpp sram_regions2, sram_rank.sh BUDGET, tns_link\'s bound)'))
