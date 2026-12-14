#!/usr/bin/env python3
"""jit-dense: the translated ARM9 code's quality on a census run (tools/speed/cpu_census_run.sh, whose jit.map has the
"g" record lines of jit.c jit_map_recs: every record's host offset, guest pc, guest instruction and emitter class).
Everything is per DS frame over the timed window (model.out.wcauses).
  python3 tools/cpu/jit_dense.py RUN [--top N] [--csv FILE]
Tables:
  1. ARM and Thumb blocks: guest instructions, host instructions, host words per guest instruction (static, over the
     executed records), ms (all cycles), fetch-stall ms, I-misses;
  2. by guest instruction class (ARM / Thumb): the same, and where a record's host words go (guest-state ldr/str through
     r11, bl to a stub, branches, the budget's sub r12, scratch moves, constants, host ldm/stm, data words, the op);
     "fetched" weighs a word by its line's I-misses (a missed line's misses over its 8 words);
  3. the per-block parts: head (key word, bl stub_hit), the end exit, the exits after the body;
  4. the --top N blocks by ms, guest and host code side by side (arm-none-eabi-objdump)."""
import bisect, collections, os, re, subprocess, sys, tempfile

MHZ = 396000.0
args = sys.argv[1:]
TOP = 20
CSV = None
if '--top' in args:
    i = args.index('--top'); TOP = int(args[i + 1]); del args[i:i + 2]
if '--csv' in args:
    i = args.index('--csv'); CSV = args[i + 1]; del args[i:i + 2]
run = args[0]


def frames_of(run):
    for l in open(os.path.join(run, 'model.out')):
        if l.startswith('frames '):
            return len(l.split()) - 1
    return 1


nfr = frames_of(run)
# per host pc over the window: count, cycles, imiss, istall
W = {}
for l in open(os.path.join(run, 'model.out.wcauses')):
    p = l.split()
    if p[0] == 'pc':
        continue
    W[int(p[0], 16)] = (int(p[1]), int(p[2]), int(p[3]), int(p[5]))
# stubs by address (the arena copies: jit_syms.py appends them after the ELF's own names)
syms = []
for l in open(os.path.join(run, 'symbols.txt')):
    p = l.split(None, 2)
    if len(p) == 3 and re.fullmatch(r'[0-9a-f]{8}', p[0]):
        syms.append((int(p[0], 16), p[2].strip()))
syms.sort()
sst = [s[0] for s in syms]


def sym(a):
    i = bisect.bisect_right(sst, a) - 1
    return syms[i][1] if i >= 0 else '?'


# ---- the map
blocks = []   # dict per ARM9 block
cur = None
for l in open(os.path.join(run, 'jit.map')):
    p = l.split()
    if not p:
        continue
    if p[0] == 'b':
        cur = dict(cpu=int(p[1]), P=int(p[2], 16), len=int(p[3]), key=int(p[4], 16), n=int(p[5]),
                   ex=sorted(int(t[1:], 16) for t in p[6:] if t[0] == 'x'),
                   si=sorted(int(t[1:], 16) for t in p[6:] if t[0] == 's'), zone='z1' in p[6:])
        blocks.append(cur)
    elif p[0] == 'w' and cur is not None:
        cur['w'] = [int(t, 16) for t in p[1:]]
    elif p[0] == 'g' and cur is not None:
        cur['ok'] = p[1] == '1'
        recs = []
        for t in p[2:-1]:
            o, pc, raw, cls = t.split(':')
            recs.append((int(o, 16), int(pc, 16), int(raw, 16), int(cls)))
        cur['recs'] = recs
        cur['end'] = int(p[-1], 16)
blocks.sort(key=lambda b: b['P'])
bst = [b['P'] for b in blocks]
nok = sum(1 for b in blocks if b.get('ok'))

