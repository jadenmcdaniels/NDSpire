#!/usr/bin/env python3
"""Turns ARM926 plugin output (pocketsnes-files/tools/calc_tools/speed/arm926.c) for
the headless NooDS harness into host instructions and milliseconds per DS
frame, by subsystem, by CPU and by function.

    speed_report.py RUN_DIR [FUNCS]       one run in detail
    speed_report.py --table RUN_DIR...    one line per run
    speed_report.py --compare BASE.txt NEW.txt [PCT]   two bench.sh tables (build/bench/LABEL.txt): host/frame and
        msModel per scene, new against base; exit 1 if a scene is in base but not new, or either number is more
        than PCT percent (default 1.0) higher in new (tools/speed/heldout_check.sh). Each scene's msModel change is
        also judged against its noise band (tools/speed/noise.txt): "faster" / "slower" only beyond it, else "noise"
    speed_report.py --noise TABLE...      the noise band from bench.sh tables of one source linked in several orders
        (tools/speed/noise_band.sh writes tools/speed/noise.txt with it)

RUN_DIR (tools/speed/calc_speed.sh makes it) holds model.out and symbols.txt (the
plain build, game_test) and, if the split runs ran, split7.out/split9.out and
split7_run.txt/split9_run.txt (game_split with bracket=7 / bracket=9: every
instruction of that CPU is bracketed by speed_cpu_begin/speed_cpu_end, the
plugin's rstart/rend, and the harness prints guest instructions per frame).

Milliseconds two ways, at MHZ (default 396):
  * instructions x CPI (default 2.58, the cycles per instruction fitted to
    PocketSNES speed tests on a CX II, pocketsnes-files/tests/calc_speed.sh);
  * the plugin's own cycle count (pipeline + 16 KB/8 KB caches + write
    buffer) with the memory timings given to it (calc_speed.sh passes
    fill=118,write=6,word=6,writeback=60, the fit in pocketsnes-files/TESTING.md).
Neither includes showing the picture on the calculator's LCD.
"""
import bisect
import collections
import os
import re
import sys

CPI = float(os.environ.get('CPI', '2.58'))
MHZ = float(os.environ.get('MHZ', '396'))


def ms(insns, cpi=CPI):
    return insns * cpi / (MHZ * 1000.0)


def read_model(path):
    lines = open(path).read().split('\n')
    end = lines.index('pcs')
    rows = {}
    for l in lines[:end]:
        p = l.split()
        if p:
            rows[p[0]] = p[1:]
    per_pc = []
    for l in lines[end + 1:]:
        if l.strip():
            pc, n, c = l.split()
            per_pc.append((int(pc, 16), int(n), int(c)))
    return rows, per_pc


def read_symbols(path):
    syms = []
    for l in open(path):
        p = l.rstrip('\n').split(' ', 2)
        if len(p) == 3 and p[1] in 'tTwW':
            syms.append((int(p[0], 16), p[2]))
    syms.sort()
    return syms


# Subsystems by (demangled) function name; first match wins
PARTS = [
    ('frame output (Gpu::getFrame)', r'Gpu::getFrame|Gpu::rgb6ToRgb8|Gpu::rgb5ToRgb8'),
    ('ARM interpreters + run loop', r'\bInterpreter::'),
    ('memory bus', r'\bMemory::|\bCp15::'),
    ('2D engines', r'\bGpu2D::'),
    ('3D geometry', r'\bGpu3D::|\bVertex::|\bMatrix::'),
    ('3D rasterizer', r'\bGpu3DRenderer::'),
    ('display timing/capture', r'\bGpu::'),
    ('scheduler/core', r'\bCore::|_Function_handler|std::_Bind|SchedEvent|std::function'),
    ('DMA', r'\bN?[Dd]ma::'),
    ('SPU (audio mixing)', r'\bSpu::'),
    ('other I/O + HLE BIOS', r'\b(Timers|Ipc|DivSqrt|Rtc|Spi|Input|Wifi|CartridgeNds|Cartridge|I2c|Aes|SdMmc|HleBios|'
                             r'HleArm7|ActionReplay|Dldi)::'),
    ('soft-float (no FPU)', r'^__aeabi_[df]|^__ieee754|^__(add|sub|mul|div|eq|ne|lt|le|gt|ge|un)[sd]f[23]|'
                            r'^__(fix|float|extend|trunc)|^sqrt|^__kernel_'),
    ('libgcc division (no divide insn)', r'^__aeabi_.*div|^__(u)?div|^__(u)?mod|^__udivmoddi4|^__divmoddi4|'
                                         r'^\.(u)?divsi3'),
    ('libc/libgcc other', r'^(memcpy|memset|memmove|malloc|free|calloc|realloc|_malloc_r|_free_r|__aeabi_|'
                          r'__sync_|__atomic_|operator new|operator delete|__gnu|_ZN|std::)'),
    ('harness', r'^(main|timing_frame_mark|speed_cpu_|fnv1a|writePpm)'),
]
PART_RE = [(n, re.compile(r)) for n, r in PARTS]


