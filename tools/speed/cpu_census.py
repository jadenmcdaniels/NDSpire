#!/usr/bin/env python3
"""cpu-census: where a calib-model frame goes, every host instruction in one row (perf/cpu-census).

    cpu_census.py [--ram STATE] [--guest N] [--funcs N] RUN [RUN...]

RUN is a run of tools/speed/cpu_census_run.sh (tools/calib/run.sh with the plugin's wcauses=1, rtag=, causes=1 and the
harness's memlog=1, jitmap=). Everything is per DS frame over the timed window (model.out.wcauses: the plugin's totals
at the last frame mark less the first's, so the frames between the state's load and the first mark, which the present
observer counts to warm the caches, and the exit after the last mark are out; checked against fsplit's .heavy/.light).

Columns: insns, ms (all cycles: pipeline + every stall, at 396 MHz), I-miss, D-miss (read misses), st-miss (store
misses), TLB (main-TLB misses, fetch + data), tlb-ms (their table walks), istall-ms / dstall-ms (fetch / data-read miss
stalls, each with its wait for the bus).

Tables:
  1. every host function in one row (ROWS below, first match): the rows of the subsystems already censused (3D raster,
     the 3D layer's turn: FINDINGS Part 69; geometry incl. its GXFIFO intake: geom-proto's census) are listed so the
     total reconciles, and marked [censused];
  2. the ARM9's translated code (jit9_code) by guest region and by guest routine (the blocks of jit.map, a routine =
     the blocks from one entry: with --ram, the greatest target of a guest BL / BLX at or before the block; the guest's
     main RAM and ITCM are read from STATE, a state of the same game near the window);
  3. the inclusive tags (model.out.rtag): what runs from a memory stub's entry (or the C memory path's, or an I/O
     thunk's stub) to the return into translated code, by guest region / I/O register family / handler: these overlap
     table 1's stub, C-path and I/O rows (they are the same instructions seen by the guest address);
  4. --funcs N: the N busiest functions of each row group."""
import bisect
import collections
import os
import re
import struct
import sys

MHZ = 396000.0
F = ('insns', 'cycles', 'imiss', 'dmiss', 'istall', 'dstall', 'smiss', 'wstall', 'fwait', 'itlb', 'dtlb', 'tlbstall')