# ---- guest classes
def thumb_class(h):
    if h >> 13 == 0 and (h >> 11) & 3 != 3:
        return 'alu s'
    if h >> 11 == 3:
        return 'alu s'
    if h >> 13 == 1:
        return 'test' if (h >> 11) & 3 == 1 else 'alu s'
    if h >> 10 == 0x10:
        op = (h >> 6) & 15
        return 'mul' if op == 13 else 'test' if op in (8, 10, 11) else 'alu s'
    if h >> 10 == 0x11:
        op = (h >> 8) & 3
        rd = (h & 7) | ((h >> 4) & 8)
        if op == 3:
            return 'bx/blx reg'
        if op == 1:
            return 'test'
        return 'alu pc' if rd == 15 else 'alu'
    if h >> 11 == 9:
        return 'ldr lit'
    if h >> 12 == 5:
        return 'ldr reg' if (h >> 9) & 7 not in (0, 1, 2) else 'str reg'
    if h >> 13 == 3:
        return 'ldr imm' if (h >> 11) & 1 else 'str imm'
    if h >> 12 == 8:
        return 'ldr imm' if (h >> 11) & 1 else 'str imm'
    if h >> 12 == 9:
        return 'ldr sp' if (h >> 11) & 1 else 'str sp'
    if h >> 12 == 10:
        return 'alu'
    if h >> 8 == 0xB0:
        return 'alu'
    if (h & 0xF600) == 0xB400:
        if (h >> 11) & 1:
            return 'ldm pc' if h & 0x100 else 'ldm'
        return 'stm'
    if h >> 12 == 12:
        return 'ldm' if (h >> 11) & 1 else 'stm'
    if h >> 12 == 13:
        c = (h >> 8) & 15
        return 'swi' if c == 15 else 'other' if c == 14 else 'b cond'
    if h >> 11 == 0x1C:
        return 'b'
    if h >> 11 == 0x1E:
        return 'bl prefix'
    if h >> 11 in (0x1F, 0x1D):
        return 'bl suffix'
    return 'other'


def arm_class(w):
    c = w >> 28
    cs = ' cond' if c != 14 else ''
    if c == 15:
        return 'bl' if (w >> 25) & 7 == 5 else 'other'
    t = (w >> 25) & 7
    if t == 5:
        return ('bl' if (w >> 24) & 1 else 'b') + cs
    if (w & 0x0FFFFFD0) == 0x012FFF10:
        return 'bx/blx reg' + cs
    if (w & 0x0FC000F0) == 0x00000090 or (w & 0x0F8000F0) == 0x00800090:
        return 'mul' + cs
    if t in (0, 1) and (w & 0x0E000090) == 0x00000090 and (w & 0x60):
        rn = (w >> 16) & 15
        ld = (w >> 20) & 1
        k = 'ldr' if ld else 'str'
        return k + (' lit' if rn == 15 else ' sp' if rn == 13 else ' reg' if not (w >> 22) & 1 else ' imm') + cs
    if t in (0, 1) and (w & 0x0F900000) == 0x01000000:
        return 'msr/mrs/misc' + cs
    if t in (0, 1):
        op = (w >> 21) & 15
        s = (w >> 20) & 1
        rd = (w >> 12) & 15
        if 8 <= op <= 11:
            return 'test' + cs
        if rd == 15:
            return 'alu pc' + cs
        return ('alu s' if s else 'alu') + cs
    if t in (2, 3):
        rn = (w >> 16) & 15
        ld = (w >> 20) & 1
        rd = (w >> 12) & 15
        if ld and rd == 15:
            return 'ldr pc' + cs
        k = 'ldr' if ld else 'str'
        return k + (' lit' if rn == 15 else ' sp' if rn == 13 else ' reg' if t == 3 else ' imm') + cs
    if t == 4:
        ld = (w >> 20) & 1
        return ('ldm pc' if ld and (w >> 15) & 1 else 'ldm' if ld else 'stm') + cs
    if (w >> 24) & 15 == 15:
        return 'swi' + cs
    if t == 7 or t == 6:
        return 'coproc' + cs
    return 'other' + cs


