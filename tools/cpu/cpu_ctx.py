#!/usr/bin/env python3
"""The guest-context profile's tables (dec05, lane cpuprof): where the model's cycles of a drawing frame and of an idle
frame go, by guest activity and by mechanism.

    python3 tools/cpu/cpu_ctx.py RUN [what...]          RUN = a run directory of tools/cpu/cpu_ctx_run.sh
        what: act    by guest activity x mechanism, model ms a frame (default); acti: the same in host instructions
              mech   by mechanism, with the functions of each
              funcs  the functions of one activity:  funcs=ACTIVITY[,N]
              blocks the guest blocks by cycles (their code + the stubs and C helpers they call):  blocks=N[,ACTIVITY]
              owner  the host functions that ran for the guest blocks in an address range:  owner=LO-HI[,N]  (hex)
              irq    one interrupt response of each class: the handler's own work and the entry / exit mechanics
              floors=RUN2[,RUN3...]  this run beside what-if runs of the same scene (TIMINGS isize= / dsize=)
              check  the sums against model.out.heavy / model.out.light
        mhz=396 (the model clock), cpu=0|1 limits act/funcs/blocks to one CPU

RUN/model.out.ctx comes from the ARM926 plugin (tools/calc_speed/arm926.c, "ctx"): every instruction's cycles are in
one row keyed (cpu, context, owner block, host function). "cpu" is the CPU whose block ran last, so the scheduler, the
renderers and the frontend are charged to whichever CPU ran before them: this script reports those subsystems by
bucket (tools/speed/buckets.txt) and keeps the context split for the CPU-side mechanisms only.

Activities (per CPU):
    thread      thread level (USR / SYS mode, no interrupt being served)
    idle-tail   thread level between a wake interrupt's return and the next interrupt that found the CPU halted again:
                on the ARM9 the SDK's "the handler woke the waiting thread; it looks, finds nothing, sleeps again"
    irq:NAME    from the interrupt's entry (the scheduler task that raises it) to the return to USR / SYS mode
    irq:NAME+w  the same when the interrupt found the CPU halted
The ARM7's thread level is split by the interrupt that last woke it: tail<NAME is the run from that interrupt's return
to the next halt (its whole answer to the wake), thread<NAME a run that another interrupt cut.
"""
import bisect
import collections
import os
import re
import sys

IRQ = {0: 'vblank', 1: 'hblank', 2: 'vcount', 3: 'timer0', 4: 'timer1', 5: 'timer2', 6: 'timer3', 7: 'rtc', 8: 'dma0',
       9: 'dma1', 10: 'dma2', 11: 'dma3', 12: 'keypad', 13: 'gbaslot', 16: 'ipcsync', 17: 'ipc-send', 18: 'ipc-recv',
       19: 'cart', 20: 'cart-ireq', 21: 'gxfifo', 22: 'hinge', 23: 'spi', 24: 'wifi', 60: 'none', 61: 'unknown',
       62: 'none-yet'}

