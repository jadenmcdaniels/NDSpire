#!/usr/bin/env python3
"""raster-census: where the 3D rasteriser's model time goes, by kernel class, per DS frame and per drawn 3D picture.

    raster_census.py [--mem RUNLOG] RUN_DIR [RUN_DIR...]

RUN_DIR is a tools/calib/run.sh (or calc_speed.sh) run made with the plugin's causes=1 (XT=",causes=1,dlines=1,pages=1").
RUNLOG (optional; several with commas): run.txt of runs of the same binary and game with `memlog=1` (their "mem:"
lines name the heap objects the data-side table splits by: the 3D colour layer, the rows block, the texture arena, VRAM,
the Core's 3D lists; the heap is a static array, so its objects' addresses hold for any binary whose allocations come
in the same order).

Classes: the scan and palette ARM band loops are split by local assembly labels (retained with -Wa,-L)
and by the role of each instruction. The palette path's C fallback and output kernels are listed by function
class, along with the 2D kernels that turn the 3D layer into the LCD picture.

Columns: insns, cycles (all of them: pipeline + stalls), base (pipeline only), ifetch (fetch-miss stall) imiss,
dread (data-read-miss stall) dmiss, fwait (the part of the fetch and read stalls spent waiting for the write buffer to
empty before a line fill: the plugin empties it first), wbuf (write buffer full) smiss (store misses). Per frame = / the timed frames;
per picture = / the calls of r3df_frame in the same counts (pictures rasterised).

The plugin's per-pc counts (pcs, .misses, .causes, .dlines) run from the run's start (the state's load), not from the
first frame mark: make the run with fsplit=N too (any N: XT=",causes=1,dlines=1,pages=1,fsplit=6000000"), whose
.heavy/.light files hold the timed window alone; this script then takes counts and misses from them and scales each
pc's stall causes (and the lines' misses) to the window by its share. Without them the figures are the whole run's
divided by the timed frames (too high by the pre-window frames: 41 of 409 on the walk)."""
import bisect
import collections
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))

CLASS = [
    # (regex on the function name, class)
    (r'^r3df_pal_frame\b', 'palette: band driver'),
    (r'^r3df_pal_build\b', 'palette: material build'),
    (r'^r3df_pal_(intern|blend)\b', 'palette: token interning + blend'),
    (r'^r3df_pal_(general|quad)\b|^r3df_palette_slow\b|^r3df_pal_slow_ext\b', 'palette: C fallback rows'),
    (r'^r3df_pal_(tquad|tgen|flip)_arm$', 'palette: ARM translucent + flip rows'),
    (r'^r3df_pal_q$|^r3df_pal_persp_q$', 'palette: perspective factors of the general rows'),
    (r'^r3df_pal_pack_arm$', 'palette: ARM token pack + coverage'),
    (r'^r3df_pal_pack\b', 'palette: C token pack + coverage'),
    (r'^r3df_pal_edge(_lcd)?_arm$', 'palette: ARM edge marking'),
    (r'^r3df_pal_edges\b', 'palette: C edge marking'),
    (r'^r3df_scan_(quad|level|general|opaque|slow)\b|^r3df_udiv$', 'rows in C (tile C rows, level/general/opaque, division)'),
    (r'^r3df_scan_(sides|edge|shapes|profile|curve)|^r3df_walk_(line|init)|^r3df_side_', 'span set-up / edge walk'),
    (r'^r3df_scan_insert', 'binning + front-to-back order'),
    (r'^r3df_scan_frame$', 'packed list build + band driver'),
    (r'^r3df_fill_words_arm$|^r3df_scan_fill_untouched$', 'clear (depth rows, prefill, untouched)'),
    (r'^r3df_scan_(reduce_arm|finish)$', 'edge marking (reduce + finish)'),
    (r'^r3df_(tex_|hash_tex|source_hash|build_mod_lut)', 'texture cache (lookup, hash, decode, mod LUT)'),
    (r'^r3df_(frame|frame_setup|classify|init_tables)\b|^Gpu3DRenderer::', 'frame + polygon set-up (order, class)'),
    (r'^r3df_|^r3d_', 'other raster'),
    (r'^g2d_turn8_tokens$', '2D: 3D palette tokens turned to the LCD'),
    (r'^g2d_turn2_arm$', '2D: 3D layer turned to the LCD (RGB565)'),
    (r'^g2d_', '2D: other'),
]

