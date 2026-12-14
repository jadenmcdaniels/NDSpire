#!/usr/bin/env python3
"""The ARM7's share of a frame (dec05, lane arm7): its wake episodes joined with the model's costs.

    python3 tools/cpu/arm7_map.py TRACE RUN [DUMP] [what...]
        TRACE  the -DCPUPROF_TRACE PC build's trace of the scene (tools/cpu/cpu_trace.py)
        RUN    the run directory of tools/cpu/cpu_ctx_run.sh for the same scene and arguments (frame classes, ctx costs)
        DUMP   the guest memory dump of the same PC run (CPUPROF_DUMP): names the SWIs and the Thumb / ARM classes
        what:  wakes     the ARM7's wake episodes a frame, by what woke it (the interrupt that found it halted; for an
                         IPC receive, the PXI tag of the first FIFO word it read): episodes, guest instructions in the
                         handler and at thread level, interrupts taken inside, ARM7 runs (maximal stretches of ARM7
                         blocks between two ARM9 blocks: the hand-overs), I/O accesses, model cycles and ms (each block
                         entry priced at its block's average CPU-side cycles per guest instruction from model.out.ctx)
               swis      the ARM7's SWIs a frame by number (from the dump), with the halts among them
               classes   the ARM7's executed guest instructions a frame by instruction class (Thumb formats, ARM
                         groups), from the trace's block entries and the dump; with RECMAP=FILE (an analysis build's
                         per-record host offsets) also the host words per class
               io        the ARM7's I/O accesses a frame by register family
               io7       the ARM7's I/O-path cost (slow stub to device) by family: each block's I/O-path cycles split
                         over the families of the accesses it made (RUN's model.out.ctx)
               ioregs    the ARM7's I/O accesses a frame by register, width and direction (the trace alone)
               mech[=N]  the ARM7's CPU-side model cost by mechanism (insns, cycles, fetch and data misses), the N
                         busiest host functions of each; with floors=RUN2,RUN3,RUN4 (what-if runs: isize=, dsize=, both)
                         the same cycles under each cache shape
An episode starts at an ARM7 interrupt that found the CPU halted and ends at the SWI that halts it again (or the next
such interrupt). Everything the ARM7 ran outside an episode (from the window's start to its first wake) is "lead".
"""
import collections
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cpu_ctx  # noqa: E402
import cpu_trace  # noqa: E402

T_B, T_F, T_I, T_Q, T_S, T_R, T_W = 66, 70, 73, 81, 83, 114, 119
IRQ = cpu_ctx.IRQ
PXI = {0: 'ex', 1: 'user0', 2: 'user1', 3: 'system', 4: 'nvram', 5: 'rtc', 6: 'touch', 7: 'sound', 8: 'pm', 9: 'mic',
       10: 'wm', 11: 'fs', 12: 'os', 13: 'ctrdg', 14: 'card', 15: 'wvr', 16: 'ctrdg-ex', 17: 'cardx'}


def read_dump(path):
    """{cpu: [(base, bytes)]} from the CPUPROF_DUMP file"""
    out = collections.defaultdict(list)
    if not path or not os.path.exists(path):
        return out
    d = open(path, 'rb').read()
    i = 0
    while i < len(d):
        j = d.index(b'\n', i)
        c, a, n = d[i:j].split()
        c, a, n = int(c), int(a, 16), int(n)
        out[c].append((a, d[j + 1:j + 1 + n]))
        i = j + 1 + n
    return out


def mem_get(dump, cpu, addr, size):
    for a, b in dump.get(cpu, []):
        if a <= addr and addr + size <= a + len(b):
            o = addr - a
            return int.from_bytes(b[o:o + size], 'little')
    return None


