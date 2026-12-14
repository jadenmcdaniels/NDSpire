#!/usr/bin/env python3
"""The guest side of a scene (dec05, lane cpuprof): what the two guest CPUs execute, by activity, routine and
interrupt response, from the PC build's block trace; joined with the model's costs of the same blocks.

    python3 tools/cpu/cpu_trace.py TRACE RUN [what...] [frames=FIRST] [stack=12]
        TRACE  the file a -DCPUPROF_TRACE PC build wrote (CPUPROF_TRACE=FILE; 16-byte records, see
               src/core/cpu/interp_glue.cpp cpuprof_trace): every block executed, interrupt entries and returns,
               SWIs, I/O accesses, frame marks
        RUN    the run directory of tools/cpu/cpu_ctx_run.sh for the same scene and arguments: model.out gives every
               frame's class (frame_insns against fsplit), model.out.ctx and jit.map the model cycles of each block
        what:  act       guest instructions and block entries a frame by activity (default)
               irq       the interrupt responses: per class, how many distinct paths (blocks + I/O), their lengths
               routines[=N[,incl]]  the top guest routines by model cycles (own blocks + the stubs and C helpers they
                             call), with the inclusive cost of each (callees included) from the trace's call stacks;
                             ",incl" sorts by the inclusive cost (the call tree's upper levels first)
               loops[=N] the blocks that repeat themselves (copy / fill / wait loops): iterations and instructions
               io        the I/O accesses a frame by register
               threads   thread switches (the thread level's stack changes)
               wake7     the ARM7's wake episodes: what woke it, how long it ran, distinct paths
The same frames must be in both: the PC run and the ARM run of one scene are the same guest execution (the bench's
pacer check relies on it); the script prints both instruction totals so a mismatch shows.
"""
import bisect
import collections
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cpu_ctx  # noqa: E402

IRQ = cpu_ctx.IRQ
T_B, T_F, T_I, T_Q, T_S, T_R, T_W, T_i = 66, 70, 73, 81, 83, 114, 119, 105


def frame_classes(run):
    """each counted frame's class (0 light, 1 heavy) from the run's model.out"""
    fs = 6000000
    try:
        h = open(os.path.join(run, 'model.out.ctx')).readline().split()
        fs = int(h[h.index('fsplit') + 1])
    except (OSError, ValueError):
        pass
    for l in open(os.path.join(run, 'model.out')):
        if l.startswith('frame_insns '):
            return [1 if int(x) > fs else 0 for x in l.split()[1:]]
    raise SystemExit('no frame_insns in ' + run + '/model.out')


def act_name(cpu, irq, cls, wake, ep):
    if not irq:
        if cpu == 1 and ep is not None:
            return 'thread<' + IRQ.get(ep, 'irq%d' % ep)
        return 'thread'
    return 'irq:' + IRQ.get(cls, 'irq%d' % cls) + ('+w' if wake else '')


