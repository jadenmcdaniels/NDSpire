#!/usr/bin/env python3
"""perf/layout: an order for plain .text's hot code, chosen from calibration-model runs instead of the objects' link
order. The units are the link's input sections (one function each for C and C++ with -ffunction-sections; an
assembler object's .text whole); their heat comes from the plugin's per-PC counts (model.out "pcs") and I-cache misses
(model.out.misses), the call weights from every `bl`/`b` into another unit counted at its PC. Clustering is C3 (call-
chain clustering, Ottoni and Maher, CGO 2017): units in falling heat, each appended to its hottest caller's cluster
while the cluster stays within LIMIT bytes (default 4096, one way of the 16 KB 4-way I-cache) and its density is not
less than 1/8 of the unit's; clusters then in falling density. Units the ordering file already names (the stretch and
the warm groups) and the cold block's are left where they are.
  python3 tools/speed/text_order.py MAP ORDERING.ld RUN... > group.ld
MAP: the link map of the runs' ELF (-Wl,-Map; the runs' game_test must be that link). Environment: LIMIT=bytes,
COVER=0.97 (the densest units by I-misses a byte that take this share of plain .text's misses), MIN_INSN=1000
(and any unit that runs this many instructions a frame).
Prints the warm group's lines (four spaces: tools/speed/sram_hot.py --keep and tests/suites/tns_link read the stretch's
two-space lines only), preceded by `. = ALIGN(0x1000);`, and a summary on stderr."""
import bisect, collections, os, re, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stretch_use as su

def read_map(path):
    """Input sections of .text from a GNU ld map: (address, size, section, object)."""
    out, pend = [], None
    in_text = False
    for l in open(path, errors='replace'):
        if l.startswith('.text ') or l.startswith('.text\n'):
            in_text = True; continue
        if in_text and re.match(r'^\.\w', l) and not l.startswith('.text'):
            break
        if not in_text: continue
        m = re.match(r'^ (\.text[^\s]*)\s*$', l)
        if m: pend = m.group(1); continue
        m = re.match(r'^ (\.text[^\s]*)\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$', l)
        if m:
            out.append((int(m.group(2), 16), int(m.group(3), 16), m.group(1), m.group(4).strip())); pend = None; continue
        m = re.match(r'^\s+0x([0-9a-f]+)\s+0x([0-9a-f]+)\s+(\S.*)$', l)
        if m and pend:
            out.append((int(m.group(1), 16), int(m.group(2), 16), pend, m.group(3).strip())); pend = None
    return [s for s in out if s[1] > 0]

def stmt(sec, obj):
    """The ordering file's statement for one input section."""
    if sec != '.text':
        return '*(%s)' % sec
    base = os.path.basename(obj)
    m = re.match(r'.*\((.*)\)$', base)   # an archive member: lib.a(member.o)
    if m: base = m.group(1)
    return '*%s(.text)' % base

def named_in(ordering):
    """The input sections an ordering file names: `*(SECTION)` and `*file.o(.text)` statements."""
    t = open(ordering).read()
    secs = set(re.findall(r'^\s+\*\((\.text[A-Za-z0-9_.$]*)\)', t, re.M))
    objs = set(re.findall(r'^\s+\*([A-Za-z0-9_.-]+\.o)\(\.text\)', t, re.M))
    return secs, objs