def io_family(a):
    a &= ~3
    if 0x04000400 <= a < 0x04000500:
        return 'sound channel %d' % ((a - 0x04000400) >> 4)
    if 0x04000500 <= a < 0x04000520:
        return 'sound control / capture'
    if 0x04000100 <= a < 0x04000110:
        return 'timers'
    if a in (0x04000208,):
        return 'IME'
    if a in (0x04000210,):
        return 'IE'
    if a in (0x04000214,):
        return 'IF'
    if 0x04000180 <= a < 0x04000190 or a == 0x04100000:
        return 'IPC (sync, FIFO)'
    if 0x040001c0 <= a < 0x040001c4:
        return 'SPI'
    if 0x04000134 <= a < 0x04000140:
        return 'RCNT / EXTKEYIN'
    if 0x04000130 <= a < 0x04000134:
        return 'KEYINPUT'
    if 0x04000138 <= a < 0x0400013c:
        return 'RTC'
    if 0x040000b0 <= a < 0x040000e0:
        return 'DMA'
    if 0x04000300 <= a < 0x04000310:
        return 'POSTFLG / HALTCNT / POWCNT'
    if 0x04000004 <= a < 0x04000008:
        return 'DISPSTAT / VCOUNT'
    return '%08x' % a


def thumb_class(hw):
    if hw >> 11 == 0b00011:
        return 'T add/sub reg/imm3'
    if hw >> 13 == 0:
        return 'T shift imm'
    if hw >> 13 == 1:
        return 'T mov/cmp/add/sub imm8'
    if hw >> 10 == 0b010000:
        return 'T alu reg'
    if hw >> 10 == 0b010001:
        op = (hw >> 8) & 3
        return 'T bx/blx reg' if op == 3 else 'T hi-reg add/cmp/mov'
    if hw >> 11 == 0b01001:
        return 'T ldr pc-rel (literal)'
    if hw >> 12 == 0b0101:
        return 'T ldr/str reg offset'
    if hw >> 13 == 0b011:
        return 'T ldr/str imm (word/byte)'
    if hw >> 12 == 0b1000:
        return 'T ldrh/strh imm'
    if hw >> 12 == 0b1001:
        return 'T ldr/str sp-rel'
    if hw >> 12 == 0b1010:
        return 'T add pc/sp'
    if hw >> 8 == 0b10110000:
        return 'T add sp imm'
    if hw >> 12 == 0b1011 and (hw >> 9) & 3 == 2:
        return 'T push/pop' + (' (pc)' if hw & 0x0900 == 0x0900 else '')
    if hw >> 12 == 0b1100:
        return 'T ldmia/stmia'
    if hw >> 8 == 0xDF:
        return 'T swi'
    if hw >> 12 == 0b1101:
        return 'T b<cond>'
    if hw >> 11 == 0b11100:
        return 'T b'
    if hw >> 11 == 0b11110:
        return 'T bl prefix'
    if hw >> 11 in (0b11111, 0b11101):
        return 'T bl/blx suffix'
    return 'T other'


def arm_class(w):
    c = w >> 28
    if c == 0xF:
        return 'A uncond (blx imm)'
    if w & 0x0FFFFFF0 == 0x012FFF10 or w & 0x0FFFFFF0 == 0x012FFF30:
        return 'A bx/blx reg'
    if w & 0x0FC000F0 == 0x00000090 or w & 0x0F8000F0 == 0x00800090:
        return 'A mul'
    if w & 0x0FB00000 == 0x01000000 or w & 0x0FB00000 == 0x01200000 or w & 0x0FB00000 == 0x03200000:
        return 'A mrs/msr'
    if w & 0x0E000090 == 0x00000090 and w & 0x60:
        return 'A ldrh/strh/ldrs'
    if w & 0x0C000000 == 0x00000000:
        return 'A alu' + ('' if c == 0xE else ' (cond)')
    if w & 0x0C000000 == 0x04000000:
        return 'A ldr/str' + (' pc' if (w >> 12) & 15 == 15 and w & (1 << 20) else '')
    if w & 0x0E000000 == 0x08000000:
        return 'A ldm/stm' + (' (pc)' if w & 0x8000 and w & (1 << 20) else '')
    if w & 0x0E000000 == 0x0A000000:
        return 'A b/bl' + ('' if c == 0xE else ' (cond)')
    if w & 0x0F000000 == 0x0F000000:
        return 'A swi'
    if w & 0x0F000010 == 0x0E000010:
        return 'A mcr/mrc'
    return 'A other'