# (group, row, regex on the demangled name); first match wins. Arena code (jit9_code / jit7_code) and the stubs' arena
# copies carry the stubs' own names (tools/cpu/jit_syms.py).
ROWS = [
    ('censused', '3D raster [Part 69]', r'^(r3df_|r3d_)|^Gpu3DRenderer::'),
    ('censused', 'turn to the LCD (g2d_turn*: Platinum\'s is the 3D layer, Part 69)', r'^g2d_turn'),
    ('censused', 'geometry incl. GXFIFO intake [geom-proto census]',
     r'^Gpu3D::|^geom|^Geom|^intersectionPlane|^Dma::gxFifo|^jit_tk_\w*gx|^blk_dl_|^jit_tk_r_(clip|vec|pos|ram)'),
    ('ARM9 code', 'ARM9 translated code in the hot zones (on-chip SRAM at sram=2)', r'^\x00zone9$'),
    ('ARM9 code', 'ARM9 translated code in the arena (SDRAM)', r'^jit9_code$'),
    ('ARM7', 'ARM7 translated code', r'^jit7_code$'),
    ('ARM7', 'ARM7 memory stubs (stub7_*)', r'^stub7_'),
    ('stubs', 'ARM9 memory stubs: scalar (stub9_ld*/st*)', r'^stub9_(ld|lds|st)'),
    ('stubs', 'ARM9 memory stubs: LDM/STM (stub9_blk*, jit-dense stub9_spia/spdb)', r'^stub9_(blk|sp(ia|db)$)'),
    ('stubs', 'slow-path stubs (stub_mem_slow, stub_blk_slow, stub_ioblk, stub_log_*)',
     r'^stub_(mem_slow|blk_slow|ioblk|log_)'),
    ('stubs', 'C memory path (jit_c_mem, jit_g_*, interp_g_read/write, jit_ioblk, Memory::)',
     r'^jit_c_mem$|^jit_g_(read|write)|^interp_g_(read|write)|^jit_ioblk|^jit_sys_mem|^(void |unsigned \w+ |\w+ )?Memory::(?!updateVram)'),
    ('I/O', 'I/O thunk stubs (stub_io, stub_io_x)', r'^stub_io(_x)?$'),
    ('I/O', 'I/O register functions (jit_tk_*, not GX)', r'^jit_tk_'),
    ('I/O', 'interrupt registers (Interpreter::write/read IE/IF/IME...)', r'^Interpreter::(write|read)'),
    ('I/O', 'VRAM bank maps (Memory::updateVram*, blk_on_vram_slot)', r'^Memory::updateVram|^blk_on_vram'),
    ('I/O', 'devices: IPC, timers, divider, input, SPI, RTC, card, wifi',
     r'^(Ipc|Timers|DivSqrt|Input|Spi|Rtc|Cartridge\w*|Wifi|Dldi|Aes|I2c|SdMmc|Ndma)::'),
    ('dispatch', 'indirect branches + lookaside (stub_ind_*, jit_c_hle_la, interp_find*, jit_block_at)',
     r'^stub_ind_|^jit_c_hle_la|^interp_find|^jit_block_at|^interp_jit_find|^jit_la_'),
    ('dispatch', 'exits to the dispatcher, slice machinery (stub_run/hit/leave/enter, jit_step, peeks, drivers)',
     r'^stub_(run|hit|leave|enter|ret0|exit_direct|inval_|fallback|slow_exit)|^jit_step|^jit_drv|^jit_resume_peek|'
     r'^interp_jit_peek|^interp_drive|^interp_g_jit|^jit_slice|^jit_exit_at|^interp_g_tasks|^interp_g_running|'
     r'^jit_run_|^interp_run|^jit_memo_ok|^jit_memo_slice'),
    ('dispatch', 'interrupt entry / return (stub_hleret, stub_eret, jit_hle_irq_enter, irq glue, HLE BIOS)',
     r'^stub_(hleret|eret)|^jit_hle_irq|^interp_g_irq|^BlkGlue::irq|^Interpreter::(sendInterrupt|unhalt|halt|'
     r'interrupt)|^interp_hle_irq|^interp_g_finish|^blk_on_interrupt|^jit_irq|^interp_set_cpsr|^HleBios::'),
    ('dispatch', 'idle-line replay (memo: BlkGlue::memo_*, memo_*)', r'^BlkGlue::memo|^memo_|^jit_memo'),
    ('dispatch', 'msr / mrs (stub_msr*, stub_mrs*, jit_c_msr)', r'^stub_(msr|mrs)|^jit_c_msr'),
    ('dispatch', 'translation (jit_compile, jit_emit*, decoders)',
     r'^jit_(compile|emit|translate|write_code|link|patch|kill|epoch|alloc|meta|count)|^interp_decode|^an_|'
     r'^thumb_to_arm|^thumb_class|^interp_tlb|^jit_zone|^interp_build|^interp_scan|^jit_heat'),
    ('dispatch', 'C fallbacks, SWIs, interpreter (jit_c_fallback, jit_sys, interp_*, Interpreter::)',
     r'^jit_|^interp_|^stub_|^Interpreter::|^Cp15::|^BlkGlue::|^arm[79]_'),
    ('devices', 'scheduler and events (Core::*, EventQueue)', r'^Core::|^EventQueue::|^sched_'),
    ('devices', 'vline / scanline (Gpu::*)', r'^Gpu::'),
    ('devices', 'DMA (Dma::transfer, DMA registers)', r'^Dma::'),
    ('2D', '2D engine (g2d_*, Gpu2D::)', r'^g2d_|^Gpu2D::|^r2d_|^bg_|^obj_'),
    ('sound', 'SPU mixing (Spu::*, spu_*)', r'^Spu::|^spu_'),
    ('sound', 'sound HLE (SndDrv, SndHle, ARM7 HLE)', r'^SndDrv|^SndHle|^snd|^HleArm7::|^Snd'),
    ('frontend', 'frontend in the model (fe_*, nds_core_*, present, pacer, rotate, logger)',
     r'^fe_|^nds_core_|^present|^pacer|^rotate|^timing_frame_mark|^prof|^lcd_|^main$|^fnv|^rom_|^codes$'),
    ('libc', 'libc / libgcc (memcpy, memset, memcmp, division)', r'^(memcpy|memset|memmove|memcmp|__aeabi_|__udiv|'
     r'__div|__mod|__umod|__udivmoddi4|__divmoddi4|_malloc|_free|malloc|free|calloc|realloc)'),
    ('other', 'other', r'.'),
]
ROWX = [(g, r, re.compile(x)) for g, r, x in ROWS]