def main(argv):
    mp, ordering, runs = argv[0], argv[1], argv[2:]
    limit = int(os.environ.get('LIMIT', '4096'), 0)
    min_insn = float(os.environ.get('MIN_INSN', '1000'))
    elf = os.path.join(runs[0], 'game_test')
    funcs, syms = su.nm(elf)
    secs = read_map(mp)
    secs.sort()
    # MAP is the runs' own link; ORDERING may be another (a re-ranked stretch): the units it names stay where it puts
    # them, the cold block's stay in the cold block, every other unit of .text is a candidate here
    nsecs, nobjs = named_in(ordering)
    cb, ce = syms.get('nds_cold_begin', 1 << 40), syms.get('nds_cold_end', 1 << 40)
    def is_named(sec, obj):
        return sec in nsecs or (sec == '.text' and stmt(sec, obj)[1:-7] in nobjs)
    plain = [x for x in secs if not (cb <= x[0] < ce) and x[2] not in ('.text.nds_hot_begin', '.text.nds_hot_end')]
    cand = [i for i, x in enumerate(plain) if not is_named(x[2], x[3])]
    starts = [x[0] for x in plain]
    def unit_of(pc):
        i = bisect.bisect_right(starts, pc) - 1
        if i >= 0 and pc < plain[i][0] + plain[i][1]: return i
        return None
    nr = len(runs)
    insn = collections.Counter(); miss = collections.Counter(); edge = collections.Counter()
    # call sites: every bl / b whose target is another unit
    lo, hi = plain[0][0], plain[-1][0] + plain[-1][1]
    dis = subprocess.run(['arm-none-eabi-objdump', '-d', '--no-show-raw-insn', '--start-address=0x%x' % lo,
                          '--stop-address=0x%x' % hi, elf], capture_output=True, text=True).stdout
    calls = []
    for l in dis.split('\n'):
        m = re.match(r'^\s*([0-9a-f]+):\s+(bl|b|blx|bl\w\w|b\w\w)\s+([0-9a-f]+)\s+<', l)
        if m:
            pc, tgt = int(m.group(1), 16), int(m.group(3), 16)
            u, v = unit_of(pc), unit_of(tgt)
            if u is not None and v is not None and u != v:
                calls.append((pc, u, v))
    for r in runs:
        fr, pcs = su.read_pcs(r)
        fr = max(fr, 1)
        for pc, n in pcs.items():
            u = unit_of(pc)
            if u is not None: insn[u] += n / fr / nr
        for pc, m in su.read_miss(r).items():
            u = unit_of(pc)
            if u is not None: miss[u] += m / fr / nr
        for pc, u, v in calls:
            n = pcs.get(pc, 0)
            if n: edge[(u, v)] += n / fr / nr
    # the units that take COVER of the candidates' I-misses, densest first, and any that runs MIN_INSN a frame
    cover = float(os.environ.get('COVER', '0.97'))
    bym = sorted((u for u in cand if miss[u] > 0), key=lambda u: -miss[u] / plain[u][1])
    tot_miss, acc, take = sum(miss[u] for u in cand), 0.0, set()
    for u in bym:
        if acc >= cover * tot_miss: break
        take.add(u); acc += miss[u]
    hot = [u for u in cand if u in take or insn[u] >= min_insn]
    hotset = set(hot)
    size = {u: (plain[u][1] + 3) & ~3 for u in hot}
    dens = {u: insn[u] / size[u] for u in hot}
    callers = collections.defaultdict(list)
    for (u, v), w in edge.items():
        if u in hotset and v in hotset: callers[v].append((w, u))
    cl = {u: [u] for u in hot}           # cluster id -> members
    cid = {u: u for u in hot}
    csize = dict(size); cinsn = {u: insn[u] for u in hot}
    for v in sorted(hot, key=lambda u: -dens[u]):
        if not callers[v]: continue
        w, u = max(callers[v])
        a, b = cid[u], cid[v]
        if a == b or csize[a] + csize[b] > limit: continue
        if cinsn[a] / csize[a] * 8 < dens[v]: continue
        cl[a].extend(cl[b])
        for x in cl[b]: cid[x] = a
        csize[a] += csize[b]; cinsn[a] += cinsn[b]
        del cl[b], csize[b], cinsn[b]
    order = sorted(cl, key=lambda c: -cinsn[c] / csize[c])
    print('    . = ALIGN(0x1000);')
    print('  /* perf/layout: plain .text\'s hot code in a chosen order (tools/speed/text_order.py, C3 clustering, LIMIT %d,'
          % limit)
    print('     from %s). Named here, the same in every ARM link; the rest of plain .text follows in the link\'s own order */'
          % ' '.join(os.path.basename(r) for r in runs))
    tot = 0; tmiss = 0
    seen = set()
    for c in order:
        for u in cl[c]:
            a, s, sec, obj = plain[u]
            st = stmt(sec, obj)
            if st in seen: continue
            seen.add(st)
            print('    %s' % st)
            tot += s; tmiss += miss[u]
    sys.stderr.write('text_order: %d units, %d bytes, %d clusters, %.0f I-misses a frame (of %.0f in the unnamed units), '
                     '%.0f instructions a frame\n' % (len(hot), tot, len(order), tmiss, sum(miss[u] for u in cand),
                                                       sum(insn[u] for u in hot)))

if __name__ == '__main__':
    if len(sys.argv) < 4: sys.exit(__doc__)
    main(sys.argv[1:])