def table_mech7(P, others, top):
    """the ARM7's rows of the ctx profile (cpu 1; the subsystems charged to it are left out) by mechanism"""
    runs = [P] + others
    for cls in ('heavy', 'light'):
        i = 0 if cls == 'light' else 1
        n = P.frames[cls]
        mts = []
        for R in runs:
            mt = collections.defaultdict(lambda: [0, 0, 0, 0])
            for cpu, cx, owner, fn, lv, hv in R.rows:
                if cpu != 1:
                    continue
                m = R.mech(fn)
                if m[0] == '=':
                    continue
                v = (lv, hv)[i]
                for j in range(4):
                    mt[m][j] += v[j]
                    mt[(m, fn)][j] += v[j]
                    mt['all'][j] += v[j]
            mts.append(mt)
        mt = mts[0]
        print('\n== %s frame: the ARM7 (cpu 1, CPU side) by mechanism, a frame%s' % (
            {'heavy': 'drawing', 'light': 'idle'}[cls], '' if not others else '; ms under ' + ', '.join(os.path.basename(o.run.rstrip('/')) for o in others)))
        print('%-34s %9s %10s %8s %7s %7s %7s %6s' % ('mechanism / function', 'insns', 'cycles', 'ms', 'cyc/in', 'imiss', 'dmiss', 'share') +
              ''.join(' %9s' % os.path.basename(o.run.rstrip('/'))[-9:] for o in others))
        tot = mt['all'][1]
        for m, v in sorted(((k, x) for k, x in mt.items() if isinstance(k, str)), key=lambda z: -z[1][1]):
            print('%-34s %9.0f %10.0f %8.3f %7.2f %7.1f %7.1f %5.1f%%' % (m, v[0] / n, v[1] / n, P.ms(v[1], cls), v[1] / max(v[0], 1), v[2] / n, v[3] / n,
                                                                       100.0 * v[1] / max(tot, 1)) +
                  ''.join(' %9.3f' % R.ms(x[m][1], cls) for R, x in zip(others, mts[1:])))
            if m == 'all':
                continue
            fs = sorted(((k[1], x) for k, x in mt.items() if not isinstance(k, str) and k[0] == m), key=lambda z: -z[1][1])
            for fn, x in fs[:top]:
                if x[1] * 100 < v[1]:
                    continue
                print('    %-30s %9.0f %10.0f %8.3f %7.2f %7.1f %7.1f' % (fn[:30], x[0] / n, x[1] / n, P.ms(x[1], cls), x[1] / max(x[0], 1), x[2] / n, x[3] / n) +
                      ''.join(' %9.3f' % R.ms(y[(m, fn)][1], cls) for R, y in zip(others, mts[1:])))


IOFN = ('stub_mem_slow', 'jit_c_mem', 'jit_g_', 'interp_g_read', 'interp_g_write', 'ARENA7', 'stub_io', 'jit_tk_', 'jit_io',
        'Memory::io', 'Memory::readFallback', 'Memory::writeFallback', 'Spu::', 'Timers::', 'Ipc::', 'Spi::', 'Rtc::',
        'Interpreter::writeIrf', 'Interpreter::writeIe', 'Interpreter::writeIme', 'Interpreter::readIrf',
        'Interpreter::readIe', 'Interpreter::readIme', 'Interpreter::writePostFlg', 'Interpreter::writeHaltCnt',
        'Input::', 'Memory::writeWramCnt', 'unsigned char Memory::io', 'unsigned short Memory::io', 'unsigned int Memory::io',
        'void Memory::io', 'unsigned char Memory::readFallback', 'unsigned short Memory::readFallback',
        'unsigned int Memory::readFallback', 'void Memory::writeFallback')


def is_io_fn(fn):
    return any(fn.startswith(x) for x in IOFN)