# band loop regions: (first label, class); a region runs to the next listed label
REGIONS = [
    ('r3df_scan_band_arm', 'job dispatch'),
    ('.Lrow', 'tile row set-up'),
    ('@PIX', 'tile indexed pixels'),
    ('.Lend', 'row/job advance'),
    ('.Luniform', 'tile uniform opaque rows'),
    ('.Ltrans', 'tile uniform translucent rows'),
    ('.Lcc', 'C fallback call (tile)'),
    ('.Lgjob', 'general row set-up'),
    ('.Llvl', 'general level opaque pixels'),
    ('.Ltrn', 'general level translucent pixels'),
    ('.Lmix', 'translucent blend (shared)'),
    ('.Lpersp_t', 'general perspective translucent pixels'),
    ('.Lpsp', 'general perspective opaque pixels'),
    ('.Lgc', 'C fallback call (general)'),
    ('.Lgnext', 'row/job advance'),
]

ROLE = [
    (r'^ldr\s+ip, \[r0\], #4', 'depth word read'),
    (r'^ldrb\w*\s+\w+, \[sl', 'texel read'),
    (r'^ldr\w*\s+\w+, \[fp, \w+, lsl #2\]', 'LUT/palette read'),
    (r'^ldr\w*\s+\w+, \[(fp|r11)\]$', 'clear colour read'),
    (r'^ldrb\w*\s+\w+, \[(r3|r9)\]', 'translucent ID read'),
    (r'^ldr\w*\s+\w+, \[(r2|r0, r8)\]', 'colour read (blend)'),
    (r'^strb', 'translucent ID write'),
    (r'^str\w*\s+\w+, \[r0, #-4\]', 'depth word write'),
    (r'^str', 'colour write'),
    (r'^(ldr|ldm|ldrh|ldrsh)\w*\s+.*\[(sp|r0, #|lr|ip|r5)', 'job/span/stack read'),
]


PALETTE_REGIONS = [
    ('r3df_palette_band_arm', 'job dispatch'),
    ('.Lrow', 'tile row set-up'),
    ('.Lsample', 'tile sample set-up'),
    ('@PIX', 'tile leading pixels + dispatch'),
    ('.Lsolid', 'tile opaque groups of four'),
    ('.Lcut', 'tile cutout groups of four'),
    ('.Lpair', 'tile pixels one by one'),
    ('.Lend', 'row/job advance'),
    ('.Lcolumn', 'tile column set-up'),
    ('.Luniform', 'tile uniform row set-up'),
    ('.Luniform_loop', 'tile uniform pair + trailing pixels'),
    ('.Lrec', 'literal pool'),
    ('.Lspecial', 'call of the translucent, flip and C rows'),
    ('.Lgjob', 'general row set-up'),
    ('.Lgpx', 'general opaque pixels'),
    ('.Lgnext', 'row/job advance'),
    ('.Lsingle', 'general single pixels'),
    ('r3df_pal_q', 'general perspective factors'),
]

# Objdump uses sl for r10 and spells ldmia/stmia as ldm/stm.
PALETTE_ROLE = [
    (r'^ldr\s+ip, \[r0\], #4|^ldm(?:ia)?\s+r0, \{ip, lr\}|^ldr\s+r6, \[r2, r0, lsl #2\]',
     'packed depth/token read'),
    (r'^ldrb\w*\s+\w+, \[(sl|r10)\b', 'texel read'),
    (r'^str\w*\s+\w+, \[(r0|ip)(?:, #(?:-4|4))?\]|^str\w*\s+\w+, \[r2, r0, lsl #2\]'
     r'|^stm(?:ia)?\s+r0!,', 'packed depth/token write'),
    (r'^ldrb\w*\s+r3, \[r3, r1\]', 'texture row class read'),
    (r'^(ldr\w*|ldm\w*|pop)\s', 'job/span/stack/reciprocal read'),
    (r'^(str\w*|stm\w*|push)\s', 'job/span/stack write'),
]

UNIFORM_REGIONS = [
    ('r3df_pal_uniform_arm', 'uniform translucent row set-up'),
    ('.Lmix', 'uniform translucent blend pixels'),
    ('.Lmiss', 'uniform translucent blend cache miss'),
]

UNIFORM_ROLE = [
    (r'^ldr\s+r3, \[r4', 'packed depth/token read'),
    (r'^ldr\s+r2, \[r8|^ldrh\s+r0, \[r9', 'blend cache read'),
    (r'^str\s+r3, \[r4', 'packed depth/token write'),
    (r'^(ldr|pop)\s', 'stack read'),
    (r'^push\s', 'stack write'),
]