def io_family(cpu, a):
    """the I/O register family of a guest I/O word address"""
    o = a & 0x00FFFFFF
    if a >> 20 == 0x041:
        return 'IPC FIFO receive' if o == 0x100000 else 'card data in' if o == 0x100010 else 'I/O 0x041xxxxx'
    if cpu == 1:
        if 0x400 <= o < 0x520:
            return 'ARM7 sound registers'
        if 0x1C0 <= o < 0x1C4:
            return 'ARM7 SPI'
        if o in (0x134, 0x136, 0x138):
            return 'ARM7 RCNT / EXTKEYIN / RTC'
        if o == 0x300 or o == 0x304:
            return 'ARM7 POSTFLG / HALTCNT / POWCNT2'
    if o < 0x4:
        return '2D A display control (DISPCNT)'
    if o < 0x8:
        return 'DISPSTAT / VCOUNT'
    if o < 0x60:
        return '2D A BG / window / blend registers'
    if o < 0x64:
        return '3D control (DISP3DCNT)'
    if o < 0x70:
        return 'capture / master bright A'
    if 0xB0 <= o < 0xF0:
        return 'DMA registers'
    if 0x100 <= o < 0x110:
        return 'timers'
    if 0x130 <= o < 0x138:
        return 'keys'
    if 0x180 <= o < 0x190:
        return 'IPC sync / FIFO control / send'
    if 0x1A0 <= o < 0x1C0:
        return 'card (ROMCTRL, AUXSPI)'
    if o in (0x208,):
        return 'IME'
    if o in (0x210, 0x214):
        return 'IE / IF'
    if 0x204 <= o < 0x250:
        return 'EXMEMCNT / VRAMCNT / WRAMCNT'
    if 0x280 <= o < 0x2C0:
        return 'divider / square root'
    if 0x300 <= o < 0x308:
        return 'POSTFLG / POWCNT'
    if 0x320 <= o < 0x400:
        return '3D misc (edge, fog, toon, clear)'
    if 0x400 <= o < 0x6A4:
        return 'geometry (GXFIFO, ports, GXSTAT, results)'
    if 0x1000 <= o < 0x1070:
        return '2D B registers'
    return 'I/O %06x' % o


def region(cpu, a):
    """a guest address (the plugin's class: I/O by word, palettes and OAM by KB, main RAM by 64 KB, the rest by MB)"""
    t = a >> 24
    if t == 4:
        return 'I/O: ' + io_family(cpu, a)
    if t == 2:
        if (a & 0xFFFF0000) == 0x027E0000:
            return 'main RAM 0x027Exxxx (DTCM on the ARM9: stack)'
        return 'main RAM' + (' (ARM7)' if cpu == 1 else '')
    if t == 3:
        return 'ARM7 WRAM' if a >= 0x03800000 else 'shared WRAM'
    if t == 5:
        return 'palette ' + ('A' if (a & 0x400) == 0 else 'B')
    if t == 7:
        return 'OAM ' + ('A' if (a & 0x400) == 0 else 'B')
    if t == 6:
        k = (a >> 20) & 0xF
        return 'VRAM ' + {0: 'BG A', 2: 'BG B', 4: 'OBJ A', 6: 'OBJ B'}.get(k & 0xE, 'LCDC')
    if t in (0, 1):
        return 'ITCM / BIOS'
    if t == 0xFF:
        return 'BIOS'
    return 'other %02x' % t