# The mechanisms: NAME, REGEX on the function's symbol (first match wins). BLK/ARENA are the plugin's pseudo functions.
MECH = [
    ('code', r'^BLK[97]$'),
    ('mem-fast', r'^stub[97]_(ld|lds|st)(8|16|32)(_load)?$'),
    ('mem-block', r'^stub[97]_blk[rw]u?$|^stub_blk_slow$|^jit_c_blk|^jit_g_blk|^jit_blk'),
    ('mem-slow', r'^stub_mem_slow$|^stub_slow_exit$|^jit_c_mem|^stub_log_st|^stub7_cw|^jit_g_(read|write)(8|16|32)?$|^jit_mem_|^jit_tlb'),
    ('indirect', r'^stub_ind_'),
    ('dispatch', r'^stub_(run|enter|leave|hit|ret0|exit_direct|inval_[cu]|fallback)$|^jit_drv_|^jit_step|^jit_pc_exec|^jit_find|^jit_lookup|^jit_run|^jit_enter|^jit_dispatch'
                 r'|^jit_(block_at|exit_at|site_fill|resume_peek)$|^interp_jit_(peek|find)$'),
    ('irq', r'^blk_on_interrupt|BlkGlue::interrupt|^jit_hle_irq|^stub_hleret$|^stub_eret$|finish_hle_irq|^jit_irq|Interpreter::(interrupt|sendInterrupt|setIrf|setIe|setIme|checkIrq)|^interp_g_(irq|finish)'),
    ('msr', r'^stub_(msrc|msrcf|mrs_spsr|msr_spsr)$|^jit_c_msr|^jit_msr|^interp_.*(cpsr|bank|mode)'),
    ('io', r'^ARENA[97]$|^stub_io(_x|blk)?$|^jit_g_(read|write)_i|^jit_g_io|^interp_g_(read|write)|^jit_io|^jit_g_|^jit_tk_'
           r'|Interpreter::(write|read)(Irf|Ie|Ime|PostFlg)'),
    ('translate', r'^jit_(tr|emit|compile|translate|gen|asm|scan|alloc|write_code|link|patch|block|zone|flush|map|an_)|^an_'
                  r'|^emit_|^classify|^interp_(decode|find_slow|link_page)|^thumb_to_arm$'),
    ('jit-c', r'^jit_'),
    ('swi', r'HleBios::|HleArm7::|^interp_g_swi|^hle_'),
    ('interp', r'(^(interp_|arm9_|arm7_|thumb_to_arm|thumb_class))|((^| )(Interpreter|Cp15|BlkGlue)::)'),
]
MECH_RE = [(n, re.compile(r)) for n, r in MECH]
CPU_MECH = [n for n, _ in MECH]
PSEUDO = {0x10: 'BLK9', 0x11: 'BLK7', 0x12: 'ARENA9', 0x13: 'ARENA7'}
EVENT = {0x20: 'irq', 0x21: 'resume', 0x22: 'entry', 0x23: 'leave'}


def read_symbols(path):
    syms = []
    for l in open(path):
        p = l.rstrip('\n').split(' ', 2)
        if len(p) == 3 and p[1] in 'tTwW':
            syms.append((int(p[0], 16), p[2]))
    syms.sort()
    return syms


def read_buckets():
    out = []
    here = os.path.dirname(os.path.abspath(__file__))
    for l in open(os.path.join(here, '..', 'speed', 'buckets.txt')):
        if l.strip() and not l.startswith('#'):
            short, name, rx = l.split(None, 2)
            out.append((short, re.compile(rx.strip())))
    return out


class Profile:
    def __init__(self, run, mhz=396.0):
        self.run = run
        self.mhz = mhz
        self.syms = read_symbols(os.path.join(run, 'symbols.txt'))
        self.addrs = [a for a, _ in self.syms]
        self.buckets = read_buckets()
        self.keys = {}          # block P -> guest key
        mp = os.path.join(run, 'jit.map')
        if os.path.exists(mp):
            for l in open(mp):
                if l.startswith('b '):
                    p = l.split()
                    self.keys[int(p[2], 16)] = (int(p[1]), int(p[4], 16), int(p[5]), int(p[3]))
        f = open(os.path.join(run, 'model.out.ctx'))
        h = f.readline().split()
        self.header = h
        self.frames = {'light': int(h[5]), 'heavy': int(h[6])}
        self.rows = []          # (cpu, ctx, owner, funcname, [light 4], [heavy 4])
        self.events = []        # (cpu, ctx, owner, event, light count, heavy count)
        self._fn = {}
        self._mech = {}
        for l in f:
            if l[0] == '#':
                continue
            p = l.split()
            cpu, cx, owner, func = int(p[0]), int(p[1], 16), int(p[2], 16), int(p[3], 16)
            v = [int(x) for x in p[4:]]
            if func in EVENT:
                self.events.append((cpu, cx, owner, EVENT[func], v[0], v[4]))
            else:
                self.rows.append((cpu, cx, owner, self.fname(func), v[0:4], v[4:8]))

    def fname(self, f):
        n = self._fn.get(f)
        if n is None:
            if f in PSEUDO:
                n = PSEUDO[f]
            else:
                i = bisect.bisect_right(self.addrs, f) - 1
                n = self.syms[i][1] if i >= 0 else '?'
            self._fn[f] = n
        return n

    def mech(self, name):
        """the mechanism of a function: a CPU-side one, or '=' + its subsystem bucket"""
        m = self._mech.get(name)
        if m is None:
            m = None
            for n, r in MECH_RE:
                if r.search(name):
                    m = n
                    break
            if m is None:
                m = '=other'
                for short, r in self.buckets:
                    if r.search(name):
                        m = '=' + short
                        break
            self._mech[name] = m
        return m

    @staticmethod
    def activity(cpu, cx):
        ep, bit6, c = cx >> 7, (cx >> 6) & 1, cx & 63
        if c == 0:
            if cpu == 1:
                return ('tail<' if bit6 else 'thread<') + (IRQ.get(ep, 'irq%d' % ep) if ep != 63 else '?')
            return 'idle-tail' if bit6 else 'thread'
        return 'irq:' + IRQ.get(c - 1, 'irq%d' % (c - 1)) + ('+w' if bit6 else '')

    def ms(self, cycles, cls):
        return cycles / self.frames[cls] / (self.mhz * 1000.0)