def run_engine(run):
    """What a run measured: its engine (RUN/engine, tools/speed/calc_speed.sh) and, for a run in bench.sh's own
    configuration, that one's name (RUN/config), as "core/shipped-1"; None if the run does not say"""
    def word(name):
        try:
            return open(os.path.join(run, name)).read().strip()
        except OSError:
            return ''
    return '/'.join(filter(None, [word('engine'), word('config')])) or None


def run_nopgo(run):
    """The modules of a run's binary built without their profile (RUN/nopgo, tools/speed/bench.sh)"""
    try:
        return set(open(os.path.join(run, 'nopgo')).read().split())
    except OSError:
        return set()


def use_engine(run):
    """ENGINE=core runs (RUN/engine says so) bucket functions by symbol prefix (tools/speed/buckets.txt)"""
    global PART_RE, TABLE_PARTS
    try:
        core = open(os.path.join(run, 'engine')).read().strip() == 'core'
    except OSError:
        core = False
    if not core:
        return
    PART_RE, TABLE_PARTS = [], []
    for l in open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'buckets.txt')):
        if l.strip() and not l.startswith('#'):
            short, name, rx = l.split(None, 2)
            PART_RE.append((name, re.compile(rx.strip())))
            TABLE_PARTS.append((short, name))


def part(name):
    for n, r in PART_RE:
        if r.search(name):
            return n
    return 'other'


def by_function(per_pc, syms):
    addrs = [a for a, _ in syms]
    funcs = collections.Counter()
    fcycles = collections.Counter()
    for pc, n, c in per_pc:
        i = bisect.bisect_right(addrs, pc) - 1
        name = syms[i][1] if i >= 0 else '?'
        funcs[name] += n
        fcycles[name] += c
    return funcs, fcycles


def guest_ops(path):
    if not os.path.exists(path):
        return None
    for l in open(path):
        m = re.search(r'guest instructions per frame: arm9 (\d+) arm7 (\d+)', l)
        if m:
            return int(m.group(1)), int(m.group(2))
    return None


def split_share(path):
    """(share of instructions, share of model cycles, instructions per frame, instructions per frame inside
    the bracketed CPU's opcodes)"""
    if not os.path.exists(path):
        return None
    rows, _ = read_model(path)
    ins = [int(x) for x in rows['frame_insns']]
    r = [int(x) for x in rows['render_insns']]
    cyc = [int(x) for x in rows['frames']]
    rc = [int(x) for x in rows['render_cycles']]
    return sum(r) / max(1, sum(ins)), sum(rc) / max(1, sum(cyc)), sum(ins) / len(ins), sum(r) / len(r)