BANDS = {
    'r3df_scan_band_arm': ('r3df_scan_arm.S', 'band loop', REGIONS, ROLE, '.Lfixed'),
    'r3df_palette_band_arm': ('r3df_palette_arm.S', 'palette band loop', PALETTE_REGIONS, PALETTE_ROLE, '.Lsample'),
    'r3df_pal_uniform_arm': ('r3df_palette_arm.S', 'palette uniform ARM', UNIFORM_REGIONS, UNIFORM_ROLE, None),
}


def sh(*a):
    return subprocess.run(a, capture_output=True, text=True, check=True).stdout


def band_labels(source, symbol):
    src = os.path.join(ROOT, 'src/video/r3d', source)
    section = '.text.' + symbol
    with tempfile.TemporaryDirectory(dir=os.environ.get('TMPDIR')) as d:
        o = os.path.join(d, 'band.o')
        subprocess.run(['arm-none-eabi-gcc', '-marm', '-march=armv5te', '-mtune=arm926ej-s', '-I' + os.path.join(ROOT, 'build/gen'),
                        '-I' + os.path.join(ROOT, 'src/core/jit'), '-Wa,-L', '-c', src, '-o', o], check=True)
        lab = {}
        for l in sh('arm-none-eabi-objdump', '-t', o).splitlines():
            p = l.split()
            if len(p) >= 5 and section in p:
                lab[p[-1]] = int(p[0], 16)
        return lab


def band_decoder(elf, symbol, start):
    source, _, regions, roles, pixel_anchor = BANDS[symbol]
    lab = band_labels(source, symbol)
    dis = sh('arm-none-eabi-objdump', '-d', '--no-show-raw-insn', '--disassemble=' + symbol, elf)
    insns = {}
    for line in dis.splitlines():
        m = re.match(r'\s*([0-9a-f]+):\s*(.*)', line)
        if m:
            # Normalize tabs from objdump without changing the operand syntax.
            insns[int(m.group(1), 16)] = ' '.join(re.sub(r'\s*[;@].*$', '', m.group(2)).split())
    if pixel_anchor:
        # The first depth read after setup is the leading edge pixel.
        lab['@PIX'] = min(pc - start for pc, insn in insns.items()
                          if pc - start > lab[pixel_anchor] and re.match(roles[0][0], insn))
    bounds = sorted((start + lab[label], region) for label, region in regions)
    starts = [pc for pc, _ in bounds]
    compiled = [(re.compile(rx), role) for rx, role in roles]

    def decode(pc):
        region = bounds[bisect.bisect_right(starts, pc) - 1][1]
        insn = insns.get(pc, '')
        role = next((role for rx, role in compiled if rx.match(insn)), 'arithmetic + control')
        return region, role

    return decode


def main():
    args = sys.argv[1:]
    memlog = None
    if args and args[0] == '--mem':
        memlog = args[1]; args = args[2:]
    for run in args:
        census(run, memlog)