def table_check(P):
    for cls in ('light', 'heavy'):
        i = 0 if cls == 'light' else 1
        t = [0, 0, 0, 0]
        for r in P.rows:
            for j in range(4):
                t[j] += r[4 + i][j]
        n = P.frames[cls]
        mo = os.path.join(P.run, 'model.out.' + cls)
        ref = ''
        if os.path.exists(mo):
            ins = cyc = 0
            seen = False
            for l in open(mo):
                if seen:
                    p = l.split()
                    if len(p) == 3:
                        ins += int(p[1])
                        cyc += int(p[2])
                elif l.strip() == 'pcs':
                    seen = True
            ref = '   model.out.%s per-pc sums: %d insns %d cycles a frame (%.3f ms)' % (cls, ins / n, cyc / n, P.ms(cyc, cls))
        print('%-5s %3d frames: ctx rows sum to %d insns %d cycles a frame (%.3f ms), imiss %d dmiss %d%s' % (
            cls, n, t[0] / n, t[1] / n, P.ms(t[1], cls), t[2] / n, t[3] / n, ref))


ACT_ORDER = ['thread', 'idle-tail']


def act_key(a):
    if a in ACT_ORDER:
        return (0, ACT_ORDER.index(a), a)
    if a.startswith('thread') or a.startswith('tail'):
        return (1, 0, a)
    return (2, 0, a)


