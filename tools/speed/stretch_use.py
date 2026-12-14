#!/usr/bin/env python3
"""perf/layout: where the code's bytes go, from calibration-model runs (the plugin's per-PC counts, model.out "pcs").
For every function of the image: bytes linked, bytes executed in any of the runs, bytes executed every frame (an
instruction run at least once a frame on average in some run), I-cache misses a frame, and which region it lies in
(the SRAM hot stretch nds_hot_begin..nds_hot_end, the warm groups up to the first plain .text function, plain .text,
the cold block nds_cold_begin..nds_cold_end).
  python3 tools/speed/stretch_use.py [--region stretch|warm|plain|cold|all] [--top N] [--csv] [--summary]
                                     [--unexec FUNC] [--ld ORDERING] RUN...
  python3 tools/speed/stretch_use.py --summary RUN...          one line per region
  python3 tools/speed/stretch_use.py --unexec FUNC RUN...       FUNC's never-executed address ranges (for addr2line)
All runs must be of the same ELF (their game_test files are compared). ARM code only (4-byte instructions; the core is
built -marm). JIT arenas and stubs' copies are heap memory: not counted here."""
import bisect, collections, hashlib, os, re, subprocess, sys

def nm(elf):
    out = subprocess.run(['arm-none-eabi-nm', '-S', '-n', elf], capture_output=True, text=True).stdout
    funcs, syms = [], {}
    for l in out.split('\n'):
        q = l.split(' ', 3)
        if len(q) == 4 and re.match('^[0-9a-f]+$', q[1]):
            if q[2] in 'tTwW':
                funcs.append((int(q[0], 16), int(q[1], 16), q[3]))
        elif len(q) == 3:
            syms[q[2]] = int(q[0], 16)
        if len(q) == 4:
            syms[q[3]] = int(q[0], 16)
    # functions inside .text only (a symbol typed as code with a size past the section is not code)
    lo = hi = 0
    for l in subprocess.run(['arm-none-eabi-objdump', '-h', elf], capture_output=True, text=True).stdout.split('\n'):
        q = l.split()
        if len(q) > 3 and q[1] == '.text':
            lo = int(q[3], 16); hi = lo + int(q[2], 16)
    funcs = [f for f in funcs if lo <= f[0] and f[0] + f[1] <= hi]
    funcs.sort()
    return funcs, syms

def pools(elf):
    """Addresses of 4-byte words in literal pools / data inside .text ($d mapping symbols up to the next $a/$t)."""
    out = subprocess.run(['arm-none-eabi-nm', '-n', '--special-syms', elf], capture_output=True, text=True).stdout
    marks = []
    for l in out.split('\n'):
        q = l.split()
        if len(q) == 3 and q[2] in ('$a', '$d', '$t') or (len(q) == 3 and q[2].startswith(('$a.', '$d.', '$t.'))):
            marks.append((int(q[0], 16), q[2][1]))
    marks.sort()
    return marks

def read_pcs(run):
    frames, pcs = 0, {}
    with open(os.path.join(run, 'model.out')) as f:
        on = False
        for l in f:
            if not on:
                if l.startswith('frames '):
                    frames = len(l.split()) - 1
                elif l.startswith('frame_insns '):
                    frames = len(l.split()) - 1
                elif l.strip() == 'pcs':
                    on = True
                continue
            q = l.split()
            if len(q) == 3:
                pcs[int(q[0], 16)] = int(q[1])
    return frames, pcs

def read_miss(run):
    miss = {}
    p = os.path.join(run, 'model.out.misses')
    if os.path.exists(p):
        for l in open(p):
            q = l.split()
            if q and q[0] != 'pc':
                miss[int(q[0], 16)] = int(q[1])
    return miss