def load_syms(path):
    syms = []
    for l in open(path):
        p = l.split(None, 2)
        if len(p) == 3 and re.fullmatch(r'[0-9a-f]{8}', p[0]):
            syms.append((int(p[0], 16), p[2].strip()))
    syms.sort()
    return syms


def read_frames(run):
    for l in open(os.path.join(run, 'model.out')):
        if l.startswith('frames '):
            return len(l.split()) - 1
    return 0


def guest_mem(state):
    """(main RAM bytes, ITCM bytes) of a NooDS state: main RAM is found by the cartridge header the SDK keeps at
    0x027FFE00 (its last copy), ITCM 32 KB after WRAM (Memory::saveState)."""
    d = open(state, 'rb').read()
    sig = None
    for t in (b'POKEMON PL', b'MARIOKART', b'NEW MARIO'):
        if d.find(t) >= 0:
            sig = t
    if not sig:
        return None, None
    h = d.rfind(sig)
    base = h - 0x3FFE00
    return d[base:base + 0x400000], d[base + 0x408000:base + 0x410000]


# Platinum's guest routines named by notes/dec05-cpuprof.md's table (the worktree notes, section 1) and FINDINGS'
# "NitroSDK leaves" entry; other games' routines are listed by address
NAMES = {
    0x01ff8000: 'SDK interrupt handler + thread-switch exit (ITCM)', 0x01ff8480: 'GX command sender: one GXFIFO DMA',
    0x020c4b90: 'MIi_CpuSend32: word list to the GXFIFO', 0x020c3e08: 'idle thread: wait for interrupt',
    0x020b0270: 'NNS G3D model renderer command', 0x020c49ac: 'GX DMA send: completion and wait loops',
    0x020c3dac: 'OS_RestoreInterrupts', 0x020c167c: 'OS_ResetRequestIrqMask', 0x021ef47d: 'game HBlank callback',
    0x020c99fc: 'divider / sqrt context save', 0x020b275c: '3D command buffer append', 0x020c4808: 'GX send start',
    0x020b091c: 'NNS G3D model renderer command', 0x020c26e4: 'load thread context',
    0x020c4900: 'GXFIFO interrupt handler body', 0x020177f5: 'game interrupt callback dispatcher',
    0x020c9a3c: 'divider / sqrt context restore', 0x021ee031: 'game loop (once a frame)',
    0x020afcb0: 'NNS G3D byte-code loop', 0x020c144c: 'card-read wait / copy loop', 0x020afcf8: 'NNS G3D model draw entry',
    0x020c3d98: 'OS_DisableInterrupts', 0x020c164c: 'OS_DisableIrqMask', 0x020c12b4: 'card-read thread body',
    0x020c2698: 'save thread context', 0x020c1d14: 'reschedule', 0x020c2218: 'thread queue',
}


def entries_of(ram, itcm, keys):
    """routine entries: the targets of the guest's BL / BLX instructions (ARM and Thumb, scanned over main RAM and ITCM)
    that are block keys, and the named ones; a block belongs to the greatest entry at or before it (within 4 KB)"""
    ent = set(k for k in NAMES)
    if ram is None:
        return sorted(ent)
    import array
    for mem, base, size in ((ram, 0x02000000, 0x400000), (itcm, 0x01FF8000, 0x8000)):
        w = array.array('I', mem[:size])
        for i, x in enumerate(w):
            if (x >> 24) == 0xEB:   # BL
                ent.add((base + 4 * i + 8 + (((x & 0xFFFFFF) ^ 0x800000) - 0x800000) * 4) & 0xFFFFFFFF)
            elif (x >> 25) == 0x7D:   # BLX imm
                ent.add(((base + 4 * i + 8 + (((x & 0xFFFFFF) ^ 0x800000) - 0x800000) * 4 + ((x >> 23) & 2))
                         & 0xFFFFFFFF) | 1)
        h = array.array('H', mem[:size])
        for i in range(len(h) - 1):
            a, b = h[i], h[i + 1]
            if (a & 0xF800) == 0xF000 and (b & 0xE800) == 0xE800:
                off = ((((a & 0x7FF) << 12) ^ 0x400000) - 0x400000) + ((b & 0x7FF) << 1)
                t = (base + 2 * i + 4 + off) & 0xFFFFFFFF
                ent.add(t | 1 if (b & 0xF800) == 0xF800 else t & ~3)
    return sorted(e for e in ent if e in keys or e in NAMES)