def table_act(P, only_cpu=None, units=(('model ms', 1, '%8.3f'),)):
    """activities x mechanisms: model ms a frame; then instructions"""
    for cls in ('heavy', 'light'):
        i = 0 if cls == 'light' else 1
        n = P.frames[cls]
        if not n:
            continue
        cell = collections.Counter()
        cnt = collections.Counter()
        other = collections.Counter()
        for cpu, cx, owner, fn, lv, hv in P.rows:
            v = (lv, hv)[i]
            m = P.mech(fn)
            if m[0] == '=':
                other[m[1:]] += v[1]
                other[(m[1:], 'i')] += v[0]
                m = '(rest)'
            a = (cpu, P.activity(cpu, cx))
            for j in range(4):
                cell[(a, m, j)] += v[j]
                cell[(a, 'all', j)] += v[j]
        for cpu, cx, owner, ev, lc, hc in P.events:
            cnt[((cpu, P.activity(cpu, cx)), '#' + ev)] += (lc, hc)[i]
        acts = sorted(set(k[0] for k in cell), key=lambda a: (a[0],) + act_key(a[1]))
        cols = CPU_MECH + ['(rest)']
        cols = [c for c in cols if any(cell[(a, c, 1)] for a in acts)]
        for unit, j, fmt in units:
            print('\n== %s frame (%d frames): %s a frame by guest activity (rows) and mechanism (columns)' % (
                {'heavy': 'drawing', 'light': 'idle'}[cls], n, unit))
            print('%-22s %7s %7s %8s ' % ('cpu activity', 'irqs', 'blocks', 'cpu-side') + ' '.join('%8s' % c[:8] for c in cols))
            tot = collections.Counter()
            for a in acts:
                if only_cpu is not None and a[0] != only_cpu:
                    continue
                side = sum(cell[(a, c, j)] for c in CPU_MECH)
                if not side and not cell[(a, '(rest)', j)]:
                    continue
                div = n * (P.mhz * 1000.0 if j == 1 else 1)
                print('%d %-20s %7.2f %7.0f ' % (a[0], a[1], cnt[(a, '#irq')] / n, cnt[(a, '#entry')] / n) + fmt % (side / div) + ' ' +
                      ' '.join(fmt % (cell[(a, c, j)] / div) for c in cols))
                tot['side'] += side
                for c in cols:
                    tot[c] += cell[(a, c, j)]
                tot['#irq'] += cnt[(a, '#irq')]
                tot['#entry'] += cnt[(a, '#entry')]
            div = n * (P.mhz * 1000.0 if j == 1 else 1)
            print('  %-20s %7.2f %7.0f ' % ('total', tot['#irq'] / n, tot['#entry'] / n) + fmt % (tot['side'] / div) + ' ' +
                  ' '.join(fmt % (tot[c] / div) for c in cols))
        print('\n   (rest) by subsystem, model ms a frame (instructions): ' + '  '.join(
            '%s %.3f (%d)' % (k, P.ms(v, cls), other[(k, 'i')] / n) for k, v in sorted(
                ((k, v) for k, v in other.items() if not isinstance(k, tuple)), key=lambda z: -z[1])))


def table_mech(P, top=12):
    for cls in ('heavy', 'light'):
        i = 0 if cls == 'light' else 1
        n = P.frames[cls]
        mt = collections.defaultdict(lambda: [0, 0, 0, 0])
        ft = collections.defaultdict(lambda: [0, 0, 0, 0])
        for cpu, cx, owner, fn, lv, hv in P.rows:
            v = (lv, hv)[i]
            m = P.mech(fn)
            for j in range(4):
                mt[m][j] += v[j]
                ft[(m, fn)][j] += v[j]
        print('\n== %s frame: by mechanism, a frame (functions under each)' % {'heavy': 'drawing', 'light': 'idle'}[cls])
        print('%-34s %10s %10s %8s %7s %8s %8s' % ('mechanism / function', 'insns', 'cycles', 'ms', 'cyc/in', 'imiss', 'dmiss'))
        for m, v in sorted(mt.items(), key=lambda z: -z[1][1]):
            if not v[0]:
                continue
            print('%-34s %10.0f %10.0f %8.3f %7.2f %8.1f %8.1f' % (m, v[0] / n, v[1] / n, P.ms(v[1], cls), v[1] / max(v[0], 1), v[2] / n, v[3] / n))
            fs = sorted(((k[1], x) for k, x in ft.items() if k[0] == m), key=lambda z: -z[1][1])
            for fn, x in fs[:top]:
                if x[1] * 200 < v[1] or (m[0] == '=' and x[1] / n < 20000):
                    continue
                print('    %-30s %10.0f %10.0f %8.3f %7.2f %8.1f %8.1f' % (fn[:30], x[0] / n, x[1] / n, P.ms(x[1], cls), x[1] / max(x[0], 1), x[2] / n, x[3] / n))