def census(run, memlog):
    elf = os.path.join(run, 'game_test')
    tlo = thi = 0
    for l in sh('arm-none-eabi-readelf', '-S', '-W', elf).split('\n'):
        m = re.search(r'\] \.text\s+PROGBITS\s+([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)', l)
        if m:
            tlo = int(m.group(1), 16); thi = tlo + int(m.group(2), 16)
    text, data = [], []
    for l in sh('arm-none-eabi-nm', '-S', '-C', elf).split('\n'):
        p = l.split(None, 3)
        if len(p) == 4 and re.fullmatch(r'[0-9a-f]{8}', p[1] or ''):
            a, s, n = int(p[0], 16), int(p[1], 16), p[3]
            (text if tlo <= a < thi else data).append((a, s, n))
    text.sort(); data.sort()
    tstart = [t[0] for t in text]
    fnaddr = {t[2]: t[0] for t in text}

    def fn_of(pc):
        k = bisect.bisect_right(tstart, pc) - 1
        if k >= 0 and pc < text[k][0] + max(text[k][1], 4):
            return text[k][2]
        return '?'

    def cls_of(name):
        for rx, c in CLASS:
            if re.search(rx, name):
                return c
        return None

    def model(path):
        """(header fields, frames, {pc: [count, cycles]}) of one model.out-format file"""
        lines = open(path).read().split('\n')
        end = lines.index('pcs')
        rows = {l.split()[0]: l.split()[1:] for l in lines[:end] if l.strip()}
        hdr = rows.get('cycles', [])
        hdr = dict(zip(['cycles'] + hdr[1::2], [int(hdr[0])] + [int(x) for x in hdr[2::2]])) if hdr else {}
        pcs = {}
        for l in lines[end + 1:]:
            p = l.split()
            if len(p) == 3:
                pcs[int(p[0], 16)] = [int(p[1]), int(p[2])]
        return hdr, rows.get('frames', []), pcs

    def misses(path):
        out = {}
        if os.path.exists(path):
            for l in open(path).read().split('\n')[1:]:
                p = l.split()
                if len(p) == 4:
                    out[int(p[0], 16)] = [int(p[1]), int(p[2])]
        return out

    hdr_all, fr, pcs_all = model(os.path.join(run, 'model.out'))
    frames = float(len(fr))
    mis_all = misses(os.path.join(run, 'model.out.misses'))
    # The plugin's pcs/misses/causes/lines count from the run's start (the state's load), not from the first mark; with
    # fsplit=N the .heavy/.light files hold the timed window alone (folded at the marks): use them when present and
    # scale the whole-run stall causes of each pc (and the lines' misses) to the window by its share.
    split = os.path.exists(os.path.join(run, 'model.out.heavy'))
    if split:
        win, mis, scale_d, scale_s = {}, {}, 0, 0
        for cls in ('light', 'heavy'):
            h, _, pc = model(os.path.join(run, 'model.out.' + cls))
            for a, v in pc.items():
                w = win.setdefault(a, [0, 0]); w[0] += v[0]; w[1] += v[1]
            for a, v in misses(os.path.join(run, 'model.out.%s.misses' % cls)).items():
                w = mis.setdefault(a, [0, 0]); w[0] += v[0]; w[1] += v[1]
            scale_d += h.get('dmiss', 0); scale_s += h.get('storemiss', 0)
        scale_d = scale_d / max(hdr_all.get('dmiss', 1), 1)
        scale_s = scale_s / max(hdr_all.get('storemiss', 1), 1)
    else:
        win, mis, scale_d, scale_s = pcs_all, mis_all, 1.0, 1.0
    per_pc = collections.defaultdict(lambda: [0] * 9)   # insns cycles istall dstall wstall imiss dmiss smiss fwait
    for a, v in win.items():
        q = per_pc[a]; q[0] += v[0]; q[1] += v[1]
    for a, v in mis.items():
        q = per_pc[a]; q[5] += v[0]; q[6] += v[1]
    for l in open(os.path.join(run, 'model.out.causes')).read().split('\n')[1:]:
        p = l.split()
        if len(p) == 6:
            a = int(p[0], 16)
            k = per_pc[a][1] / max(pcs_all.get(a, [0, 1])[1], 1) if split else 1.0
            q = per_pc[a]
            q[2] += int(p[1]) * k; q[3] += int(p[2]) * k; q[7] += int(p[3]) * k; q[4] += int(p[4]) * k; q[8] += int(p[5]) * k
    pictures = per_pc[fnaddr['r3df_frame']][0]
    scans = per_pc[fnaddr['r3df_scan_frame']][0]

    C = collections.defaultdict(lambda: [0] * 9)
    decoders = {}
    RR = collections.defaultdict(lambda: [0] * 9)     # band loop by role (all regions)
    PR = collections.defaultdict(lambda: [0] * 9)     # pixel regions by role
    F = collections.defaultdict(lambda: [0] * 9)
    for pc, q in per_pc.items():
        n = fn_of(pc)
        c = cls_of(n)
        if c is None and n not in BANDS:
            continue
        F[n] = [a + b for a, b in zip(F[n], q)]
        if n in BANDS:
            if n not in decoders:
                decoders[n] = band_decoder(elf, n, fnaddr[n])
            prefix = BANDS[n][1]
            reg, role = decoders[n](pc)
            c = prefix + ': ' + reg
            RR[prefix, role] = [a + b for a, b in zip(RR[prefix, role], q)]
            if 'pixels' in reg or 'blend' in reg:
                PR[prefix, role] = [a + b for a, b in zip(PR[prefix, role], q)]
        C[c] = [a + b for a, b in zip(C[c], q)]

    def row(name, f, div):
        base = f[1] - f[2] - f[3] - f[4]
        return '%9.0f %9.0f %9.0f | %8.0f %6.0f | %8.0f %6.0f %7.0f | %7.0f %6.0f | %6.3f  %s' % (
            f[0] / div, f[1] / div, base / div, f[2] / div, f[5] / div, f[3] / div, f[6] / div, f[8] / div, f[4] / div,
            f[7] / div, f[1] / div / 396000.0, name)

    hdr = '%9s %9s %9s | %8s %6s | %8s %6s %7s | %7s %6s | %6s  %s' % ('insns', 'cycles', 'base', 'ifetch', 'imiss',
                                                                          'dread', 'dmiss', 'fwait', 'wbuf', 'smiss', 'ms',
                                                                          'class')
    print('== %s: %d frames, %d pictures rasterised (%d by the packed path)%s' % (run, frames, pictures, scans,
          '' if split else ' [no fsplit files: whole-run counts / timed frames]'))
    for title, div in (('per DS frame', frames), ('per 3D picture', max(pictures, 1))):
        print('\n-- by class, %s' % title)
        print(hdr)
        tot = [0] * 9
        for c in sorted(C, key=lambda c: -C[c][1]):
            if c.startswith('2D'):
                continue
            print(row(c, C[c], div))
            tot = [a + b for a, b in zip(tot, C[c])]
        print(row('== 3D raster total', tot, div))
        for c in sorted(C):
            if c.startswith('2D'):
                print(row(c, C[c], div))
    div = max(pictures, 1)
    for symbol, (_, prefix, _, _, _) in BANDS.items():
        if symbol not in decoders:
            continue
        for title, roles in (('by what the instruction does (all regions)', RR),
                             ('pixel loops only, by what the instruction does', PR)):
            print('\n-- %s %s, per 3D picture' % (prefix, title))
            print(hdr)
            entries = [(role, totals) for (owner, role), totals in roles.items() if owner == prefix]
            for role, totals in sorted(entries, key=lambda item: -item[1][1]):
                print(row(role, totals, div))
    print('\n-- functions, per 3D picture')
    print(hdr)
    for n in sorted(F, key=lambda n: -F[n][1]):
        if F[n][1] / div >= 2000:
            print(row(n, F[n], div))

    # the data side: read misses by data structure (whole program, per frame), from the plugin's lines
    special = []
    if memlog:
        mem = {}
        for f in memlog.split(','):
            for l in open(f):
                m = re.match(r'mem: (\S+) ([0-9a-f]{8}) (\d+)', l)
                if m:
                    mem[m.group(1)] = (int(m.group(2), 16), int(m.group(3)))
        if 'core.gpu3DRenderer' in mem:
            a = mem['core.gpu3DRenderer'][0] + 8          # framebuffer[0] (Core *core; bool resShift; then the array)
            special.append((a, a + (256 * 192 + 168) * 4, '3D colour layer fb[0]'))
        for k, name in (('core.r3drows', 'rows block (packed depth + IDs)'), ('core.gpu3D', 'Gpu3D (lists, vertices)'),
                        ('mem.palette', 'palette'), ('core.gpuTurn', 'gpuTurn'), ('mem.ram', 'guest main RAM'),
                        ('blk.ctx', 'JIT/interp context'), ('jit9.arena', 'JIT9 code arena'),
                        ('r3df.arena', 'texture arena (decoded texels)')):
            if k in mem:
                special.append((mem[k][0], mem[k][0] + mem[k][1], name))
        for k in mem:
            if k.startswith('mem.vram'):
                special.append((mem[k][0], mem[k][0] + mem[k][1], 'VRAM ' + k[8:]))
        special.sort(key=lambda r: r[1] - r[0])
    dsyms = sorted((a, a + s, n) for a, s, n in data if s)
    dstart = [d[0] for d in dsyms]

    def where(a):
        for lo, hi, n in special:
            if lo <= a < hi:
                return n
        k = bisect.bisect_right(dstart, a) - 1
        if k >= 0 and a < dsyms[k][1]:
            n = dsyms[k][2]
            if n in ('ringB', 'r3df_ringmem'):
                return 'ringB (packed jobs, spans, profiles, LUT copies)'
            if n == 'arena_shim_heap':
                return 'heap %03x MB' % (a >> 20)
            return n
        return '? %03x MB' % (a >> 20)

    for title, fn in (('data read misses', 'model.out.dlines'), ('store misses', 'model.out.slines')):
        path = os.path.join(run, fn)
        if not os.path.exists(path):
            continue
        acc = collections.Counter()
        for l in open(path):
            p = l.split()
            if len(p) != 2:
                continue
            acc[where(int(p[0], 16))] += int(p[1])
        k = scale_d if fn.endswith('dlines') else scale_s
        print('\n-- %s by data structure, per DS frame (whole program%s)' % (title, ', scaled to the window' if split else ''))
        for name, n in acc.most_common(22):
            print('%9.0f  %s' % (n * k / frames, name))
    print()


if __name__ == '__main__':
    main()
