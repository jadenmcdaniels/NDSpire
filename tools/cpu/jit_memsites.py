#!/usr/bin/env python3
"""The ARM9's translated loads and stores by where their address comes from (cpu4, measurement only): what "direct
memory" (guest RAM at its own addresses, notes/native1-feasibility.md 8.2) could reach.
  python3 tools/cpu/jit_memsites.py RUN MAP [RUN MAP ...]
RUN = build/speed-arm/runs/LABEL/SCENE of a bench run whose scene line carried ` jitmap=MAP`. Every call of a memory
stub in a live ARM9 block (the bl before each site of the map) is classed by the stub (ld32 .. st8, blkr / blkw = LDM /
STM) and by the definition of its address register r0, found by walking back in the block:
  sp        the guest's r13 (an unpinned register: ldr r0, [r11, #52])
  lit       a constant (a pc-relative literal's address)
  pinned    a pinned guest register (host r4-r10 = guest r0-r5, r14), with or without an offset or index
  unpinned  another guest register loaded from the state block (guest r6-r12)
  other     not recognised
Columns: sites in the live blocks, executions a frame (the bl's count: approximate when the run's `jit:` line shows
flushes in the window, see jit_share.py), and the host words a frame run for the site's address, call and result
move (the words found on the walk back + the bl + a following mov / str of r0)."""
import collections, os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr

KINDS = ['ld32', 'ld16', 'ld8', 'lds16', 'lds8', 'st32', 'st16', 'st8', 'blkr', 'blkw']

def bl_target(pc, w):
    off = w & 0xFFFFFF
    if off & 0x800000: off -= 0x1000000
    return (pc + 8 + 4 * off) & 0xFFFFFFFF

def classify(words, k):
    """words[k] is the bl; returns (class, words on the chain)"""
    want, n = 0, 0
    for i in range(k - 1, max(k - 10, -1), -1):
        w = words[i]
        if (w >> 28) != 0xE: return 'other', n
        if (w & 0x0F000000) == 0x0B000000: return 'other', n          # another call: r0 is its result
        rd, rn, rm = (w >> 12) & 15, (w >> 16) & 15, w & 15
        if (w & 0x0E500000) == 0x04100000 and rd == want:               # ldr rd, [rn, #imm]
            if rn == 11: g = (w & 0xFFF) >> 2; return ('sp' if g == 13 else 'unpinned' if g < 16 else 'other'), n + 1
            return 'other', n + 1
        if (w & 0x0C000000) == 0 and rd == want and ((w >> 21) & 15) not in (8, 9, 10, 11):   # an ALU writing r0
            op, imm = (w >> 21) & 15, (w >> 25) & 1
            n += 1
            if op in (13, 15):                                           # mov / mvn
                if imm: return 'lit', n
                src = rm
            elif op == 12 and imm and rn == want: continue               # orr r0, r0, #: more of a constant or an offset
            elif op in (2, 4):                                           # sub / add
                src = rn
            else: return 'other', n
            if src == want: continue
            if 4 <= src <= 10: return 'pinned', n
            if src < 4: want = src; continue                             # through another scratch
            return 'other', n
    return 'other', n

def one(run, mp):
    sr.use_engine(run)
    rws, per_pc = sr.read_model(os.path.join(run, 'model.out'))
    frames = len(rws['frames'])
    exe = collections.Counter()
    for pc, n, c in per_pc: exe[pc] += n
    syms = sr.read_symbols(os.path.join(run, 'symbols.txt'))
    arena_lo = next(a for a, nm in syms if nm == 'jit9_code')
    stubs = {}
    for a, nm in syms:                                                   # the ARM9 arena's copy lies just below its blocks
        if arena_lo - 0x2000 <= a < arena_lo and nm.startswith('stub9_'):
            k = nm[6:]
            if k in KINDS: stubs[a] = k
    T = collections.defaultdict(lambda: [0, 0, 0])
    tot_exec = 0
    for l in open(mp):
        p = l.split()
        if not p: continue
        if p[0] == 'b':
            cur = (int(p[1]), int(p[2], 16), [int(t[1:], 16) for t in p[6:] if t[0] == 's'])
        elif p[0] == 'w' and cur[0] == 0:
            P, sites = cur[1], cur[2]
            words = [int(t, 16) for t in p[1:]]
            for s in sites:
                k = s // 4 - 1
                if k < 0 or k >= len(words) or (words[k] & 0x0F000000) != 0x0B000000: continue
                kind = stubs.get(bl_target(P + 4 * k, words[k]))
                if not kind: continue
                cls, n = classify(words, k)
                tail = 0
                if k + 1 < len(words):
                    w = words[k + 1]
                    if (w & 0x0FF0000F) == 0x01A00000 or (w & 0x0FFF0000) == 0x058B0000: tail = 1   # mov rd, r0 / str r0, [r11]
                x = exe.get(P + 4 * k, 0)
                for key in ((kind, cls), (kind, 'all'), ('all', cls), ('all', 'all')):
                    t = T[key]; t[0] += 1; t[1] += x; t[2] += x * (n + 1 + tail)
    print('%s (%d frames): the ARM9 memory-stub calls of the live blocks' % (run, frames))
    cl = ['sp', 'lit', 'pinned', 'unpinned', 'other', 'all']
    print('  %-6s' % 'stub' + ''.join(' | %-22s' % c for c in cl))
    print('  %-6s' % '' + ' | sites  exec/f words/f' * len(cl))
    for kind in KINDS + ['all']:
        row = '  %-6s' % kind
        for c in cl:
            t = T.get((kind, c), [0, 0, 0])
            row += ' | %5d %7.0f %7.0f' % (t[0], t[1] / frames, t[2] / frames)
        print(row)
    a = T[('all', 'all')][1] or 1
    ld = sum(T[(k, 'all')][1] for k in KINDS[:5]); st = sum(T[(k, 'all')][1] for k in KINDS[5:8])
    print('  loads %.0f a frame (sp %.1f%%, literal %.1f%%), stores %.0f (sp %.1f%%), LDM / STM %.0f / %.0f (sp %.1f%% / %.1f%%)' % (
        ld / frames, 100.0 * sum(T[(k, 'sp')][1] for k in KINDS[:5]) / max(ld, 1),
        100.0 * sum(T[(k, 'lit')][1] for k in KINDS[:5]) / max(ld, 1), st / frames,
        100.0 * sum(T[(k, 'sp')][1] for k in KINDS[5:8]) / max(st, 1), T[('blkr', 'all')][1] / frames, T[('blkw', 'all')][1] / frames,
        100.0 * T[('blkr', 'sp')][1] / max(T[('blkr', 'all')][1], 1), 100.0 * T[('blkw', 'sp')][1] / max(T[('blkw', 'all')][1], 1)))

a = sys.argv[1:]
for i in range(0, len(a) - 1, 2): one(a[i], a[i + 1])