def analyze(run):
    """Everything the report prints about one run directory, as a dict"""
    use_engine(run)
    r = {'run': run}
    rows, per_pc = read_model(os.path.join(run, 'model.out'))
    syms = read_symbols(os.path.join(run, 'symbols.txt'))
    insns = [int(x) for x in rows['frame_insns']]
    cycles = [int(x) for x in rows['frames']]
    n = r['n'] = len(insns)
    tot = rows['cycles']
    r['stat'] = dict(zip(tot[1::2], map(int, tot[2::2])))   # instructions, imiss, dmiss, storemiss, ...
    r['model'] = ' '.join(rows['model'])
    r['ins_avg'] = sum(insns) / n
    r['cyc_avg'] = sum(cycles) / n
    s = sorted(insns)
    r['min'], r['max'], r['p95'] = s[0], s[-1], s[max(0, int(n * 0.95) - 1)]
    funcs, fcycles = by_function(per_pc, syms)
    r['funcs'], r['fcycles'] = funcs, fcycles
    r['total'] = sum(funcs.values())
    r['tail'] = r['total'] - sum(insns)
    parts = collections.Counter()
    pcycles = collections.Counter()
    for name, c in funcs.items():
        parts[part(name)] += c
        pcycles[part(name)] += fcycles[name]
    r['parts'], r['pcycles'] = parts, pcycles
    r['ops'] = guest_ops(os.path.join(run, 'split7_run.txt')) or guest_ops(os.path.join(run, 'split9_run.txt'))
    r['s7'] = split_share(os.path.join(run, 'split7.out'))
    r['s9'] = split_share(os.path.join(run, 'split9.out'))
    return r


def print_detail(r, nfuncs):
    n, ins_avg, cyc_avg, stat = r['n'], r['ins_avg'], r['cyc_avg'], r['stat']
    print('%d frames measured; host ARM instructions per DS frame: mean %.0f, min %d, 95%% %d, max %d'
          % (n, ins_avg, r['min'], r['p95'], r['max']))
    print('  at %.0f MHz, CPI %.2f: %.1f ms per frame (mean), %.1f ms (95%% of frames); 60 fps needs 16.7 ms'
          % (MHZ, CPI, ms(ins_avg), ms(r['p95'])))
    print('  cache model (%s): %.0f cycles per frame = %.1f ms, CPI %.2f; per frame %.0f I-cache misses, '
          '%.0f D-cache read misses, %.0f store misses'
          % (r['model'], cyc_avg, cyc_avg / (MHZ * 1000), cyc_avg / ins_avg, stat['imiss'] / n, stat['dmiss'] / n,
             stat['storemiss'] / n))
    print('  = %.1fx the 60 fps budget by CPI, %.1fx by the cache model'
          % (ms(ins_avg) / 16.667, cyc_avg / (MHZ * 1000) / 16.667))
    print('By subsystem (host instructions per frame, share, ms at CPI %.2f, ms by the cache model; the '
          'per-function totals also hold the %.0f instructions after the last frame: exit, last dump):'
          % (CPI, r['tail']))
    for name, c in r['parts'].most_common():
        print('  %-34s %10.0f  %5.1f%%  %6.2f ms  %6.2f ms'
              % (name, c / n, 100.0 * c / r['total'], ms(c / n), r['pcycles'][name] / n / (MHZ * 1000)))
    ops, s7, s9 = r['ops'], r['s7'], r['s9']
    if ops:
        print('Guest instructions per frame (split build): ARM9 %d, ARM7 %d' % ops)
        print('  host instructions per guest instruction, all of the frame / both CPUs: %.1f'
              % (ins_avg / max(1, ops[0] + ops[1])))
    if s7 and s9:
        print('By CPU (split builds: the share of instructions run inside each CPU\'s opcodes, i.e. fetch, '
              'decode, execute and the memory and I/O accesses it makes; applied to the plain build\'s mean; '
              'the split builds run %.1f%% more instructions, their counters; "in split" is the split build\'s '
              'own count inside the brackets, an upper bound):'
              % (100.0 * (s9[2] - ins_avg) / ins_avg))
        rest = 1 - s9[0] - s7[0]
        rest_c = 1 - s9[1] - s7[1]
        for label, sh, shc, g, a in (('inside ARM9 opcodes', s9[0], s9[1], ops[0] if ops else 0, s9[3]),
                                     ('inside ARM7 opcodes', s7[0], s7[1], ops[1] if ops else 0, s7[3]),
                                     ('outside both (events: 2D/3D/timers/DMA/SPU, loop)', rest, rest_c, 0, 0)):
            per = ' %6.1f host per guest instruction (%.1f in split)' % (sh * ins_avg / g, a / g) if g else ''
            print('  %-50s %5.1f%% of instructions %10.0f  %6.2f ms; %5.1f%% of model cycles  %6.2f ms%s'
                  % (label, 100 * sh, sh * ins_avg, ms(sh * ins_avg), 100 * shc, shc * cyc_avg / (MHZ * 1000), per))
    print('The %d busiest functions (host instructions per frame, share, model cycles per instruction):' % nfuncs)
    for name, c in r['funcs'].most_common(nfuncs):
        print('  %9.0f  %5.1f%%  %4.2f  %-30s %s'
              % (c / n, 100.0 * c / r['total'], r['fcycles'][name] / max(1, c), part(name)[:30], name[:90]))


