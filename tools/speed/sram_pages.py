#!/usr/bin/env python3
"""M7 sram1: the cache-miss ranking by 4 KB page, the unit gpSP's mover remaps onto the on-chip SRAM (DEVNOTES "M7
on-chip SRAM", FINDINGS Part 28). Reads one bench run made with the plugin's pages=1,dlines=1 and the runner's
memlog=1 (TIMINGS=...,pages=1,dlines=1 and memlog=1 on the scene line):
  python3 tools/speed/sram_pages.py RUN [N]          (RUN = build/speed-arm/runs/LABEL/SCENE; N rows, default 40)
Prints, per DS frame:
  1. the N pages with the most misses as they lie in this build (instruction and data read misses, what is in each
     page, the model ms a move to SRAM would give back: misses x (fill - fastfill) cycles, fastfill = fill / 4), and
     the sum for the best 9 and the best 36 pages (level 1 / level 1 + 2);
  2. the same with the image's code regrouped: functions by misses per byte packed into 4 KB pages (what a hot
     section in link order would hold), static data objects likewise, heap pages and JIT arena pages as they are;
  3. the share of each kind (image code, JIT arenas, heap data, static data) in all misses.
The estimate ignores the bus waits a fill also saves or causes and every layout effect; the model runs of each move
are the measurement (DEVNOTES)."""
import bisect, collections, os, re, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import speed_report as sr

run = sys.argv[1]
N = int(sys.argv[2]) if len(sys.argv) > 2 else 40
rows, per_pc = sr.read_model(os.path.join(run, 'model.out'))
frames = len(rows['frames'])
fill = int(rows['model'][1])
fast = int(rows['fast'][1]) if 'fast' in rows else fill // 4
SAVE = fill - fast
def ms(misses): return misses * SAVE / frames / (sr.MHZ * 1000)

ipage, dpage = collections.Counter(), collections.Counter()
for l in open(os.path.join(run, 'model.out.pages')):
    k, a, n, _ = l.split()
    (ipage if k == 'ipage' else dpage)[int(a, 16)] += int(n)
dline = collections.Counter()
p = os.path.join(run, 'model.out.dlines')
if os.path.exists(p):
    for l in open(p):
        a, n = l.split()
        dline[int(a, 16)] += int(n)
imiss_pc = collections.Counter()
for l in open(os.path.join(run, 'model.out.misses')):
    q = l.split()
    if q[0] == 'pc': continue
    imiss_pc[int(q[0], 16)] += int(q[1])

# symbols with sizes (the ELF), the JIT arenas' names (symbols.txt, jit_syms.py), the heap objects (run.txt mem:)
elf = os.path.join(run, 'game_test')
text, data = [], []
for l in subprocess.run(['arm-none-eabi-nm', '-S', '-n', '-C', elf], capture_output=True, text=True).stdout.split('\n'):
    q = l.split(' ', 3)
    if len(q) == 4 and re.match('^[0-9a-f]+$', q[1]):
        a, sz, t, n = int(q[0], 16), int(q[1], 16), q[2], q[3]
        if t in 'tTwW': text.append((a, sz, n))
        elif t in 'bBdDrR' and sz and n != 'arena_shim_heap': data.append((a, sz, 'static ' + n))
text.sort(); data.sort()
heap = []
arenas = []
for l in open(os.path.join(run, 'run.txt'), errors='replace'):
    m = re.match(r'mem: (\S+) ([0-9a-f]+) (\d+)', l)
    if m:
        n, a, sz = m.group(1), int(m.group(2), 16), int(m.group(3))
        if re.match(r'jit[79]\.(stubs|arena)$', n): arenas.append((a, sz, n))
        else: heap.append((a, sz, n))
heap.sort(key=lambda o: (o[0], -o[1]))
ta = [t[0] for t in text]

def in_arena(a):
    for b, sz, n in arenas:
        if b <= a < b + sz: return n, a - b
    return None
def text_fn(a):
    i = bisect.bisect_right(ta, a) - 1
    if i >= 0 and a < text[i][0] + max(text[i][1], 4): return text[i][2]
    return None
OBJS = sorted(heap + data)
OSTART = [o[0] for o in OBJS]
_cache = {}
def data_obj(a):
    """the smallest heap object or static symbol holding a (objects nest: the Core holds its members)"""
    if a in _cache: return _cache[a]
    best = None
    i = bisect.bisect_right(OSTART, a) - 1
    k = 0
    while i >= 0 and k < 400:
        o = OBJS[i]
        if o[0] <= a < o[0] + o[1] and (best is None or o[1] < best[1]): best = o
        i -= 1; k += 1
    _cache[a] = best
    return best

def page_what(pg):
    """what the page holds, by the misses in it"""
    ar = in_arena(pg)
    if ar: return '%s +%dK' % (ar[0], ar[1] >> 10)
    fn = collections.Counter()
    for pc, n in imiss_pc.items():
        if pg <= pc < pg + 4096: fn[text_fn(pc) or '?'] += n
    ob = collections.Counter()
    for a, n in dline.items():
        if pg <= a < pg + 4096:
            o = data_obj(a)
            ob[o[2] if o else '?'] += n
    parts = [f for f, _ in fn.most_common(3)] + [o for o, _ in ob.most_common(3)]
    return ', '.join(x[:48] for x in parts)