class Trace:
    def __init__(self, path, run, stack_shift=12):
        self.cls = frame_classes(run)
        data = open(path, 'rb').read()
        self.w = memoryview(data).cast('I')
        self.n = len(self.w) // 4
        self.shift = stack_shift
        self.nfr = [0, 0]

    def walk(self, want_io=False, want_paths=False, want_calls=False, cost=None):
        """one pass; fills the tables asked for"""
        w, n = self.w, self.n
        cls_of = self.cls
        fidx = -1
        fc = 0
        A = collections.Counter()           # (fc, cpu, activity) -> guest insns
        AE = collections.Counter()          # ... -> block entries
        AI = collections.Counter()          # ... -> interrupts
        BK = collections.Counter()          # (fc, cpu, key) -> insns
        BE = collections.Counter()          # (fc, cpu, key) -> entries
        BKA = collections.Counter()         # (fc, cpu, activity, key) -> insns
        IO = collections.Counter()          # (fc, cpu, 'r'/'w', addr) -> count
        IOA = collections.Counter()         # (fc, cpu, activity) -> I/O accesses
        LOOP = collections.Counter()        # (fc, cpu, key) -> entries that follow an entry of the same block
        SW = collections.Counter()          # (fc, cpu, 'irq'/'thread') -> thread switches
        SWP = collections.Counter()
        PATH = [collections.defaultdict(collections.Counter), collections.defaultdict(collections.Counter)]
        PLEN = {}
        CALLS = set()                       # (cpu, key): a block entered by a call
        INC = collections.Counter()         # (fc, cpu, func) -> inclusive cost
        INCN = collections.Counter()
        EP7 = collections.Counter()
        irq = [0, 0]
        cls = [0, 0]
        wake = [0, 0]
        ep = [None, None]
        cand = [None, None]                 # the thread-level stretch after a wake interrupt: (Counter, Counter, io)
        act = ['thread', 'thread']
        prev = [(0, 0, 0), (0, 0, 0)]       # key, n, lr of the CPU's previous block
        tsp = [None, None]                  # the thread level's stack id
        sig = [None, None]                  # the running path signature of the response in progress
        sigb = [0, 0]                       # the same without the I/O values (blocks and I/O addresses only)
        PATHB = [collections.defaultdict(collections.Counter), collections.defaultdict(collections.Counter)]
        first_after_irq = [0, 0]
        slen = [0, 0]
        sio = [0, 0]
        stacks = {}
        cum = collections.Counter()
        last_in_irq_sw = [0, 0]
        shift = self.shift
        for i in range(n):
            x = w[4 * i + 3]
            t = x >> 24
            if t == T_B:
                if fidx < 0:
                    continue
                m = (x >> 16) & 0xFF
                k = m >> 7
                md = m & 0x1F
                nn = x & 0xFFFF
                key = w[4 * i]
                thr = md == 0x1F or md == 0x10
                if irq[k] and thr:
                    # the interrupt is over: back at thread level
                    if want_paths and sig[k] is not None:
                        a = act[k]
                        PATH[k][(fc, a)][sig[k]] += 1
                        PATHB[k][(fc, a)][sigb[k]] += 1
                        PLEN[(k, sig[k])] = (slen[k], sio[k])
                        sig[k] = None
                    irq[k] = 0
                    if wake[k]:
                        cand[k] = (fidx, collections.Counter(), collections.Counter(), [0, 0])
                    act[k] = act_name(k, 0, 0, 0, ep[k])
                    prev[k] = (0, 0, 0)
                if thr:
                    sid = w[4 * i + 1] >> shift
                    if tsp[k] != sid:
                        if tsp[k] is not None:
                            SW[(fc, k)] += 1
                            SWP[(fc, k, tsp[k], sid)] += 1
                        tsp[k] = sid
                c = cand[k]
                if c is not None and not irq[k]:
                    c[1][key] += nn
                    c[2][key] += 1
                    c[3][0] += 1
                    if c[3][0] > 200000:      # too long for an idle tail
                        self._commit(c, 0, k, act[k], A, AE, BKA, cls_of)
                        cand[k] = None
                else:
                    a = act[k]
                    A[(fc, k, a)] += nn
                    AE[(fc, k, a)] += 1
                    BKA[(fc, k, a, key)] += nn
                BK[(fc, k, key)] += nn
                BE[(fc, k, key)] += 1
                pk, pn, plr = prev[k]
                lr = w[4 * i + 2]
                if pk == key:
                    LOOP[(fc, k, key)] += 1
                if want_paths and sig[k] is not None:
                    sig[k] = hash((sig[k], key, nn))
                    sigb[k] = hash((sigb[k], key, nn))
                    slen[k] += nn
                if first_after_irq[k]:
                    first_after_irq[k] = 0
                    CALLS.add((k, key))
                if want_calls:
                    called = False
                    if lr != plr and pk:
                        la, pa = lr & ~1, pk & ~1
                        if pa < la <= pa + 4 * pn + 4 and key != lr:
                            called = True
                            CALLS.add((k, key))
                    sid2 = (k, w[4 * i + 1] >> shift) if thr else (k, -md)
                    st = stacks.get(sid2)
                    if st is None:
                        st = stacks[sid2] = []
                    sp = w[4 * i + 1]
                    # returns: the frames this block is no longer inside
                    while st:
                        top = st[-1]
                        if sp > top[1] or (key == top[0] and sp >= top[1]):
                            st.pop()
                            f = top[2]
                            if not any(e[2] == f for e in st):
                                INC[(top[4], k, f)] += cum[sid2] - top[3]
                            if key == top[0] and sp >= top[1] and not (st and sp > st[-1][1]):
                                break
                        else:
                            break
                    if called:
                        st.append((lr, sp, key, cum[sid2], fc))
                        INCN[(fc, k, key)] += 1
                    if cost is not None:
                        cum[sid2] += nn * cost.get((fc, k, key), 0.0)
                    else:
                        cum[sid2] += nn
                prev[k] = (key, nn, lr)
            elif t == T_R or t == T_W:
                if fidx < 0:
                    continue
                m = (x >> 16) & 0xFF
                k = m >> 7
                if want_io:
                    IO[(fc, k, t, w[4 * i])] += 1
                    IOA[(fc, k, act[k] if cand[k] is None or irq[k] else 'thread?')] += 1
                if want_paths and sig[k] is not None:
                    sig[k] = hash((sig[k], t, w[4 * i], w[4 * i + 1]))
                    sigb[k] = hash((sigb[k], t, w[4 * i]))
                    sio[k] += 1
            elif t == T_I:
                if fidx < 0:
                    continue
                m = (x >> 16) & 0xFF
                k = m >> 7
                b = w[4 * i + 1]
                c2 = (b & -b).bit_length() - 1
                halted = w[4 * i + 2] != 0
                c = cand[k]
                if c is not None:
                    self._commit(c, halted, k, act[k], A, AE, BKA, cls_of)
                    cand[k] = None
                if want_paths and sig[k] is not None:   # the next interrupt came before any thread-level block
                    PATH[k][(fc, act[k] + '/chained')][sig[k]] += 1
                    PATHB[k][(fc, act[k] + '/chained')][sigb[k]] += 1
                    PLEN[(k, sig[k])] = (slen[k], sio[k])
                irq[k] = 1
                cls[k] = c2
                wake[k] = halted
                if halted:
                    ep[k] = c2
                    if k == 1:
                        EP7[(fc, c2)] += 1
                act[k] = act_name(k, 1, c2, halted, ep[k])
                AI[(fc, k, act[k])] += 1
                sig[k] = 0
                sigb[k] = 0
                slen[k] = 0
                sio[k] = 0
                prev[k] = (0, 0, 0)
                first_after_irq[k] = 1
            elif t == T_F:
                fidx += 1
                if fidx < len(cls_of):
                    fc = cls_of[fidx]
                    self.nfr[fc] += 1
                else:
                    fidx = -1 if fidx >= len(cls_of) else fidx
                    if fidx < 0:
                        break
        for k in (0, 1):
            if cand[k] is not None:
                self._commit(cand[k], 0, k, act[k], A, AE, BKA, cls_of)
        self.A, self.AE, self.AI, self.BK, self.BE, self.BKA = A, AE, AI, BK, BE, BKA
        self.IO, self.IOA, self.LOOP, self.SW, self.SWP = IO, IOA, LOOP, SW, SWP
        self.PATH, self.PLEN, self.CALLS, self.INC, self.INCN, self.PATHB = PATH, PLEN, CALLS, INC, INCN, PATHB

    @staticmethod
    def _commit(c, idle, k, a, A, AE, BKA, cls_of):
        fc = cls_of[c[0]] if c[0] < len(cls_of) else 0
        name = 'idle-tail' if idle else a
        for key, v in c[1].items():
            A[(fc, k, name)] += v
            BKA[(fc, k, name, key)] += v
        AE[(fc, k, name)] += sum(c[2].values())