TABLE_PARTS = [('interp', 'ARM interpreters + run loop'), ('mem', 'memory bus'), ('2D', '2D engines'),
               ('3Dgeo', '3D geometry'), ('3Dras', '3D rasterizer'), ('out', 'frame output (Gpu::getFrame)'),
               ('div', 'libgcc division (no divide insn)'), ('libc', 'libc/libgcc other'), ('DMA', 'DMA'),
               ('SPU', 'SPU (audio mixing)')]


def print_table(runs):
    use_engine(runs[0])
    print('%-15s %4s %11s %7s %7s %8s %7s %5s %5s %5s | %s | other'
          % ('scene', 'frms', 'host/frame', 'ms@CPI', 'msModel', 'guest9', 'guest7', 'h/g', 'ARM9', 'ARM7',
             ' '.join('%6s' % k for k, _ in TABLE_PARTS)))
    for run in runs:
        r = analyze(run)
        ops = r['ops'] or (0, 0)
        s9 = '%4.0f%%' % (100 * r['s9'][0]) if r['s9'] else '    -'
        s7 = '%4.0f%%' % (100 * r['s7'][0]) if r['s7'] else '    -'
        shares = [100.0 * r['parts'][p] / r['total'] for _, p in TABLE_PARTS]
        print('%-15s %4d %11.0f %7.1f %7.3f %8d %7d %5.0f %s %s | %s | %4.1f%%'
              % (os.path.basename(run.rstrip('/')), r['n'], r['ins_avg'], ms(r['ins_avg']),
                 r['cyc_avg'] / (MHZ * 1000), ops[0], ops[1], r['ins_avg'] / max(1, ops[0] + ops[1]), s9, s7,
                 ' '.join('%5.1f%%' % x for x in shares), 100 - sum(shares)))
    print('host/frame: mean host ARM instructions per DS frame; ms@CPI: x %.2f cycles / %.0f MHz; msModel: the '
          'ARM926 cache model\'s cycles; guest9/7: guest instructions per frame; h/g: host per guest instruction '
          '(whole frame); ARM9/ARM7: share of host instructions inside that CPU\'s opcodes (split builds); then '
          'shares by function' % (CPI, MHZ))
    # the engine measured (calc_speed.sh's RUN/engine): the noise bands hold for the engine they were measured with
    engines = {}
    for run in runs:
        engines.setdefault(run_engine(run), []).append(os.path.basename(run.rstrip('/')))
    if len(engines) == 1:
        if None not in engines:
            print('engine: %s' % next(iter(engines)))
    else:   # (one line for each, with its scenes: the compare tools judge scene by scene)
        for engine, scenes in engines.items():
            print('engine: %s %s' % (engine or 'unknown', ' '.join(scenes)))
    nopgo = set().union(*(run_nopgo(run) for run in runs))
    if nopgo:
        print('no-profile: %s' % ' '.join(sorted(nopgo)))


def read_table(path):
    rows = {}
    for line in open(path):
        f = line.split()
        if len(f) > 5 and f[1].isdigit() and f[2].isdigit():
            rows[f[0]] = (int(f[2]), float(f[4]))
    return rows


def table_engines(path, default=None):
    """{scene: engine} of a bench.sh table (print_table): its "engine: NAME" line, or its "engine: NAME SCENE..." lines
    when the scenes differ. default (None: not known) for a table or a scene that states none"""
    engines = dict.fromkeys(read_table(path), default)
    for line in open(path):
        f = line.split()
        if f[:1] == ['engine:'] and len(f) > 1 and f[1] not in ('mixed', 'unknown'):   # (mixed: an older table's)
            engines.update(dict.fromkeys(f[2:] or engines, f[1]))
    return engines