def table_funcs(P, act, top=40, only_cpu=None):
    for cls in ('heavy', 'light'):
        i = 0 if cls == 'light' else 1
        n = P.frames[cls]
        ft = collections.defaultdict(lambda: [0, 0, 0, 0])
        for cpu, cx, owner, fn, lv, hv in P.rows:
            if only_cpu is not None and cpu != only_cpu:
                continue
            if P.activity(cpu, cx) != act:
                continue
            v = (lv, hv)[i]
            for j in range(4):
                ft[fn][j] += v[j]
        ev = collections.Counter()
        for cpu, cx, owner, e, lc, hc in P.events:
            if (only_cpu is None or cpu == only_cpu) and P.activity(cpu, cx) == act:
                ev[e] += (lc, hc)[i]
        tot = sum(x[1] for x in ft.values())
        print('\n== %s frame, activity %s: %.2f irqs, %.0f block entries, %.3f ms a frame' % (
            {'heavy': 'drawing', 'light': 'idle'}[cls], act, ev['irq'] / n, ev['entry'] / n, P.ms(tot, cls)))
        print('%-34s %-9s %10s %10s %8s %7s %8s %8s' % ('function', 'mechanism', 'insns', 'cycles', 'ms', 'cyc/in', 'imiss', 'dmiss'))
        for fn, x in sorted(ft.items(), key=lambda z: -z[1][1])[:top]:
            if not x[0]:
                continue
            print('%-34s %-9s %10.1f %10.1f %8.3f %7.2f %8.1f %8.1f' % (fn[:34], P.mech(fn)[:9], x[0] / n, x[1] / n, P.ms(x[1], cls), x[1] / max(x[0], 1), x[2] / n, x[3] / n))


def table_owner(P, lo, hi, top=30, only_cpu=None):
    """the host functions that ran for the guest blocks whose address is in [lo, hi]"""
    for cls in ('heavy', 'light'):
        i = 0 if cls == 'light' else 1
        n = P.frames[cls]
        ft = collections.defaultdict(lambda: [0, 0, 0, 0])
        at = collections.Counter()
        for cpu, cx, owner, fn, lv, hv in P.rows:
            k = P.keys.get(owner)
            if not k or not lo <= (k[1] & ~1) <= hi or (only_cpu is not None and k[0] != only_cpu):
                continue
            v = (lv, hv)[i]
            for j in range(4):
                ft[fn][j] += v[j]
            at[P.activity(cpu, cx)] += v[1]
        tot = sum(x[1] for x in ft.values())
        print('\n== %s frame, guest blocks %08x-%08x: %.3f ms a frame; by activity: %s' % (
            {'heavy': 'drawing', 'light': 'idle'}[cls], lo, hi, P.ms(tot, cls), '  '.join('%s %.3f' % (a, P.ms(c, cls)) for a, c in at.most_common(6))))
        print('%-34s %-9s %10s %10s %8s %7s %8s %8s' % ('function', 'mechanism', 'insns', 'cycles', 'ms', 'cyc/in', 'imiss', 'dmiss'))
        for fn, x in sorted(ft.items(), key=lambda z: -z[1][1])[:top]:
            if x[0]:
                print('%-34s %-9s %10.1f %10.1f %8.3f %7.2f %8.1f %8.1f' % (fn[:34], P.mech(fn)[:9], x[0] / n, x[1] / n, P.ms(x[1], cls), x[1] / max(x[0], 1), x[2] / n, x[3] / n))