# ---- host word kinds
def hkind(w, a, prevw):
    if prevw is not None and (prevw & 0x0F000000) == 0x0B000000:
        tgt = sym(bl_target(a - 4, prevw))
        if tgt.startswith(('stub_eret', 'stub_hleret')):
            return 'data'
        if tgt.startswith('stub_ind') and w < 0x400:   # (jit-dense2: jitfmt bit 16 drops the kind word, so only
            return 'data'                              # a kind value (JI_* | JI_NOCHECK | JI_FUSED) is data)
    if (w & 0x0F000000) == 0x0B000000:
        t = sym(bl_target(a, w))
        if re.match(r'stub[79]_(ld|lds|st)', t):
            return 'bl mem'
        if re.match(r'stub[79]_blk|stub9_sp(ia|db)$', t):   # (jit-dense: the push / pop entries)
            return 'bl blk'
        if t.startswith('stub_ind'):
            return 'bl ind'
        if t.startswith('stub_exit_direct'):
            return 'bl exit'
        if 'jit' in t and 'code' in t:
            return 'bl thunk/linked'
        return 'bl other'
    if (w & 0x0F000000) == 0x0A000000:
        return 'b'
    if (w & 0x0FFFF000) == 0x024CC000 or (w & 0x0FFFF000) == 0x028CC000:
        return 'sub r12'
    if (w & 0x0FFF0000) in (0x059B0000, 0x058B0000) and (w & 0xFFF) < 64:
        return 'state ld/st'
    if (w & 0x0E5F0000) == 0x040B0000 or (w & 0x0E5F0000) == 0x041B0000:
        return 'state other'
    if (w & 0x0FEF0FF0) == 0x01A00000:
        return 'mov reg'
    if (w & 0x0DE00000) in (0x01A00000, 0x01E00000, 0x01800000) and (w >> 25) & 1 and ((w >> 12) & 15) <= 3:
        return 'const'
    if (w & 0x0FE00000) == 0x03800000 and ((w >> 12) & 15) <= 3:
        return 'const'
    if (w >> 25) & 7 == 4:
        return 'host ldm/stm'
    if (w & 0x0FBF0FFF) == 0x010F0000 or (w & 0x0FB0FFF0) == 0x0120F000:
        return 'mrs/msr'
    return 'op'


def bl_target(a, w):
    off = (w & 0xFFFFFF)
    if off & 0x800000:
        off -= 0x1000000
    return (a + 8 + 4 * off) & 0xFFFFFFFF


KINDS = ['op', 'state ld/st', 'state other', 'bl mem', 'bl blk', 'bl ind', 'bl exit', 'bl thunk/linked', 'bl other',
         'b', 'sub r12', 'mov reg', 'const', 'host ldm/stm', 'mrs/msr', 'data']

# ---- per line misses (fetched weight)
lmiss = collections.Counter()
for pc, v in W.items():
    if v[2]:
        lmiss[pc >> 5] += v[2]


def fetched(a):
    return lmiss.get(a >> 5, 0) / 8.0


def zero():
    return dict(g=0, h=0, cyc=0, istall=0, imiss=0, words=0, sw=0, fw=0.0, kw=collections.Counter(),
                kf=collections.Counter(), ke=collections.Counter(), n=0)