def block_costs(P, tr):
    """(fc, cpu, key) -> the model's CPU-side cycles of the block (its code, stubs, helpers), from the ctx profile;
    and the per-mechanism split"""
    tot = collections.Counter()
    by = collections.defaultdict(collections.Counter)
    for cpu, cx, owner, fn, lv, hv in P.rows:
        if owner not in P.keys:
            continue
        m = P.mech(fn)
        if m[0] == '=':
            continue
        bcpu, key = P.keys[owner][0], P.keys[owner][1]
        for fc, v in ((0, lv), (1, hv)):
            if v[1]:
                tot[(fc, bcpu, key)] += v[1]
                by[(fc, bcpu, key)][m] += v[1]
                by[(fc, bcpu, key)]['insns'] += v[0]
    return tot, by


def routine_of(entries, key):
    """the routine a block belongs to: the nearest call target at or below it (same Thumb bit)"""
    lst = entries[key & 1]
    i = bisect.bisect_right(lst, key) - 1
    return lst[i] if i >= 0 and key - lst[i] < 0x4000 else key


def main():
    args = sys.argv[1:]
    if len(args) < 2:
        print(__doc__)
        return 1
    opt = dict(a.split('=', 1) for a in args[2:] if a.split('=')[0] in ('stack', 'mhz'))
    what = [a for a in args[2:] if a.split('=')[0] not in ('stack', 'mhz')] or ['act']
    names = [w.split('=')[0] for w in what]
    arg = {w.split('=')[0]: w.split('=')[1] for w in what if '=' in w}
    run = args[1]
    mhz = float(opt.get('mhz', 396))
    tr = Trace(args[0], run, int(opt.get('stack', 12)))
    P = cpu_ctx.Profile(run, mhz) if os.path.exists(os.path.join(run, 'model.out.ctx')) else None
    cost = None
    if P and 'routines' in names:
        # two passes: the first for each block's instructions, the second prices every block entry
        tr.walk()
        tot, by = block_costs(P, tr)
        cost = {k: v / tr.BK[k] for k, v in tot.items() if tr.BK.get(k)}
        tr.nfr = [0, 0]
    tr.walk(want_io='io' in names, want_paths='irq' in names or 'wake7' in names, want_calls='routines' in names, cost=cost)
    nfr = tr.nfr
    cn = {0: 'idle', 1: 'drawing'}
    print('trace: %d records, frames: %d idle, %d drawing' % (tr.n, nfr[0], nfr[1]))
    for w_ in names:
        if w_ == 'act':
            for fc in (1, 0):
                if not nfr[fc]:
                    continue
                print('\n== %s frame: guest instructions, block entries and interrupts a frame by activity' % cn[fc])
                print('cpu activity             irqs   blocks    insns  insns/irq')
                for k in (0, 1):
                    acts = sorted(set(a for (f, c, a) in tr.A if f == fc and c == k), key=cpu_ctx.act_key)
                    for a in acts:
                        ni = tr.AI[(fc, k, a)]
                        print('%d %-20s %8.2f %8.1f %8.1f %9s' % (k, a, ni / nfr[fc], tr.AE[(fc, k, a)] / nfr[fc], tr.A[(fc, k, a)] / nfr[fc],
                                                               '%.1f' % (tr.A[(fc, k, a)] / ni) if ni else ''))
                    print('%d %-20s %8.2f %8.1f %8.1f' % (k, 'total', sum(v for (f, c, a), v in tr.AI.items() if f == fc and c == k) / nfr[fc],
                                                       sum(v for (f, c, a), v in tr.AE.items() if f == fc and c == k) / nfr[fc],
                                                       sum(v for (f, c, a), v in tr.A.items() if f == fc and c == k) / nfr[fc]))
        elif w_ == 'irq' or w_ == 'wake7':
            for fc in (1, 0):
                if not nfr[fc]:
                    continue
                print('\n== %s frame: interrupt responses (entry to the return to thread level; /chained: the next interrupt came first)' % cn[fc])
                print('   distinct = different sequences of blocks and I/O accesses with their values; "no values" = the same without the I/O values')
                print('cpu activity                   a frame  distinct  top1%  top3% top10%   insns(top1)  io(top1) | no values: distinct top1% top3%')
                for k in (0, 1):
                    for (f, a), c in sorted(tr.PATH[k].items()):
                        if f != fc:
                            continue
                        tot = sum(c.values())
                        mc = c.most_common(10)
                        t1 = mc[0][1]
                        t3 = sum(v for _, v in mc[:3])
                        t10 = sum(v for _, v in mc)
                        ln = tr.PLEN[(k, mc[0][0])]
                        cb = tr.PATHB[k][(f, a)]
                        mb = cb.most_common(3)
                        print('%d %-26s %8.2f %9d %6.1f %6.1f %6.1f %12d %9d | %19d %5.1f %5.1f' % (
                            k, a, tot / nfr[fc], len(c), 100.0 * t1 / tot, 100.0 * t3 / tot, 100.0 * t10 / tot, ln[0], ln[1],
                            len(cb), 100.0 * mb[0][1] / tot, 100.0 * sum(v for _, v in mb) / tot))
        elif w_ == 'io':
            for fc in (1, 0):
                if not nfr[fc]:
                    continue
                print('\n== %s frame: I/O accesses a frame by register (reads, writes)' % cn[fc])
                for k in (0, 1):
                    regs = collections.defaultdict(lambda: [0, 0])
                    for (f, c, t, a), v in tr.IO.items():
                        if f == fc and c == k:
                            regs[a][0 if t == T_R else 1] += v
                    tot = sum(r[0] + r[1] for r in regs.values())
                    print('cpu %d: %.1f accesses a frame; by activity: ' % (k, tot / nfr[fc]) + '  '.join(
                        '%s %.1f' % (a, v / nfr[fc]) for (f, c, a), v in sorted(tr.IOA.items(), key=lambda z: -z[1]) if f == fc and c == k))
                    for a, r in sorted(regs.items(), key=lambda z: -(z[1][0] + z[1][1]))[:int(arg.get('io', 40))]:
                        print('   %08x  r %8.2f  w %8.2f' % (a, r[0] / nfr[fc], r[1] / nfr[fc]))
        elif w_ == 'threads':
            for fc in (1, 0):
                if not nfr[fc]:
                    continue
                print('\n== %s frame: thread-level stack changes a frame (stack id = sp >> %d)' % (cn[fc], tr.shift))
                for k in (0, 1):
                    print('cpu %d: %.2f a frame' % (k, tr.SW[(fc, k)] / nfr[fc]))
                    for (f, c, a, b), v in sorted(tr.SWP.items(), key=lambda z: -z[1]):
                        if f == fc and c == k and v / nfr[fc] >= 0.05:
                            print('    %07x000 -> %07x000  %8.2f' % (a << (tr.shift - 12), b << (tr.shift - 12), v / nfr[fc]))
        elif w_ == 'loops':
            for fc in (1, 0):
                if not nfr[fc]:
                    continue
                print('\n== %s frame: blocks that follow themselves (loops of one block), a frame' % cn[fc])
                print('cpu key       repeats    insns  insns/pass')
                rows = sorted(((v, k) for k, v in tr.LOOP.items() if k[0] == fc), reverse=True)[:int(arg.get('loops', 25))]
                for v, (f, k, key) in rows:
                    print('%d   %08x %8.1f %8.1f %8.1f' % (k, key, v / nfr[fc], tr.BK[(f, k, key)] / nfr[fc], tr.BK[(f, k, key)] / tr.BE[(f, k, key)]))
        elif w_ == 'routines':
            ra = arg.get('routines', '30').split(',')
            top = int(ra[0])
            by_incl = len(ra) > 1 and ra[1] == 'incl'
            ent = {}
            for k in (0, 1):
                ent[k] = [sorted(key for (c, key) in tr.CALLS if c == k and not key & 1), sorted(key for (c, key) in tr.CALLS if c == k and key & 1)]
            tot, by = block_costs(P, tr) if P else ({}, {})
            for fc in (1, 0):
                if not nfr[fc]:
                    continue
                R = collections.defaultdict(collections.Counter)
                for (f, k, key), v in tr.BK.items():
                    if f != fc:
                        continue
                    r = (k, routine_of(ent[k], key))
                    R[r]['ginsns'] += v
                    R[r]['entries'] += tr.BE[(f, k, key)]
                    R[r]['blocks'] += 1
                    for m, c in by.get((f, k, key), {}).items():
                        R[r][m] += c
                    R[r]['cyc'] += tot.get((f, k, key), 0)
                RA = collections.defaultdict(collections.Counter)
                for (f, k, a, key), v in tr.BKA.items():
                    if f == fc:
                        RA[(k, routine_of(ent[k], key))][a] += v
                allc = sum(r['cyc'] for r in R.values())
                print('\n== %s frame: guest routines by model cycles a frame (own blocks + their stubs and C helpers; %.3f ms in all, %d routines)' % (
                    cn[fc], allc / nfr[fc] / (mhz * 1000.0), len(R)))
                print('cpu routine   blks  calls   g.insns  h.insns   cycles      ms  cum%  cyc/gi |   code    mem  indir   disp    irq    msr     io  other | incl.ms  where (share of its guest instructions)')
                run_ = 0
                order = sorted(R.items(), key=lambda z: -z[1]['cyc'])
                if by_incl:
                    order = sorted(R.items(), key=lambda z: -tr.INC[(fc, z[0][0], z[0][1])])
                for r, c in order[:top]:
                    run_ += c['cyc']
                    mem = c['mem-fast'] + c['mem-slow'] + c['mem-block']
                    oth = c['cyc'] - c['code'] - mem - c['indirect'] - c['dispatch'] - c['irq'] - c['msr'] - c['io']
                    wh = ' '.join('%s %.0f%%' % (a, 100.0 * v / max(c['ginsns'], 1)) for a, v in RA[r].most_common(3))
                    print('%d   %08x %4d %6.1f %9.1f %8.0f %8.0f %7.3f %5.1f %7.1f | %6.0f %6.0f %6.0f %6.0f %6.0f %6.0f %6.0f %6.0f | %7.3f  %s' % (
                        r[0], r[1], c['blocks'], tr.INCN[(fc, r[0], r[1])] / nfr[fc], c['ginsns'] / nfr[fc], c['insns'] / nfr[fc], c['cyc'] / nfr[fc],
                        c['cyc'] / nfr[fc] / (mhz * 1000.0), 100.0 * run_ / max(allc, 1), c['cyc'] / max(c['ginsns'], 1), c['code'] / nfr[fc], mem / nfr[fc],
                        c['indirect'] / nfr[fc], c['dispatch'] / nfr[fc], c['irq'] / nfr[fc], c['msr'] / nfr[fc], c['io'] / nfr[fc], oth / nfr[fc],
                        tr.INC[(fc, r[0], r[1])] / nfr[fc] / (mhz * 1000.0), wh))
        else:
            print('unknown table: ' + w_)
            return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