def table_irq(P):
    """each interrupt class: what one response costs, the entry / exit mechanics apart from the handler's own code"""
    own = ('code', 'mem-fast', 'mem-block', 'mem-slow', 'indirect', 'io')
    for cls in ('heavy', 'light'):
        i = 0 if cls == 'light' else 1
        n = P.frames[cls]
        if not n:
            continue
        cell = collections.Counter()
        cnt = collections.Counter()
        for cpu, cx, owner, fn, lv, hv in P.rows:
            a = (cpu, P.activity(cpu, cx))
            m = P.mech(fn)
            if m[0] == '=':
                continue
            v = (lv, hv)[i]
            g = 'own' if m in own else 'mech'
            cell[(a, g, 0)] += v[0]
            cell[(a, g, 1)] += v[1]
            cell[(a, m, 1)] += v[1]
        for cpu, cx, owner, ev, lc, hc in P.events:
            cnt[((cpu, P.activity(cpu, cx)), ev)] += (lc, hc)[i]
        print('\n== %s frame: one interrupt response (entry to the return to thread level), CPU-side mechanisms only' % {'heavy': 'drawing', 'light': 'idle'}[cls])
        print('   handler = its translated code, memory and indirect-branch stubs, I/O; mechanics = interrupt entry/exit, dispatcher, msr, C helpers, interpreter')
        print('cpu activity             a frame   ms/frame | per response: insns  cycles | handler: insns cycles | mechanics: insns cycles (irq  disp   msr  jit-c interp)')
        for a in sorted(set(k[0] for k in cell), key=lambda a: (a[0],) + act_key(a[1])):
            ni = cnt[(a, 'irq')]
            if not a[1].startswith('irq:') or ni < n * 0.5:
                continue
            ti = cell[(a, 'own', 0)] + cell[(a, 'mech', 0)]
            tc = cell[(a, 'own', 1)] + cell[(a, 'mech', 1)]
            print('%d %-20s %9.2f %10.3f | %18.0f %7.0f | %14.0f %6.0f | %16.0f %6.0f (%4.0f %5.0f %5.0f %5.0f %5.0f)' % (
                a[0], a[1], ni / n, P.ms(tc, cls), ti / ni, tc / ni, cell[(a, 'own', 0)] / ni, cell[(a, 'own', 1)] / ni,
                cell[(a, 'mech', 0)] / ni, cell[(a, 'mech', 1)] / ni, cell[(a, 'irq', 1)] / ni, cell[(a, 'dispatch', 1)] / ni,
                cell[(a, 'msr', 1)] / ni, (cell[(a, 'jit-c', 1)] + cell[(a, 'translate', 1)]) / ni, (cell[(a, 'interp', 1)] + cell[(a, 'swi', 1)]) / ni))


def table_floors(P, others):
    """the same scene under what-if caches (isize= / dsize=): model ms a frame by activity and by mechanism, side by side"""
    runs = [P] + others
    names = ['model'] + [os.path.basename(o.run.rstrip('/')) for o in others]
    for cls in ('heavy', 'light'):
        i = 0 if cls == 'light' else 1
        acts = []
        mechs = []
        for R in runs:
            a = collections.Counter()
            m = collections.Counter()
            for cpu, cx, owner, fn, lv, hv in R.rows:
                me = R.mech(fn)
                v = (lv, hv)[i]
                if me[0] == '=':
                    if me in ('=sched', '=io', '=dma', '=other', '=libc', '=div'):
                        m[me] += v[1]
                        m['(' + me[1:] + ' insns)'] = m.get('(' + me[1:] + ' insns)', 0) + v[0]
                    continue
                a[(cpu, R.activity(cpu, cx))] += v[1]
                a[(cpu, R.activity(cpu, cx), 'i')] += v[0]
                m[me] += v[1]
                m[(me, 'i')] += v[0]
            acts.append(a)
            mechs.append(m)
        n = P.frames[cls]
        print('\n== %s frame: CPU-side model ms a frame under each cache shape (the last column of a no-miss run is the instruction floor)' % {'heavy': 'drawing', 'light': 'idle'}[cls])
        print('%-24s %9s ' % ('cpu activity', 'insns') + ' '.join('%10s' % x[:10] for x in names))
        tot = [0] * len(runs)
        for a in sorted((k for k in acts[0] if len(k) == 2), key=lambda a: (a[0],) + act_key(a[1])):
            if P.ms(acts[0][a], cls) < 0.02:
                continue
            print('%d %-22s %9.0f ' % (a[0], a[1], acts[0][a + ('i',)] / n) + ' '.join('%10.3f' % R.ms(x[a], cls) for R, x in zip(runs, acts)))
        for j, x in enumerate(acts):
            tot[j] = sum(v for k, v in x.items() if len(k) == 2)
        print('  %-22s %9s ' % ('total (mechanisms)', '') + ' '.join('%10.3f' % R.ms(t, cls) for R, t in zip(runs, tot)))
        print('%-24s %9s ' % ('mechanism', 'insns') + ' '.join('%10s' % x[:10] for x in names))
        for me in sorted((k for k in mechs[0] if isinstance(k, str) and k[0] != '('), key=lambda k: -mechs[0][k]):
            ins = mechs[0][(me, 'i')] if me[0] != '=' else mechs[0]['(' + me[1:] + ' insns)']
            print('  %-22s %9.0f ' % (me, ins / n) + ' '.join('%10.3f' % R.ms(x[me], cls) for R, x in zip(runs, mechs)))