def pair_engines(base_path, new_path, default=None):
    """{scene: (its engine in the base, in the new table)} for the scenes in both"""
    base, new = table_engines(base_path, default), table_engines(new_path, default)
    return {s: (base[s], new[s]) for s in base if s in new}


def differ(pair):
    """Are the two sides known to be of different engines or configurations?"""
    return None not in pair and pair[0] != pair[1]


def table_nopgo(path):
    """The modules a bench.sh table says were built without their profile (its "no-profile:" line)"""
    for line in open(path):
        f = line.split()
        if f[:1] == ['no-profile:']:
            return set(f[1:])
    return set()


def nopgo_note(base_path, new_path):
    """What to say when the two sides of a compare were not built with the same modules' profiles; None if they were"""
    base, new = table_nopgo(base_path), table_nopgo(new_path)
    if base == new:
        return None
    lost, back = sorted(new - base), sorted(base - new)
    return ('%s: part of the change can be the profile, not the code (tools/pgo_cc.sh; retrain it to tell them apart)'
            % '; '.join(['built without the profile only in the new one: %s' % ', '.join(lost)] * bool(lost) +
                        ['only in the base: %s' % ', '.join(back)] * bool(back)))


NOISE_TXT = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'noise.txt')


def noise(tables):
    """The noise band (issue #11) from bench.sh tables of one source linked in several orders (noise_band.sh): per
    scene in all of them, the spread (max - min) of host/frame and of msModel, in percent of the median"""
    runs = [read_table(t) for t in tables]
    stated = [table_engines(t, 'not stated') for t in tables]
    for name in runs[0]:
        names = sorted({s[name] for s in stated if name in s})
        if len(names) > 1:
            sys.exit('speed_report --noise: the tables are of different engines (%s: %s)' % (name, ', '.join(names)))
    # noise.txt states one engine: the scenes of another configuration (their own settings) get no band
    engines = [e for e, _ in collections.Counter(stated[0].values()).most_common()]
    other = [name for name in runs[0] if stated[0][name] != engines[0]]
    if other:
        print('no band for %s: not %s' % (', '.join(other), engines[0]), file=sys.stderr)
    print('# scene         host%%    ms%%  ms_spread  layouts  (tools/speed/noise_band.sh; %s)'
          % ' '.join(os.path.basename(t) for t in tables))
    if engines[0] != 'not stated':
        print('# engine: %s' % engines[0])
    for name in runs[0]:
        if name in other or not all(name in r for r in runs):
            continue
        hs, ms_ = sorted(r[name][0] for r in runs), sorted(r[name][1] for r in runs)
        mh, mm = hs[len(hs) // 2], ms_[len(ms_) // 2]
        print('%-15s %6.2f %6.2f %10.3f %8d' % (name, 100.0 * (hs[-1] - hs[0]) / max(1, mh),
                                                 100.0 * (ms_[-1] - ms_[0]) / max(1e-9, mm), ms_[-1] - ms_[0], len(runs)))


def read_noise(path=NOISE_TXT):
    """tools/speed/noise.txt: {scene: (host band %, msModel band %)}; {} if there is none"""
    bands = {}
    try:
        lines = open(path).read().split('\n')
    except OSError:
        return bands
    for line in lines:
        f = line.split()
        if len(f) >= 3 and not f[0].startswith('#'):
            bands[f[0]] = (float(f[1]), float(f[2]))
    return bands


def noise_engine(path=NOISE_TXT):
    """The engine noise.txt's bands were measured with (its "# engine: NAME" line); None if it does not say"""
    try:
        for line in open(path):
            f = line.split()
            if len(f) == 3 and f[:2] == ['#', 'engine:']:
                return f[2]
    except OSError:
        pass
    return None


def bands_for(engines, path=NOISE_TXT):
    """(bands, why): noise.txt's bands if each of engines (the two sides of a compare; None: not known) is the engine
    they were measured with. Else no bands and the reason: another binary's layout noise is not this one's."""
    bands = read_noise(path)
    if not bands:
        return {}, None
    name = 'tools/speed/noise.txt' if path == NOISE_TXT else path
    measured = noise_engine(path)
    if measured is None:
        return {}, ('%s does not state its engine: measure again (tools/speed/noise_band.sh)'
                    % name)
    if all(e == measured for e in engines):
        return bands, None
    return {}, ('the noise bands (%s) were measured with ENGINE=%s, and this compares %s: not judged'
                % (name, measured, ' with '.join('ENGINE=%s' % e if e else 'a table that does not '
                                                                  'state its engine' for e in engines)))


def verdict(dm, band):
    """An A/B change of msModel (percent) against the scene's noise band (percent; None: not measured)"""
    if band is None:
        return 'no band'
    if dm < -band:
        return 'faster'
    if dm > band:
        return 'slower'
    return 'noise'


def compare(base_path, new_path, pct, engine=None):
    """engine: the engine of a table that does not state its own (one from before bench.sh's tables did)"""
    base, new = read_table(base_path), read_table(new_path)
    engines = pair_engines(base_path, new_path, engine)
    apart = {name: pair for name, pair in engines.items() if differ(pair)}
    for pair in dict.fromkeys(apart.values()):
        print('not comparable%s: %s is of %s, %s of %s (tools/speed/shipped.txt). Bench both the same way'
              % ('' if len(apart) == len(engines) else ' (%s)' % ', '.join(n for n in apart if apart[n] == pair),
                 base_path, pair[0], new_path, pair[1]))
    if apart and len(apart) == len(engines):
        return 1
    judged = {name: bands_for(pair) for name, pair in engines.items() if name not in apart}
    bands = {name: b[name] for name, (b, _) in judged.items() if name in b}
    why = next((w for _, w in judged.values() if w), None)
    bad = 0
    faster, unbanded = [], []
    print('%-15s %11s %11s %7s %8s %8s %7s %6s  %s' % ('scene', 'base host', 'new host', 'delta', 'base ms', 'new ms',
                                                       'delta', 'band', 'ms verdict'))
    for name, (bh, bm) in base.items():
        if name not in new:
            print('%-15s missing from %s' % (name, new_path))
            bad += 1
            continue
        if name in apart:
            continue
        nh, nm = new[name]
        dh, dm = 100.0 * (nh - bh) / max(1, bh), 100.0 * (nm - bm) / max(1e-9, bm)
        band = bands[name][1] if name in bands else None
        v = verdict(dm, band)
        if v == 'faster':
            faster.append(name)
        if band is None:
            unbanded.append(name)
        slow = dh > pct or dm > pct
        bad += slow
        print('%-15s %11d %11d %+6.2f%% %8.3f %8.3f %+6.2f%% %6s  %s%s'
              % (name, bh, nh, dh, bm, nm, dm, '-' if band is None else '%.2f%%' % band, v,
                 '  SLOWER' if slow else ''))
    print('%d scene(s) slower than base by more than %.2f%%' % (bad, pct) if bad else
          'no scene slower than base by more than %.2f%%' % pct)
    print('faster beyond the noise band (tools/speed/noise.txt): %s' % (', '.join(faster) or 'none') if bands else
          why or
          'no noise bands (tools/speed/noise.txt): run tools/speed/noise_band.sh before counting a gain as a win')
    note = nopgo_note(base_path, new_path)
    if note:
        print(note)
    if bands and unbanded:
        print('no band, so not judged: %s (tools/speed/noise_band.sh %s)' % (', '.join(unbanded), ' '.join(unbanded)))
    return 1 if bad or apart else 0


def main():
    if sys.argv[1] == '--noise':
        noise(sys.argv[2:])
        return
    if sys.argv[1] == '--compare':
        # --compare BASE.txt NEW.txt [PCT] [--engine NAME]
        args, engine = sys.argv[2:], None
        if '--engine' in args:
            i = args.index('--engine')
            engine = args[i + 1]
            del args[i:i + 2]
        sys.exit(compare(args[0], args[1], float(args[2]) if len(args) > 2 else 1.0, engine))
    if sys.argv[1] == '--table':
        print_table(sys.argv[2:])
        return
    print_detail(analyze(sys.argv[1]), int(sys.argv[2]) if len(sys.argv) > 2 else 30)


if __name__ == '__main__':
    main()