def table_io7(P, tr, nfr, mhz):
    """the ARM7's I/O path cost (every function from the slow memory stub to the device) by register family: each
    block's I/O-path cycles split over the families of the accesses it made (trace)"""
    cost = collections.Counter()       # (fc, key) -> I/O path cycles
    cins = collections.Counter()
    fnc = collections.Counter()
    for cpu, cx, owner, fn, lv, hv in P.rows:
        if cpu != 1 or owner not in P.keys or not is_io_fn(fn):
            continue
        key = P.keys[owner][1]
        for f, v in ((0, lv), (1, hv)):
            cost[(f, key)] += v[1]
            cins[(f, key)] += v[0]
            fnc[(f, fn)] += v[1]
    acc = collections.Counter()        # (fc, key, family, path) -> accesses
    w, n = tr.w, tr.n
    pend = []
    fidx, fc = -1, 0
    for i in range(n):
        x = w[4 * i + 3]
        t = x >> 24
        if t == T_F:
            fidx += 1
            if fidx >= len(tr.cls):
                break
            fc = tr.cls[fidx]
            continue
        if fidx < 0 or not (x >> 23) & 1:
            continue
        if t == T_R or t == T_W:
            pend.append((io_family(w[4 * i]), 'r' if t == T_R else 'w'))
        elif t == T_B:
            key = w[4 * i]
            for fam, rw in pend:
                acc[(fc, key, fam, rw)] += 1
            pend = []
    for f in (1, 0):
        if not nfr[f]:
            continue
        fam = collections.defaultdict(lambda: [0, 0, 0.0, 0.0])
        keys_with_io = set()
        for (ff, key, a, rw), v in acc.items():
            if ff == f:
                keys_with_io.add(key)
        for key in keys_with_io:
            tot = sum(v for (ff, k2, a, rw), v in acc.items() if ff == f and k2 == key)
            for (ff, k2, a, rw), v in acc.items():
                if ff == f and k2 == key:
                    fam[a][0 if rw == 'r' else 1] += v
                    fam[a][2] += cost[(f, key)] * v / tot
                    fam[a][3] += cins[(f, key)] * v / tot
        allc = sum(v for (ff, k), v in cost.items() if ff == f)
        withio = sum(cost[(f, k)] for k in keys_with_io)
        print('\n== %s frame: the ARM7\'s I/O path (stubs\' slow exits, C paths, thunks, device functions) by register family, a frame' % (
            {0: 'idle', 1: 'drawing'}[f]))
        print('   %.3f ms in all; %.3f ms in blocks with no I/O access in the trace (code-page and other slow stores)' % (
            allc / nfr[f] / (mhz * 1000), (allc - withio) / nfr[f] / (mhz * 1000)))
        print('   %-26s %8s %8s %9s %9s %8s %8s' % ('family', 'reads', 'writes', 'h.insns', 'cycles', 'cyc/acc', 'ms'))
        for a, (r, w2, c, hi) in sorted(fam.items(), key=lambda z: -z[1][2]):
            print('   %-26s %8.2f %8.2f %9.0f %9.0f %8.0f %8.3f' % (a, r / nfr[f], w2 / nfr[f], hi / nfr[f], c / nfr[f], c / max(r + w2, 1),
                                                                 c / nfr[f] / (mhz * 1000)))
        print('   functions:')
        for (ff, fn), c in sorted(fnc.items(), key=lambda z: -z[1]):
            if ff == f and c / nfr[f] > 2000:
                print('      %-50s %9.0f cycles %.3f ms' % (fn[:50], c / nfr[f], c / nfr[f] / (mhz * 1000)))