def main(argv):
    region, top, csv, summary, unexec = 'stretch', 0, False, False, None
    ldfile = None
    while argv and argv[0].startswith('--'):
        o = argv.pop(0)
        if o == '--region': region = argv.pop(0)
        elif o == '--top': top = int(argv.pop(0))
        elif o == '--csv': csv = True
        elif o == '--summary': summary = True
        elif o == '--unexec': unexec = argv.pop(0)
        elif o == '--ld': ldfile = argv.pop(0)
        else: sys.exit(__doc__)
    runs = argv
    if not runs: sys.exit(__doc__)
    elf = os.path.join(runs[0], 'game_test')
    h0 = hashlib.sha256(open(elf, 'rb').read()).hexdigest()
    for r in runs[1:]:
        if hashlib.sha256(open(os.path.join(r, 'game_test'), 'rb').read()).hexdigest() != h0:
            sys.exit('runs are of different ELFs: %s' % r)
    funcs, syms = nm(elf)
    hb, he = syms['nds_hot_begin'], syms['nds_hot_end']
    cb, ce = syms.get('nds_cold_begin', 1 << 40), syms.get('nds_cold_end', 1 << 40)
    # the warm groups: from the stretch's end to the first function of plain .text, which the ordering file does not name;
    # found as the end of the last warm group's function (hot_sections.ld's four-space lines)
    # (--ld FILE: the ordering file the runs' ELF was linked with, when it is not the tree's)
    ld = ldfile or os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'src', 'core', 'sram',
                                'hot_sections.ld')
    warm_names = set(re.findall(r'^    \*\(\.text\.([A-Za-z0-9_.$]+)\)', open(ld).read(), re.M))
    we = he
    for a, s, n in funcs:
        if n in warm_names and a >= he and a + s > we and a < cb:
            we = a + s
    def where(a):
        if hb <= a < he: return 'stretch'
        if he <= a < we: return 'warm'
        if cb <= a < ce: return 'cold'
        return 'plain'
    starts = [f[0] for f in funcs]
    marks = pools(elf)
    mpos = [m[0] for m in marks]
    def pool_bytes(a, sz):
        # bytes of [a, a+sz) covered by $d ranges
        i = bisect.bisect_right(mpos, a) - 1
        n, pc = 0, a
        kind = marks[i][1] if i >= 0 else 'a'
        j = i + 1
        while pc < a + sz:
            nxt = min(marks[j][0] if j < len(marks) else a + sz, a + sz)
            if kind == 'd': n += nxt - pc
            pc = nxt
            if j < len(marks) and marks[j][0] <= pc:
                kind = marks[j][1]; j += 1
        return n
    data = []
    for r in runs:
        fr, pcs = read_pcs(r)
        data.append((fr, pcs, read_miss(r)))
    rows = {}
    for (a, s, n) in funcs:
        if s == 0: continue
        rows[(a, n)] = {'addr': a, 'size': s, 'name': n, 'reg': where(a), 'ex': set(), 'hot': set(), 'imiss': 0.0,
                        'insn': 0.0, 'pool': pool_bytes(a, s)}
    keyof = {}
    for (a, s, n) in funcs:
        if s: keyof[a] = (a, n)
    def func_of(pc):
        i = bisect.bisect_right(starts, pc) - 1
        while i >= 0:
            a, s, n = funcs[i]
            if s and a <= pc < a + s: return keyof[a]
            if a + max(s, 4) <= pc and s: return None
            i -= 1
        return None
    cache = {}
    nr = len(runs)
    for fr, pcs, miss in data:
        for pc, n in pcs.items():
            k = cache.get(pc, 0)
            if k == 0:
                k = cache[pc] = func_of(pc)
            if k is None: continue
            row = rows[k]
            row['ex'].add(pc)
            if fr and n >= fr: row['hot'].add(pc)
            row['insn'] += n / max(fr, 1) / nr
        for pc, m in miss.items():
            k = cache.get(pc, 0)
            if k == 0:
                k = cache[pc] = func_of(pc)
            if k is None: continue
            rows[k]['imiss'] += m / max(fr, 1) / nr
    if unexec:
        for row in rows.values():
            if row['name'] != unexec: continue
            a, s = row['addr'], row['size']
            runs_ = []
            pc = a
            while pc < a + s:
                if pc not in row['ex']:
                    st = pc
                    while pc < a + s and pc not in row['ex']: pc += 4
                    runs_.append((st, pc))
                else:
                    pc += 4
            for st, en in runs_:
                print('%x %x %d' % (st, en, en - st))
        return
    if summary:
        agg = collections.defaultdict(lambda: [0, 0, 0, 0, 0.0, 0.0, 0, 0])
        for row in rows.values():
            g = agg[row['reg']]
            g[0] += row['size']; g[1] += 4 * len(row['ex']); g[2] += 4 * len(row['hot']); g[3] += 1
            g[4] += row['imiss']; g[5] += row['insn']; g[6] += 1 if row['ex'] else 0; g[7] += row['pool']
        print('# %d runs: %s' % (nr, ' '.join(os.path.basename(r) for r in runs)))
        print('# stretch %x-%x (%d B), warm %x-%x (%d B), cold %x-%x' % (hb, he, he - hb, he, we, we - hb - (he - hb), cb, ce))
        print('%-8s %6s %6s %9s %8s %9s %9s %10s %12s' % ('region', 'funcs', 'run', 'linked', 'pools', 'executed', 'everyfrm', 'imiss/frm', 'insn/frm'))
        for k in ('stretch', 'warm', 'plain', 'cold'):
            g = agg[k]
            print('%-8s %6d %6d %9d %8d %9d %9d %10.0f %12.0f' % (k, g[3], g[6], g[0], g[7], g[1], g[2], g[4], g[5]))
        return
    sel = [r for r in rows.values() if region == 'all' or r['reg'] == region]
    if region == 'stretch':
        sel.sort(key=lambda r: r['addr'])
    else:
        sel.sort(key=lambda r: -r['imiss'])
    if top: sel = sel[:top]
    tot = [0, 0, 0, 0.0, 0]
    if csv:
        print('addr,region,size,pool,executed,everyframe,imiss,insn,name')
    else:
        print('%8s %-7s %6s %5s %6s %6s %6s %5s %8s %10s  %s' % ('addr', 'region', 'size', 'pool', 'exec', 'hot', 'cold', 'ex%', 'imiss/f', 'insn/f', 'name'))
    for r in sel:
        ex, hot = 4 * len(r['ex']), 4 * len(r['hot'])
        tot[0] += r['size']; tot[1] += ex; tot[2] += hot; tot[3] += r['imiss']; tot[4] += r['pool']
        cold = r['size'] - r['pool'] - ex
        if csv:
            print('%x,%s,%d,%d,%d,%d,%.1f,%.0f,%s' % (r['addr'], r['reg'], r['size'], r['pool'], ex, hot, r['imiss'], r['insn'], r['name']))
        else:
            print('%8x %-7s %6d %5d %6d %6d %6d %4.0f%% %8.1f %10.0f  %s' % (r['addr'], r['reg'], r['size'], r['pool'], ex, hot,
                  cold, 100.0 * ex / r['size'], r['imiss'], r['insn'], r['name']))
    if not csv:
        print('# %d functions: %d bytes linked, %d in literal pools, %d executed, %d never executed code, %d every frame, '
              '%.0f I-misses a frame (mean of %d runs)' % (len(sel), tot[0], tot[4], tot[1], tot[0] - tot[4] - tot[1], tot[2], tot[3], nr))

if __name__ == '__main__':
    main(sys.argv[1:])