def routine_of(ent, key):
    if key == 'unmapped':
        return key
    i = bisect.bisect_right(ent, key) - 1
    while i >= 0 and (ent[i] & 1) != (key & 1):
        i -= 1
    return ent[i] if i >= 0 and key - ent[i] < 4096 else key


def census(run, ram, itcm, nguest, nfuncs):
    nfr = read_frames(run)
    syms = load_syms(os.path.join(run, 'symbols.txt'))
    st = [s[0] for s in syms]

    def fn(pc):
        i = bisect.bisect_right(st, pc) - 1
        return syms[i][1] if i >= 0 else '?'

    byname = {}
    for a, n in syms:
        byname.setdefault(n, []).append(a)
    arena = {}
    for c in ('9', '7'):
        if 'jit%s_code' % c in byname:
            arena[c] = (max(byname['jit%s_code' % c]), max(byname['heap_after_jit' + c]))
    # jit.map: the blocks at detach (cpu 0 = ARM9, 1 = ARM7). The ARM9's blocks lie in its own arena and in the ARM7
    # arena's first pages (zone14: the lent segment), so a block's CPU comes from the map, not from the symbol.
    blocks = []
    for l in open(os.path.join(run, 'jit.map')):
        if l.startswith('b '):
            p = l.split()
            blocks.append((int(p[2], 16), int(p[3]), int(p[4], 16), int(p[1])))
    blocks.sort()
    bst = [b[0] for b in blocks]
    zones = []   # (lo, hi, the CPU whose blocks it holds): the run's "mem: jitN.zone" lines; jit7's is lent to the ARM9
    for l in open(os.path.join(run, 'run.txt'), errors='replace'):
        m = re.match(r'mem: jit([79])\.zone ([0-9a-f]+) (\d+)', l)
        if m and int(m.group(3)):
            zones.append((int(m.group(2), 16), int(m.group(2), 16) + int(m.group(3))))

    def block_of(pc):
        i = bisect.bisect_right(bst, pc) - 1
        if i >= 0 and pc < blocks[i][0] + blocks[i][1]:
            return blocks[i][3], blocks[i][2]
        return None, None

    rows = collections.defaultdict(lambda: [0] * 12)
    funcs = collections.defaultdict(lambda: [0] * 12)
    fgroup = {}
    guest = {0: collections.defaultdict(lambda: [0] * 12), 1: collections.defaultdict(lambda: [0] * 12)}
    cls_cache = {}
    tot = [0] * 12
    for l in open(os.path.join(run, 'model.out.wcauses')):
        p = l.split()
        if p[0] == 'pc':
            continue
        pc = int(p[0], 16)
        v = [int(x) for x in p[1:]]
        n = fn(pc)
        gk = None
        if n in ('jit9_code', 'jit7_code'):
            cpu, gk = block_of(pc)
            inz = any(lo <= pc < hi for lo, hi in zones)
            if cpu is None:   # a block flushed or killed before the detach: by where it lies
                cpu = 0 if (n == 'jit9_code' or inz) else 1
                gk = 'unmapped'
            n = 'jit7_code' if cpu == 1 else '\x00zone9' if inz else 'jit9_code'
        if n not in cls_cache:
            for g, r, x in ROWX:
                if x.search(n):
                    cls_cache[n] = (g, r)
                    break
        g, r = cls_cache[n]
        q = rows[(g, r)]
        f = funcs[n]
        fgroup[n] = (g, r)
        for i in range(12):
            q[i] += v[i]
            f[i] += v[i]
            tot[i] += v[i]
        if gk is not None:
            gq = guest[1 if n == 'jit7_code' else 0][gk]
            for i in range(12):
                gq[i] += v[i]

    def line(name, v, w=62):
        return '%9.0f %7.3f %7.0f %7.0f %7.0f %6.0f %6.3f %6.3f %6.3f  %s' % (
            v[0] / nfr, v[1] / nfr / MHZ, v[2] / nfr, v[3] / nfr, v[6] / nfr, (v[9] + v[10]) / nfr,
            v[11] / nfr / MHZ, v[4] / nfr / MHZ, v[5] / nfr / MHZ, name[:w])

    hdr = '%9s %7s %7s %7s %7s %6s %6s %6s %6s  %s' % ('insns', 'ms', 'I-miss', 'D-miss', 'st-miss', 'TLB', 'tlb-ms',
                                                      'is-ms', 'ds-ms', 'row')
    print('== %s: %d frames, %.3f ms a frame (window), %.0f host instructions a frame' % (
        run, nfr, tot[1] / nfr / MHZ, tot[0] / nfr))
    print('\n-- 1. every host instruction in one row, per DS frame')
    print(hdr)
    order = []
    for g, r, x in ROWS:
        if (g, r) not in order:
            order.append((g, r))
    groups = collections.OrderedDict()
    for g, r in order:
        groups.setdefault(g, []).append(r)
    for g, rs in groups.items():
        gt = [0] * 12
        for r in rs:
            v = rows.get((g, r))
            if v:
                print(line('  ' + r, v, 90))
                gt = [a + b for a, b in zip(gt, v)]
        print(line('= %s' % g, gt))
    print(line('== total', tot))
    ex = [0] * 12
    for r in groups['censused']:
        ex = [a + b for a, b in zip(ex, rows.get(('censused', r), [0] * 12))]
    print(line('== outside raster / turn / geometry', [a - b for a, b in zip(tot, ex)]))

    # 2. guest code
    for cpu, cname in ((0, 'ARM9'), (1, 'ARM7')):
        G = guest[cpu]
        if not G:
            continue
        reg = collections.defaultdict(lambda: [0] * 12)
        rout = collections.defaultdict(lambda: [0] * 12)
        nblk = collections.Counter()
        ent = entries_of(ram, itcm, set(k for k in G if k != 'unmapped')) if cpu == 0 else []
        for k, v in G.items():
            rn = 'unmapped (flushed blocks)' if k == 'unmapped' else (
                ('Thumb ' if k & 1 else 'ARM ') + region(cpu, k & ~1).split(' (')[0])
            reg[rn] = [a + b for a, b in zip(reg[rn], v)]
            rk = routine_of(ent, k) if cpu == 0 else k
            rout[rk] = [a + b for a, b in zip(rout[rk], v)]
            nblk[rk] += 1
        print('\n-- 2. %s translated code by guest region, per DS frame' % cname)
        print(hdr)
        for rn in sorted(reg, key=lambda z: -reg[z][1]):
            print(line(rn, reg[rn]))
        print('\n-- 2. %s translated code by guest routine (%s), per DS frame: top %d of %d' % (
            cname, 'entry = a BL target at or before the block' if ram is not None and cpu == 0 else 'block', nguest,
            len(rout)))
        print(hdr)
        cum = 0
        allc = sum(v[1] for v in rout.values())
        for rk in sorted(rout, key=lambda z: -rout[z][1])[:nguest]:
            cum += rout[rk][1]
            nm = rk if rk == 'unmapped' else '%08x %s(%d blocks, cum %.0f%%)' % (
                rk, NAMES[rk] + ' ' if rk in NAMES and ram is not None and b'POKEMON' in ram[0x3FFE00:0x3FFE10] else '',
                nblk[rk], 100.0 * cum / max(allc, 1))
            print(line(nm, rout[rk]))

    # 3. tags
    path = os.path.join(run, 'model.out.rtag')
    if os.path.exists(path):
        T = collections.defaultdict(lambda: [0] * 8)
        for l in open(path):
            p = l.split()
            if p[0] == 'kind':
                continue
            kind, cpu, key = p[0], int(p[1]), int(p[2], 16)
            v = [int(x) for x in p[3:]]
            if kind == 'a':
                name = ('ARM7 ' if cpu == 1 else 'ARM9 ' if cpu == 0 else 'LDM/STM to I/O, C path: ') + region(cpu, key)
            else:
                name = 'I/O thunk -> ' + re.sub(r'\(.*', '', fn(key))
            T[name] = [a + b for a, b in zip(T[name], v)]
        print('\n-- 3. inclusive tags: stub entry to the return into translated code, by guest region / handler, per DS '
              'frame (overlaps table 1)')
        print('%9s %9s %7s %7s %7s %7s %6s %6s  %s' % ('calls', 'insns', 'ms', 'I-miss', 'D-miss', 'st-miss', 'TLB',
                                                      'tlb-ms', 'tag'))
        tt = [0] * 8
        for name in sorted(T, key=lambda z: -T[z][2]):
            v = T[name]
            tt = [a + b for a, b in zip(tt, v)]
            if v[2] / nfr / MHZ >= 0.005:
                print('%9.1f %9.0f %7.3f %7.0f %7.0f %7.0f %6.0f %6.3f  %s' % (
                    v[0] / nfr, v[1] / nfr, v[2] / nfr / MHZ, v[3] / nfr, v[4] / nfr, v[5] / nfr, v[6] / nfr,
                    v[7] / nfr / MHZ, name))
        print('%9.1f %9.0f %7.3f %7.0f %7.0f %7.0f %6.0f %6.3f  == all tags' % (
            tt[0] / nfr, tt[1] / nfr, tt[2] / nfr / MHZ, tt[3] / nfr, tt[4] / nfr, tt[5] / nfr, tt[6] / nfr,
            tt[7] / nfr / MHZ))

    if nfuncs:
        print('\n-- 4. the busiest functions of each group (ms >= 0.01), per DS frame')
        print(hdr)
        for g in groups:
            sel = [n for n in funcs if fgroup[n][0] == g and funcs[n][1] / nfr / MHZ >= 0.01]
            sel.sort(key=lambda n: -funcs[n][1])
            for n in sel[:nfuncs]:
                print(line('[%s] %s' % (g, n.replace('\x00zone9', 'ARM9 zones')), funcs[n], 100))
    print()
    return nfr, tot, rows, groups