def table_ioregs(tr, nfr, top=200):
    """the ARM7's I/O accesses a frame by register, width and direction (the PC trace's 'r' / 'w' records: every access
    that reached interp_g_read / interp_g_write, which on the PC build is every one), per frame class, grouped by family"""
    acc = collections.Counter()        # (fc, family, addr, size, rw) -> accesses
    w, n = tr.w, tr.n
    fidx, fc = -1, 0
    for i in range(n):
        x = w[4 * i + 3]
        t = x >> 24
        if t == T_F:
            fidx += 1
            if fidx >= len(tr.cls):
                break
            fc = tr.cls[fidx]
            continue
        if fidx < 0 or not (x >> 23) & 1 or (t != T_R and t != T_W):
            continue
        a = w[4 * i]
        acc[(fc, io_family(a), a, x & 0xFFFF, 'r' if t == T_R else 'w')] += 1
    for f in (1, 0):
        if not nfr[f]:
            continue
        print('\n== %s frame (%d frames): the ARM7\'s I/O accesses a frame by register, width (bytes) and direction' % (
            {0: 'idle', 1: 'drawing'}[f], nfr[f]))
        fam = collections.Counter()
        for (ff, fa, a, sz, rw), v in acc.items():
            if ff == f:
                fam[fa] += v
        for fa, tot in sorted(fam.items(), key=lambda z: -z[1]):
            rows = sorted(((a, sz, rw, v) for (ff, f2, a, sz, rw), v in acc.items() if ff == f and f2 == fa), key=lambda z: -z[3])
            print('   %-26s %8.2f a frame' % (fa, tot / nfr[f]))
            for a, sz, rw, v in rows[:top]:
                if v / nfr[f] >= 0.05:
                    print('      %08x %s%d %8.2f' % (a, rw, sz * 8, v / nfr[f]))


