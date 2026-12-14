#!/usr/bin/env python3
"""The ARM9's memory-stub calls whose address is a compile-time constant within the block (cpu4, measurement only):
after literal folding a block knows the value of a register it loaded from a literal until something else writes it,
so `ldr r0, =var; ldr r1, [r0, #n]` reaches memory at a known address. For a bench run with ` jitmap=MAP` (a build
with literal folding): every call of a memory stub in the live ARM9 blocks whose address register r0 was made from a
host register (or a state-block slot) holding such a constant, by stub and by the address's region.
  python3 tools/cpu/jit_constbase.py RUN MAP [RUN MAP ...]
Constants are followed through mov / orr / add / sub with immediates and through str / ldr of the state block; any other
write of the register or slot forgets it (conservative). Regions: main = 0x02000000-0x023FFFFF, io = 0x04xxxxxx,
other."""
import collections, os, sys
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
import speed_report as sr
KINDS = ['ld32', 'ld16', 'ld8', 'lds16', 'lds8', 'st32', 'st16', 'st8']
def imm(w):
    r = (w >> 8) & 15; v = w & 255
    return ((v >> (2 * r)) | (v << (32 - 2 * r))) & 0xFFFFFFFF if r else v
def region(a):
    if 0x02000000 <= a < 0x02400000: return 'main'
    if (a >> 24) == 4: return 'io'
    return 'other'
def one(run, mp):
    sr.use_engine(run)
    rws, per_pc = sr.read_model(os.path.join(run, 'model.out'))
    frames = len(rws['frames'])
    exe = collections.Counter()
    for pc, n, c in per_pc: exe[pc] += n
    syms = sr.read_symbols(os.path.join(run, 'symbols.txt'))
    lo = next(a for a, nm in syms if nm == 'jit9_code')
    stubs = {a: nm[6:] for a, nm in syms if lo - 0x2000 <= a < lo and nm.startswith('stub9_') and nm[6:] in KINDS}
    allstub = {a for a, nm in syms if lo - 0x2000 <= a < lo}
    T = collections.Counter(); tot = collections.Counter()
    for l in open(mp):
        p = l.split()
        if not p: continue
        if p[0] == 'b': cur = (int(p[1]), int(p[2], 16))
        elif p[0] == 'w' and cur[0] == 0:
            P = cur[1]; w = [int(t, 16) for t in p[1:]]
            reg = {}; slot = {}
            for k, x in enumerate(w):
                if k < 4: continue                                      # the head
                cond = x >> 28
                if (x & 0x0F000000) == 0x0B000000:                      # bl
                    off = x & 0xFFFFFF
                    if off & 0x800000: off -= 0x1000000
                    t = (P + 4 * k + 8 + 4 * off) & 0xFFFFFFFF
                    kind = stubs.get(t)
                    if kind:
                        n = exe.get(P + 4 * k, 0); tot[kind] += n
                        if 0 in reg: T[(kind, region(reg[0]))] += n
                    for r in (0, 1, 2, 3, 12, 14): reg.pop(r, None)     # (a stub may change the scratch registers)
                    continue
                if (x & 0x0F000000) == 0x0A000000 or cond != 14:        # a branch or a conditional word: forget
                    if (x & 0x0F000000) == 0x0A000000 and cond != 14: continue   # a conditional exit branch writes nothing
                    reg.clear(); slot.clear(); continue
                rd, rn = (x >> 12) & 15, (x >> 16) & 15
                if (x & 0x0FF00000) == 0x03A00000: reg[rd] = imm(x); continue                     # mov rd, #imm
                if (x & 0x0FF00000) == 0x03E00000: reg[rd] = ~imm(x) & 0xFFFFFFFF; continue       # mvn rd, #imm
                if (x & 0x0FF00000) in (0x03800000, 0x02800000, 0x02400000):                      # orr / add / sub rd, rn, #imm
                    if rn in reg:
                        v = reg[rn]; i = imm(x); op = x & 0x0FF00000
                        reg[rd] = (v | i) if op == 0x03800000 else (v + i) & 0xFFFFFFFF if op == 0x02800000 else (v - i) & 0xFFFFFFFF
                    else: reg.pop(rd, None)
                    continue
                if (x & 0x0FF00FF0) == 0x01A00000:                                                # mov rd, rm
                    rm = x & 15
                    if rm in reg: reg[rd] = reg[rm]
                    else: reg.pop(rd, None)
                    continue
                if (x & 0x0FFF0000) == 0x058B0000 and (x & 0xFFF) < 64:                           # str rd, [r11, #4g]
                    g = (x & 0xFFF) >> 2
                    if rd in reg: slot[g] = reg[rd]
                    else: slot.pop(g, None)
                    continue
                if (x & 0x0FFF0000) == 0x059B0000 and (x & 0xFFF) < 64:                           # ldr rd, [r11, #4g]
                    g = (x & 0xFFF) >> 2
                    if g in slot: reg[rd] = slot[g]
                    else: reg.pop(rd, None)
                    continue
                if (x & 0x0C000000) == 0x00000000 and ((x >> 21) & 15) not in (8, 9, 10, 11): reg.pop(rd, None)   # other ALU
                elif (x & 0x0C100000) == 0x04100000: reg.pop(rd, None)                           # another load
                elif (x & 0x0E100000) == 0x08100000:                                               # ldm
                    for r in range(16):
                        if x >> r & 1: reg.pop(r, None)
                    if x >> 21 & 1: reg.pop(rn, None)
                elif (x & 0x0FC000F0) == 0x00000090: reg.pop(rn, None)                            # mul: rd at 16
                elif (x & 0x0F8000F0) == 0x00800090: reg.pop(rn, None); reg.pop(rd, None)         # long multiplies
                if (x & 0x0C000000) == 0x04000000 and (x >> 21 & 1 or not x >> 24 & 1): reg.pop(rn, None)   # writeback
    print('%s (%d frames): ARM9 memory-stub calls a frame with a block-constant address' % (run, frames))
    for kind in KINDS:
        if not tot[kind]: continue
        print('  %-6s %7.0f a frame: main RAM %6.0f (%4.1f%%), I/O %5.0f, other %5.0f' % (kind, tot[kind] / frames,
              T[(kind, 'main')] / frames, 100.0 * T[(kind, 'main')] / tot[kind], T[(kind, 'io')] / frames, T[(kind, 'other')] / frames))
    L = sum(tot[k] for k in KINDS[:5]); S = sum(tot[k] for k in KINDS[5:])
    print('  loads %.0f a frame, %.1f%% at a constant main-RAM address; stores %.0f, %.1f%%' % (L / frames,
          100.0 * sum(T[(k, 'main')] for k in KINDS[:5]) / max(L, 1), S / frames, 100.0 * sum(T[(k, 'main')] for k in KINDS[5:]) / max(S, 1)))
a = sys.argv[1:]
for i in range(0, len(a) - 1, 2): one(a[i], a[i + 1])