def main():
    a = sys.argv[1:]
    ram = itcm = None
    nguest, nfuncs = 25, 0
    while a and a[0].startswith('--'):
        if a[0] == '--ram':
            ram, itcm = guest_mem(a[1])
            a = a[2:]
        elif a[0] == '--guest':
            nguest = int(a[1])
            a = a[2:]
        elif a[0] == '--funcs':
            nfuncs = int(a[1])
            a = a[2:]
        else:
            sys.exit(__doc__)
    if not a:
        sys.exit(__doc__)
    res = [(run, census(run, ram, itcm, nguest, nfuncs)) for run in a]
    if len(res) > 1:
        # the runs side by side: ms a frame (and instructions a frame in thousands) per row and group
        print('-- the runs side by side, ms per DS frame (k host instructions per DS frame)')
        print(' '.join('%17s' % os.path.basename(r.rstrip('/')) for r, _ in res) + '  row')
        groups = res[0][1][3]

        def cell(v, nfr):
            return '%8.3f (%6.0f)' % (v[1] / nfr / MHZ, v[0] / nfr / 1000.0)
        for g, rs in groups.items():
            for r in rs:
                print(' '.join(cell(x[2].get((g, r), [0] * 12), x[0]) for _, x in res) + '    ' + r[:70])
            print(' '.join(cell([sum(x[2].get((g, r), [0] * 12)[i] for r in rs) for i in range(12)], x[0])
                           for _, x in res) + '  = ' + g)
        print(' '.join(cell(x[1], x[0]) for _, x in res) + '  == total')
        print(' '.join(cell([x[1][i] - sum(x[2].get(('censused', r), [0] * 12)[i] for r in groups['censused'])
                             for i in range(12)], x[0]) for _, x in res) + '  == outside raster / turn / geometry')


if __name__ == '__main__':
    main()