def table_blocks(P, top=40, act=None, only_cpu=None):
    for cls in ('heavy', 'light'):
        i = 0 if cls == 'light' else 1
        n = P.frames[cls]
        bt = collections.defaultdict(lambda: collections.Counter())
        for cpu, cx, owner, fn, lv, hv in P.rows:
            if only_cpu is not None and cpu != only_cpu:
                continue
            if act and P.activity(cpu, cx) != act:
                continue
            m = P.mech(fn)
            if m[0] == '=' or owner not in P.keys:
                continue
            v = (lv, hv)[i]
            b = bt[owner]
            b['cyc'] += v[1]
            b['ins'] += v[0]
            b[m] += v[1]
        ent = collections.Counter()
        for cpu, cx, owner, e, lc, hc in P.events:
            if e == 'entry' and (not act or P.activity(cpu, cx) == act):
                ent[owner] += (lc, hc)[i]
        print('\n== %s frame%s: guest blocks by model cycles a frame (own code + the stubs and C helpers it calls)' % (
            {'heavy': 'drawing', 'light': 'idle'}[cls], ', activity ' + act if act else ''))
        print('cpu guest-pc  recs  entries   insns  cycles      ms   code    mem  indir   disp    irq     io  other')
        for owner, b in sorted(bt.items(), key=lambda z: -z[1]['cyc'])[:top]:
            cpu, key, recs, _ = P.keys[owner]
            oth = b['cyc'] - b['code'] - b['mem-fast'] - b['mem-slow'] - b['mem-block'] - b['indirect'] - b['dispatch'] - b['irq'] - b['io']
            print('%d   %08x %4d %8.1f %7.0f %7.0f %7.3f %6.0f %6.0f %6.0f %6.0f %6.0f %6.0f %6.0f' % (
                cpu, key, recs, ent[owner] / n, b['ins'] / n, b['cyc'] / n, P.ms(b['cyc'], cls), b['code'] / n,
                (b['mem-fast'] + b['mem-slow'] + b['mem-block']) / n, b['indirect'] / n, b['dispatch'] / n, b['irq'] / n, b['io'] / n, oth / n))


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 1
    run = args[0]
    what = [a for a in args[1:] if not re.match(r'^(mhz|cpu)=', a)] or ['check', 'act']
    opt = dict(a.split('=', 1) for a in args[1:] if re.match(r'^(mhz|cpu)=', a))
    P = Profile(run, float(opt.get('mhz', 396)))
    cpu = int(opt['cpu']) if 'cpu' in opt else None
    print(' '.join(P.header))
    for w in what:
        if w == 'check':
            table_check(P)
        elif w == 'act':
            table_act(P, cpu)
        elif w == 'acti':
            table_act(P, cpu, (('host instructions', 0, '%8.0f'),))
        elif w.startswith('mech'):
            table_mech(P, int(w.split('=')[1]) if '=' in w else 12)
        elif w.startswith('funcs='):
            p = w[6:].split(',')
            table_funcs(P, p[0], int(p[1]) if len(p) > 1 else 40, cpu)
        elif w.startswith('owner='):
            p = w[6:].split(',')
            lo, hi = (int(x, 16) for x in p[0].split('-'))
            table_owner(P, lo, hi, int(p[1]) if len(p) > 1 else 30, cpu)
        elif w == 'irq':
            table_irq(P)
        elif w.startswith('floors='):
            table_floors(P, [Profile(r, float(opt.get('mhz', 396))) for r in w[7:].split(',')])
        elif w.startswith('blocks'):
            p = w.split('=')[1].split(',') if '=' in w else ['40']
            table_blocks(P, int(p[0]), p[1] if len(p) > 1 else None, cpu)
        else:
            print('unknown table: ' + w)
            return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