SECT = {}
for l in subprocess.run(['arm-none-eabi-readelf', '-SW', elf], capture_output=True, text=True).stdout.split('\n'):
    m = re.match(r'\s*\[\s*\d+\]\s+(\S+)\s+\S+\s+([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)', l)
    if m: SECT[m.group(1)] = (int(m.group(2), 16), int(m.group(2), 16) + int(m.group(3), 16))
HEAP = None
for a, sz, n in text:
    if n == 'arena_shim_heap': HEAP = (a, a + sz)
def kind(pg):
    if in_arena(pg): return 'jit'
    if HEAP and HEAP[0] <= pg < HEAP[1]: return 'heap'
    for k, names in (('code', ('.text',)), ('static', ('.rodata', '.data', '.bss'))):
        for n in names:
            if n in SECT and SECT[n][0] <= pg + 4095 and pg < SECT[n][1]: return k
    return 'stack' if pg >= 0x40000000 else '?'

pages = set(ipage) | set(dpage)
tot = collections.Counter()
for pg in pages: tot[kind(pg)] += ipage[pg] + dpage[pg]
allm = sum(ipage.values()) + sum(dpage.values())
print('%s: %d frames, fill %d, fastfill %d: a miss moved gives back %d cycles' % (run, frames, fill, fast, SAVE))
print('misses a frame: %.0f instruction, %.0f data read; by kind: %s' % (
    sum(ipage.values()) / frames, sum(dpage.values()) / frames,
    ', '.join('%s %.0f (%.0f%%)' % (k, v / frames, 100.0 * v / allm) for k, v in tot.most_common())))

rank = sorted(pages, key=lambda pg: -(ipage[pg] + dpage[pg]))
print('\n1. pages as they lie (per frame)')
print('  #  page      kind    I-miss  D-miss  ms back  cum ms  what')
cum = 0.0
for i, pg in enumerate(rank[:N]):
    m = ipage[pg] + dpage[pg]
    cum += ms(m)
    print('%3d  %08x  %-6s %7.0f %7.0f %8.2f %7.2f  %s' % (i + 1, pg, kind(pg), ipage[pg] / frames, dpage[pg] / frames,
                                                          ms(m), cum, page_what(pg)))
def best(n, ranked): return sum(ms(ipage[pg] + dpage[pg]) for pg in ranked[:n])
print('  best 9 pages: %.2f ms, best 36: %.2f ms, all %d pages with a miss: %.2f ms' % (best(9, rank), best(36, rank),
      len(rank), best(len(rank), rank)))

# 2. regrouped: image functions by I-misses per byte, static data symbols by D-misses per byte, packed into pages
fmiss = collections.Counter()
for pc, n in imiss_pc.items():
    if in_arena(pc): continue
    f = text_fn(pc)
    if f: fmiss[f] += n
fsize = {}
for a, sz, n in text: fsize[n] = max(fsize.get(n, 0), sz or 4)
smiss = collections.Counter()
ssize = {}
for a, n in dline.items():
    o = data_obj(a)
    if o and o[2].startswith('static'): smiss[o[2]] += n; ssize[o[2]] = o[1]
def pack(miss, size, budget_pages):
    """greedy by misses per byte into budget_pages x 4 KB; returns [(page misses, [names])]"""
    items = sorted((n for n in miss if size.get(n, 0) > 0 and size[n] <= 4096),
                   key=lambda n: -miss[n] / size[n])
    out, cur, used, names = [], 0, 0, []
    for n in items:
        if used + size[n] > 4096:
            out.append((cur, names)); cur, used, names = 0, 0, []
            if len(out) == budget_pages: break
        cur += miss[n]; used += size[n]; names.append(n)
    if names and len(out) < budget_pages: out.append((cur, names))
    return out
units = []
for m, names in pack(fmiss, fsize, 36): units.append((m, 'hot code: ' + ', '.join(x[:40] for x in names[:4]) +
                                                       (' +%d more' % (len(names) - 4) if len(names) > 4 else '')))
for m, names in pack(smiss, ssize, 36): units.append((m, 'hot static data: ' + ', '.join(x[7:47] for x in names[:4])))
for pg in pages:
    k = kind(pg)
    if k in ('jit', 'heap', 'stack'): units.append((ipage[pg] + dpage[pg], '%s page %08x: %s' % (k, pg, page_what(pg))))
units.sort(key=lambda u: -u[0])
print('\n2. regrouped (image code and static data packed by misses per byte; heap and arena pages as they lie)')
cum = 0.0
for i, (m, what) in enumerate(units[:N]):
    cum += ms(m)
    print('%3d  %7.0f misses %6.2f ms  cum %6.2f  %s' % (i + 1, m / frames, ms(m), cum, what[:150]))
print('  best 9 units: %.2f ms, best 36: %.2f ms' % (sum(ms(u[0]) for u in units[:9]), sum(ms(u[0]) for u in units[:36])))
fm = sum(fmiss.values())
print('  image code: %.0f I-misses a frame in %d functions (%.0f KB); packed: 9 pages %.0f, 36 pages %.0f misses' % (
    fm / frames, len(fmiss), sum(fsize.get(n, 0) for n in fmiss) / 1024.0,
    sum(m for m, _ in pack(fmiss, fsize, 9)) / frames, sum(m for m, _ in pack(fmiss, fsize, 36)) / frames))