tot = {'A': zero(), 'T': zero()}
bycls = collections.defaultdict(zero)
parts = collections.defaultdict(zero)
blkms = []
unk = zero()
for b in blocks:
    if b['cpu'] != 0:
        continue
    st = 'T' if b['key'] & 1 else 'A'
    P, ws = b['P'], b.get('w', [])
    bt = tot[st]
    bcyc = 0
    for k, w in enumerate(ws):
        a = P + 4 * k
        v = W.get(a)
        if v:
            bt['h'] += v[0]; bt['cyc'] += v[1]; bt['imiss'] += v[2]; bt['istall'] += v[3]; bcyc += v[1]
    bt['words'] += len(ws)
    blkms.append((bcyc, b))
    if not b.get('ok') or 'recs' not in b:
        for k, w in enumerate(ws):
            v = W.get(P + 4 * k)
            if v:
                unk['h'] += v[0]; unk['cyc'] += v[1]
        continue
    recs = b['recs']
    offs = [r[0] for r in recs] + [b['end']]
    # parts: head [0, 2), tail [end, len)
    def addpart(name, lo, hi, entries):
        pp = parts[(st, name)]
        pp['n'] += entries
        for k in range(lo, hi):
            a = P + 4 * k
            v = W.get(a, (0, 0, 0, 0))
            pp['words'] += 1; pp['h'] += v[0]; pp['cyc'] += v[1]; pp['istall'] += v[3]; pp['fw'] += fetched(a)
    ent = W.get(P + 4, (0,))[0]
    addpart('head (key, bl stub_hit)', 0, 2, ent)
    # the end exit: up to the first exit after the body's end; the rest of the tail: exits after the body
    endx = [x // 4 for x in b['ex'] if x // 4 > b['end']]
    first = min(endx) if endx else len(ws)
    addpart('end exit and exits after the body', b['end'], len(ws), W.get(P + 4 * b['end'], (0,))[0])
    prevg = 0
    for i, (o, pc, raw, cls) in enumerate(recs):
        lo, hi = offs[i], offs[i + 1]
        if hi < lo:
            hi = lo
        c = thumb_class(raw) if st == 'T' else arm_class(raw)
        if cls == 0:
            c = 'interp: ' + c
        elif cls == 32:
            c = 'ldr lit (folded)'
        g = W.get(P + 4 * lo, (0,))[0] if hi > lo else prevg
        prevg = g
        e = bycls[(st, c)]
        e['g'] += g; bt['g'] += g; e['n'] += 1
        e['sw'] += hi - lo
        e['words'] += (hi - lo) * g   # static words weighted by the record's executions
        for k in range(lo, hi):
            a = P + 4 * k
            w = ws[k] if k < len(ws) else 0
            v = W.get(a, (0, 0, 0, 0))
            kd = hkind(w, a, ws[k - 1] if k > 0 else None)
            e['h'] += v[0]; e['cyc'] += v[1]; e['istall'] += v[3]; e['imiss'] += v[2]
            f = fetched(a)
            e['fw'] += f; e['kw'][kd] += g; e['kf'][kd] += f; e['ke'][kd] += v[0]

F = float(nfr)
print('== %s: %d frames (window); ARM9 blocks in the map %d, %d with record offsets' % (
    run, nfr, sum(1 for b in blocks if b['cpu'] == 0), nok))
print('\n1. translated ARM9 code by block state (a frame)')
print('%-6s %9s %9s %9s %8s %8s %8s %9s' % ('state', 'guest', 'host', 'host/g', 'B/g', 'ms', 'istall', 'I-miss'))
for st in ('A', 'T'):
    t = tot[st]
    gw = sum(e['words'] for (s, c), e in bycls.items() if s == st)
    gg = sum(e['g'] for (s, c), e in bycls.items() if s == st) or 1
    print('%-6s %9.0f %9.0f %9.2f %8.2f %8.3f %8.3f %9.0f' % (
        'ARM' if st == 'A' else 'Thumb', t['g'] / F, t['h'] / F, t['h'] / max(t['g'], 1), 4.0 * gw / gg,
        t['cyc'] / F / MHZ, t['istall'] / F / MHZ, t['imiss'] / F))
print('(B/g: host bytes of the records per guest instruction, weighted by executions; the block heads and exits after'
      ' the body are in table 3. Not attributed (blocks re-emitted at another length): %.3f ms)' % (unk['cyc'] / F / MHZ))

print('\n2. by guest class (a frame); words: static host words per guest instruction (execution-weighted), then where '
      'they go (words per guest instruction); fetched%: share of the state\'s fetched words (I-miss weighted)')
for st in ('A', 'T'):
    fwt = sum(e['fw'] for (s, c), e in bycls.items() if s == st) or 1
    rows = sorted(((c, e) for (s, c), e in bycls.items() if s == st), key=lambda r: -r[1]['cyc'])
    print('\n%s blocks' % ('ARM' if st == 'A' else 'Thumb'))
    print('%-22s %8s %7s %6s %6s %7s %7s %8s  %s' % ('class', 'guest', 'host/g', 'words', 'fetch%', 'ms', 'istall',
                                                     'sites', 'words per guest instruction by kind'))
    for c, e in rows:
        if e['cyc'] / F / MHZ < 0.002 and e['g'] / F < 200:
            continue
        g = max(e['g'], 1)
        ks = ', '.join('%s %.2f' % (k, e['kw'][k] / g) for k in KINDS if e['kw'][k] / g >= 0.05)
        print('%-22s %8.0f %7.2f %6.2f %5.1f%% %7.3f %7.3f %8d  %s' % (
            c, e['g'] / F, e['h'] / g, e['words'] / g, 100.0 * e['fw'] / fwt, e['cyc'] / F / MHZ,
            e['istall'] / F / MHZ, e['n'], ks))
    # kinds over the whole state
    kw = collections.Counter(); kf = collections.Counter(); ke = collections.Counter()
    gg = 0
    for (s, c), e in bycls.items():
        if s == st:
            kw.update(e['kw']); kf.update(e['kf']); ke.update(e['ke']); gg += e['g']
    print('  all records: ' + ', '.join('%s %.2f w/g (%.1f%% fetched, %.0f run)' % (
        k, kw[k] / max(gg, 1), 100.0 * kf[k] / fwt, ke[k] / F) for k in KINDS if kw[k]))

print('\n3. block parts (a frame): entries or end-exit runs, words a block (static), host insns, ms, istall, fetched '
      'words')
for (st, name), e in sorted(parts.items()):
    nb = sum(1 for b in blocks if b['cpu'] == 0 and b.get('ok') and ((b['key'] & 1) == (st == 'T')))
    print('%-6s %-36s %9.0f %6.2f %9.0f %7.3f %7.3f %9.0f' % (
        'ARM' if st == 'A' else 'Thumb', name, e['n'] / F, e['words'] / max(nb, 1), e['h'] / F, e['cyc'] / F / MHZ,
        e['istall'] / F / MHZ, e['fw'] / F))

if CSV:
    with open(CSV, 'w') as f:
        f.write('state,class,guest,host,words,fetched,cycles,istall,sites,' + ','.join(KINDS) + '\n')
        for (s, c), e in sorted(bycls.items()):
            f.write('%s,%s,%.1f,%.1f,%.1f,%.2f,%.1f,%.1f,%d,%s\n' % (
                s, c, e['g'] / F, e['h'] / F, e['words'] / F, e['fw'] / F, e['cyc'] / F, e['istall'] / F, e['n'],
                ','.join('%.1f' % (e['kw'][k] / F) for k in KINDS)))


# ---- the top blocks side by side
def objdump(words, base, thumb=False, half=False):
    with tempfile.NamedTemporaryFile(suffix='.bin', delete=False) as t:
        for w in words:
            t.write(w.to_bytes(2 if half else 4, 'little'))
        name = t.name
    a = ['arm-none-eabi-objdump', '-D', '-b', 'binary', '-marm', '--adjust-vma=0x%x' % base]
    if thumb:
        a += ['-M', 'force-thumb']
    out = subprocess.run(a + [name], capture_output=True, text=True).stdout
    os.unlink(name)
    res = {}
    for l in out.split('\n'):
        m = re.match(r'\s*([0-9a-f]+):\s+(?:[0-9a-f]{4,8}\s+)+(.*)', l)
        if m:
            res[int(m.group(1), 16)] = re.sub(r'\s+', ' ', m.group(2)).strip()
    return res


if TOP:
    print('\n4. the %d hottest ARM9 blocks (ms a frame = every host instruction of the block, stalls included)' % TOP)
    blkms.sort(key=lambda t: -t[0])
    for cyc, b in blkms[:TOP]:
        st = 'T' if b['key'] & 1 else 'A'
        P, ws = b['P'], b.get('w', [])
        ent = W.get(P + 4, (0,))[0]
        recs = b.get('recs', [])
        istall = sum(W.get(P + 4 * k, (0, 0, 0, 0))[3] for k in range(len(ws)))
        hins = sum(W.get(P + 4 * k, (0,))[0] for k in range(len(ws)))
        g0 = W.get(P + 8, (0,))[0]
        print('\n-- %08x %s %d records, %d host words (%.1f a guest instruction), %s, %.3f ms (istall %.3f), checked '
              'entries %.0f, body entries %.0f, host insns %.0f a frame' % (
                  b['key'] & ~1, 'Thumb' if st == 'T' else 'ARM', b['n'], len(ws), len(ws) / max(b['n'], 1),
                  'zone' if b['zone'] else 'arena', cyc / F / MHZ, istall / F / MHZ, ent / F, g0 / F, hins / F))
        gd = objdump([r[2] for r in recs], recs[0][1] if recs else 0, st == 'T', st == 'T') if recs else {}
        hd = objdump(ws, P)
        offs = [r[0] for r in recs] + [b.get('end', len(ws))]
        rows = []
        for i, r in enumerate(recs):
            lo, hi = offs[i], offs[i + 1]
            gtxt = '%08x %s' % (r[1], gd.get(r[1], '%x' % r[2]))
            if r[3] == 32:
                gtxt += ' (folded)'
            hl = list(range(lo, max(hi, lo)))
            if not hl:
                rows.append((gtxt, ''))
            for j, k in enumerate(hl):
                a = P + 4 * k
                n = W.get(a, (0,))[0] / F
                rows.append((gtxt if j == 0 else '', '%5.0f  %s' % (n, hd.get(a, '%08x' % ws[k]))))
        rows.append(('-- after the body --', ''))
        for k in range(b.get('end', len(ws)), len(ws)):
            a = P + 4 * k
            n = W.get(a, (0,))[0] / F
            rows.append(('', '%5.0f  %s' % (n, hd.get(a, '%08x' % ws[k]))))
        for gtxt, htxt in rows:
            print('   %-44s | %s' % (gtxt[:44], htxt))