def main():
    args = sys.argv[1:]
    if len(args) < 2:
        print(__doc__)
        return 1
    trace_path, run = args[0], args[1]
    rest = args[2:]
    dump_path = None
    if rest and os.path.exists(rest[0]):
        dump_path = rest[0]
        rest = rest[1:]
    what = rest or ['wakes']
    mhz = 396.0
    opt = {a.split('=')[0]: a.split('=', 1)[1] for a in what if '=' in a}
    what = [a.split('=')[0] for a in what]
    if what == ['ioregs']:
        tr = cpu_trace.Trace(trace_path, run)
        nfr = [sum(1 for c in tr.cls if c == 0), sum(1 for c in tr.cls if c == 1)]
        table_ioregs(tr, nfr)
        return 0
    if what == ['io7']:
        P = cpu_ctx.Profile(run, mhz)
        tr = cpu_trace.Trace(trace_path, run)
        nfr = [sum(1 for c in tr.cls if c == 0), sum(1 for c in tr.cls if c == 1)]
        table_io7(P, tr, nfr, mhz)
        return 0
    if what == ['mech'] or what == ['mech', 'floors']:
        P = cpu_ctx.Profile(run, mhz)
        others = [cpu_ctx.Profile(o, mhz) for o in opt['floors'].split(',')] if 'floors' in opt else []
        table_mech7(P, others, int(opt.get('mech', 8)))
        return 0
    tr = cpu_trace.Trace(trace_path, run)
    cls_of = tr.cls
    dump = read_dump(dump_path)
    P = cpu_ctx.Profile(run, mhz) if os.path.exists(os.path.join(run, 'model.out.ctx')) else None
    cpi = {}
    cpim = {}
    if P:
        # the ARM9's interrupt replay (BlkGlue::memo_*, jit_memo_ok) runs from the event loop and is charged to whichever
        # CPU ran last: when that is the ARM7 it is not the ARM7's work. Its rows are left out here (and counted).
        memo = [0, 0]
        keep = []
        for r in P.rows:
            if r[3].startswith('BlkGlue::memo_') or r[3].startswith('jit_memo'):
                if r[0] == 1:
                    memo[0] += r[4][1]
                    memo[1] += r[5][1]
                continue
            keep.append(r)
        P.rows = keep
        print('left out: the ARM9 replay charged to the ARM7, %.3f ms a drawing frame, %.3f ms an idle frame' % (
            P.ms(memo[1], 'heavy') if P.frames['heavy'] else 0.0, P.ms(memo[0], 'light') if P.frames['light'] else 0.0))
        tr.walk()
        tot, by = cpu_trace.block_costs(P, tr)
        cpi = {k: v / tr.BK[k] for k, v in tot.items() if tr.BK.get(k)}
        for k, c in by.items():
            if tr.BK.get(k):
                cpim[k] = {m: v / tr.BK[k] for m, v in c.items() if m != 'insns'}
                cpim[k]['h.insns'] = c['insns'] / tr.BK[k]
        tr.nfr = [0, 0]
    w, n = tr.w, tr.n
    nfr = [0, 0]
    fidx, fc = -1, 0
    # the episode in progress
    E = None
    EP = collections.defaultdict(collections.Counter)    # (fc, kind) -> sums
    SWI = collections.Counter()
    CLS = collections.Counter()                           # (fc, class) -> executed guest insns
    IOF = collections.Counter()
    blkcls = {}
    last_cpu = 0

    # RECMAP=FILE: the analysis build's "R cpu code key records off0 .. offN" lines (host word offsets of each record in
    # its block; the last compile of a key wins): the in-line host words of each executed guest instruction by class
    recmap = {}
    if os.environ.get('RECMAP'):
        for line in open(os.environ['RECMAP']):
            f_ = line.split()
            if len(f_) > 5 and f_[0] == 'R' and f_[1] == '1':
                recmap[int(f_[3], 16)] = [int(v, 16) for v in f_[5:]]

    def block_classes(key, nn):
        r = blkcls.get((key, nn))
        if r is not None:
            return r
        thumb = key & 1
        a = key & ~1
        c = collections.Counter()
        offs = recmap.get(key)
        for i in range(nn):
            if thumb:
                hw = mem_get(dump, 1, a + 2 * i, 2)
                cl = 'T ?' if hw is None else thumb_class(hw)
            else:
                wd = mem_get(dump, 1, a + 4 * i, 4)
                cl = 'A ?' if wd is None else arm_class(wd)
            c[cl] += 1
            if offs is not None and i + 1 < len(offs):
                c['W:' + cl] += offs[i + 1] - offs[i]
                c['M:' + cl] += 1
        if offs is not None:
            c['W:(block head)'] += offs[0]
            c['M:(block head)'] += 1
        blkcls[(key, nn)] = c
        return c

    def close(E, how):
        if E is None:
            return
        f, kind = E['fc'], E['kind']
        S = EP[(f, kind)]
        S['episodes'] += 1
        for k_, v in E.items():
            if k_ not in ('fc', 'kind', 'halted'):
                S[k_] += v
        S['end:' + how] += 1

    for i in range(n):
        x = w[4 * i + 3]
        t = x >> 24
        if t == T_F:
            fidx += 1
            if fidx < len(cls_of):
                fc = cls_of[fidx]
                nfr[fc] += 1
            else:
                break
            continue
        if fidx < 0:
            continue
        m = (x >> 16) & 0xFF
        k = m >> 7
        if t == T_B:
            if k != 1:
                last_cpu = 0
                continue
            key = w[4 * i]
            nn = x & 0xFFFF
            md = m & 0x1F
            if dump and 'classes' in what:
                for c_, v in block_classes(key, nn).items():
                    CLS[(fc, c_)] += v * 1
            if E is None:
                E = {'fc': fc, 'kind': 'lead'}
            irqmode = md == 0x12
            E['insns_irq' if irqmode else 'insns_thr'] = E.get('insns_irq' if irqmode else 'insns_thr', 0) + nn
            E['blocks'] = E.get('blocks', 0) + 1
            E['cyc'] = E.get('cyc', 0) + nn * cpi.get((fc, 1, key), 0.0)
            for m_, v_ in cpim.get((fc, 1, key), {}).items():
                E['m:' + m_] = E.get('m:' + m_, 0) + nn * v_
            if last_cpu != 1:
                E['runs'] = E.get('runs', 0) + 1
            last_cpu = 1
        elif t == T_I and k == 1:
            halted = w[4 * i + 2] != 0
            b = w[4 * i + 1]
            c2 = (b & -b).bit_length() - 1
            if halted:
                close(E, 'halt' if E is not None and E.get('halted') else 'wake')
                E = {'fc': fc, 'kind': IRQ.get(c2, 'irq%d' % c2), 'irqs': 1}
            else:
                if E is None:
                    E = {'fc': fc, 'kind': 'lead'}
                E['irqs'] = E.get('irqs', 0) + 1
                nm = 'irq:' + IRQ.get(c2, 'irq%d' % c2)
                E[nm] = E.get(nm, 0) + 1
        elif t == T_S and k == 1:
            pc = w[4 * i]
            thumb = 1
            num = None
            if dump:
                hw = mem_get(dump, 1, pc, 2)
                if hw is not None and hw >> 8 == 0xDF:
                    num = hw & 0xFF
                else:
                    wd = mem_get(dump, 1, pc, 4)
                    if wd is not None and (wd >> 24) & 0xF == 0xF:
                        num = (wd >> 16) & 0xFF
                        thumb = 0
            SWI[(fc, num, w[4 * i + 2] != 0)] += 1
            if E is not None:
                E['swis'] = E.get('swis', 0) + 1
            if w[4 * i + 2] and E is not None:
                E['halted'] = 1     # (the block that ran the SWI is recorded after it: the episode closes at the next wake)
        elif (t == T_R or t == T_W) and k == 1:
            a = w[4 * i]
            IOF[(fc, io_family(a), 'r' if t == T_R else 'w')] += 1
            if E is not None:
                E['io'] = E.get('io', 0) + 1
                if t == T_R and a == 0x04100000 and E['kind'] == 'ipc-recv' and 'tag' not in E:
                    E['tag'] = 1
                    E['kind'] = 'ipc-recv:' + PXI.get(w[4 * i + 1] & 0x1F, str(w[4 * i + 1] & 0x1F))
    close(E, 'window end')
    cn = {0: 'idle', 1: 'drawing'}
    print('trace frames: %d idle, %d drawing (classes from %s)' % (nfr[0], nfr[1], run))
    for w_ in what:
        if w_ == 'wakes':
            for f in (1, 0):
                if not nfr[f]:
                    continue
                rows = sorted(((k_, S) for (ff, k_), S in EP.items() if ff == f), key=lambda z: -z[1]['cyc'])
                totc = sum(S['cyc'] for _, S in rows)
                print('\n== %s frame: the ARM7 by wake episode (a frame; cycles = model CPU-side cycles of its blocks, %.3f ms in all)' % (
                    cn[f], totc / nfr[f] / (mhz * 1000)))
                print('woken by              episodes  g.insns/ep  in irq  at thread  irqs/ep  runs/ep  io/ep  swis/ep  cycles/ep   cyc/gi   ms a frame  ends (halt/wake/other)')
                for k_, S in rows:
                    e = S['episodes']
                    gi = S['insns_irq'] + S['insns_thr']
                    inner = ' '.join('%s %.2f' % (q[4:], v / e) for q, v in sorted(S.items()) if q.startswith('irq:'))
                    print('%-20s %9.2f %11.1f %7.1f %10.1f %8.2f %8.1f %6.1f %8.2f %10.0f %8.1f %10.3f   %d/%d/%d  %s' % (
                        k_, e / nfr[f], gi / e, S['insns_irq'] / e, S['insns_thr'] / e, S['irqs'] / e, S['runs'] / e, S['io'] / e,
                        S['swis'] / e, S['cyc'] / e, S['cyc'] / max(gi, 1), S['cyc'] / nfr[f] / (mhz * 1000),
                        S['end:halt'], S['end:wake'], S['end:window end'], inner))
                print('   by mechanism, model ms a frame (and host instructions a guest instruction):')
                ms_ = ['code', 'mem-fast', 'mem-block', 'mem-slow', 'io', 'indirect', 'dispatch', 'irq', 'msr', 'jit-c', 'swi', 'interp', 'translate']
                print('   %-18s %8s ' % ('woken by', 'h/g') + ' '.join('%9s' % m_[:9] for m_ in ms_))
                for k_, S in rows:
                    gi = S['insns_irq'] + S['insns_thr']
                    print('   %-18s %8.2f ' % (k_, S['m:h.insns'] / max(gi, 1)) + ' '.join('%9.3f' % (S['m:' + m_] / nfr[f] / (mhz * 1000)) for m_ in ms_))
                print('   %-18s %8.2f ' % ('all', sum(S['m:h.insns'] for _, S in rows) / max(sum(S['insns_irq'] + S['insns_thr'] for _, S in rows), 1)) +
                      ' '.join('%9.3f' % (sum(S['m:' + m_] for _, S in rows) / nfr[f] / (mhz * 1000)) for m_ in ms_))
                gi = sum(S['insns_irq'] + S['insns_thr'] for _, S in rows)
                print('%-20s %9.2f %11s %7s %10s %8s %8.1f %6s %8s %10s %8.1f %10.3f   guest insns a frame %.1f' % (
                    'all', sum(S['episodes'] for _, S in rows) / nfr[f], '', '', '', '', sum(S['runs'] for _, S in rows) / nfr[f], '', '', '',
                    totc / max(gi, 1), totc / nfr[f] / (mhz * 1000), gi / nfr[f]))
        elif w_ == 'swis':
            for f in (1, 0):
                if not nfr[f]:
                    continue
                print('\n== %s frame: ARM7 SWIs a frame' % cn[f])
                for (ff, num, h), v in sorted(SWI.items(), key=lambda z: -z[1]):
                    if ff == f:
                        print('   swi %-6s %8.2f%s' % ('?' if num is None else '0x%02x' % num, v / nfr[f], '  (halted after)' if h else ''))
        elif w_ == 'classes':
            for f in (1, 0):
                if not nfr[f]:
                    continue
                tot = sum(v for (ff, c_), v in CLS.items() if ff == f and c_[:2] not in ('W:', 'M:'))
                print('\n== %s frame: ARM7 guest instructions a frame by class (%.0f in all)%s' % (
                    cn[f], tot / max(nfr[f], 1), '; in-line host words a guest insn (of the insns RECMAP covers)' if recmap else ''))
                for (ff, c_), v in sorted(CLS.items(), key=lambda z: -z[1]):
                    if ff == f and c_[:2] not in ('W:', 'M:'):
                        m_ = CLS.get((ff, 'M:' + c_), 0)
                        print('   %-28s %9.1f %6.1f%%%s' % (c_, v / nfr[f], 100.0 * v / tot,
                              '   %6.2f words  %9.1f words a frame' % (CLS[(ff, 'W:' + c_)] / m_, CLS[(ff, 'W:' + c_)] / nfr[f]) if m_ else ''))
                if recmap:
                    m_ = CLS.get((f, 'M:(block head)'), 0)
                    tw = sum(v for (ff, c_), v in CLS.items() if ff == f and c_[:2] == 'W:')
                    tm = sum(v for (ff, c_), v in CLS.items() if ff == f and c_[:2] == 'M:' and c_ != 'M:(block head)')
                    print('   %-28s %9.1f entries        %6.2f words  %9.1f words a frame' % ('(block head)', m_ / nfr[f],
                          CLS[(f, 'W:(block head)')] / max(m_, 1), CLS[(f, 'W:(block head)')] / nfr[f]))
                    print('   in-line host words a frame %.0f for %.0f guest insns: %.2f a guest insn (stubs and C helpers not included)' % (
                          tw / nfr[f], tm / nfr[f], tw / max(tm, 1)))
        elif w_ == 'io':
            for f in (1, 0):
                if not nfr[f]:
                    continue
                print('\n== %s frame: ARM7 I/O accesses a frame by family' % cn[f])
                fam = collections.defaultdict(lambda: [0, 0])
                for (ff, a, rw), v in IOF.items():
                    if ff == f:
                        fam[a][0 if rw == 'r' else 1] += v
                tot = sum(r + w2 for r, w2 in fam.values())
                print('   %.1f a frame' % (tot / nfr[f]))
                for a, (r, w2) in sorted(fam.items(), key=lambda z: -(z[1][0] + z[1][1])):
                    print('   %-28s r %7.2f  w %7.2f' % (a, r / nfr[f], w2 / nfr[f]))
    return 0


if __name__ == '__main__':
    sys.exit(main())
