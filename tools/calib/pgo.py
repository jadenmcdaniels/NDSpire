#!/usr/bin/env python3
"""Private profile-guided builds. From the root after sourcing the toolchain env:
    tools/calib/pgo.py           # calibration only, build/feed
    tools/calib/pgo.py --paired  # calibration + calculator, build/paired
    tools/calib/pgo.py --export  # --paired, then the calculator profile into pgo/ (mk/pgo.mk: make tns uses it)
    tools/calib/pgo.py --export r3df_raster r3df_span   # the same, but only these modules' counters are new
    tools/calib/pgo.py --export --changed memory core   # and in these only those of the functions that changed
With modules named, every other one keeps the counters in pgo/, so its code stays the same to the byte: a change of
one part of the program retrains that part. (A full retrain after a change of the rasteriser alone also moved 2,325 of
the 3,277 other functions to other sets of the instruction cache, and speedtrap, acww and mph lost 0.2 to 0.7 ms.)
--changed does the same inside a module: a function whose control flow is the one pgo/ knows keeps its counters too, so
GCC inlines there as before. For a module that lost or got a few branches. Requires matching gcov version, training run
count, and per-function counter tag sets between old and new .gcda files.
Requires the existing build/ndz-usb/{platinum,nsmb,mkds}.ndz and
build/ckpt/on-{p,n,m}.state fixtures, and jamclown.nds in $NDSPIRE_TESTROMS. Each run trains afresh under build/
and publishes only after the requested links pass the layout checks.
Keep these outputs private. Never link QEMU objects into a calculator build
(_TINSPIRE changes the JIT and raster code).
"""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import shlex
import shutil
import struct
import subprocess as sp
import sys
import tempfile

BUILD = Path('build')
MODULES = set("""
    interp interp_glue jit jit_emit g2d g2d_bg g2d_fast g2d_obj g2d_lcd
    r3df_raster r3df_span r3df_tex r3df_lcd v35_codec geom_arm
    timers core gpu gpu_2d gpu_2d_g2d gpu_3d gpu_3d_renderer div_sqrt spu dma memory
    hle_arm7 cartridge snd_drv snd_hle
""".split())
# Different control flow for cache maintenance, self-tests and emission diagnostics
# in the JIT. r3df_raster and interp_glue match the calculator with -DNDS_TNS_PARITY.
PAIRED = MODULES - {'jit', 'jit_emit'}
PARITY = {'r3df_raster', 'interp_glue'}
LIMIT = 'gpu gpu_3d spu jit dma core snd_drv snd_hle r3df_raster interp_glue'.split()
USE = """-fprofile-use -fprofile-partial-training -fno-reorder-functions
    -fno-unroll-loops -fno-peel-loops -fno-ipa-cp-clone -fno-reorder-blocks-and-partition
    -Werror=missing-profile -Werror=coverage-mismatch""".split()
SMALL = """-fno-tracer --param=inline-unit-growth=8 --param=large-unit-insns=0
    --param=inline-min-speedup=65 -fno-inline-functions-called-once""".split()
SCENES = [
    ('platinum-t1', 'platinum', 'p', 19060, 300, 'tools/speed/games/platinum.keys', 1),
    ('plat-walk-t0', 'platinum', 'p', 19123, 500, 'tools/speed/games/plat-walk-long.keys', 0),
    ('nsmb-t0', 'nsmb', 'n', 3400, 300, 'tools/speed/games/nsmb.keys', 0),
    ('mkds-t1', 'mkds', 'm', 2160, 300, 'tools/speed/games/mkds.keys', 1),
    # A freely published ROM from its boot (tools/speed/scenes.txt), for what the three games no longer run since their
    # polygons go to kernels in assembler: the band walker in C and its sides. A few stray polygons in training are worse
    # than none: GCC takes the code for cold (jamclown lost 4.5 ms a frame so, EXP-0118).
    ('jamclown-t0', 'jamclown', None, 400, 300, None, 0),
]
# jamclown-t0 is for the C 3D band walker (EXP-0118): its polygon-heavy, silent workload raises gcov's sum_max by ~48%
# (6.0M -> 8.9M), skewing GCC's hotness threshold in sound/CPU/GPU modules. Only the rasteriser modules count it, whichever
# modules are trained together: the scenes in RASTER_SCENES run last, and train() gives the others back the counters they
# had before those.
RASTER_SCENES = {'jamclown-t0'}
RASTER_MODULES = {'r3df_raster', 'r3df_span', 'r3df_tex'}


def scenes_of(name):
    """The scenes that a module's counters are from"""
    return [s for s in SCENES if name in RASTER_MODULES or s[0] not in RASTER_SCENES]

# Issue #115: functions of the hot stretch are smaller without the DSi's branches and the high words of IE and IF. The one
# behind each of them begins where it did, that many bytes into the stretch: all of it stays in the cache sets its order
# was searched with. (The next search for an order starts without this list.) runCommands: behind an_scan_block, which is no
# longer there, as GCC puts the analyzer's whole scan into it under the profile.
PLACES = """
    _ZZN4CoreC4ENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES5_iiiiiiiiENUlPviE8_4_FUNES6_i 0x400
    _ZN3Dma10readDmaCntEi 0x11b0
    _ZN5Gpu3D5wsAddEv 0x18fc
    _ZN5Gpu3D12beginVtxsCmdEj 0x1a5c
    _ZN6Timers11writeTmCntLEitt 0x2148
    _ZN11Interpreter16sendInterruptActEv 0x24ac
    jit_resume_peek 0x256c
    interp_jit_find 0x34f4
    _ZN5Gpu3D15processVerticesEv 0x3680
    spu_batch_arm 0x3ea8
    _ZN5Gpu3D9normalCmdEj 0x4e40
    _ZN5Gpu3D10addPolygonEv 0x5160
    jit_memo_ok 0x75e4
    _ZN3Spu11startWindowEv 0x849c
    _ZN5Gpu3D7lazyEndEj 0x8dd0
    _ZN5Gpu3D11writeGxFifoEjj 0x90b0
    _ZN7DivSqrt10squareRootEv 0xa3bc
    _ZN5Gpu3D11runCommandsEv 0xa54c
    _Z14spu_defer_wakeP4Core 0xb044
    _ZZN4CoreC4ENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEES5_iiiiiiiiENUlPviE3_4_FUNES6_i 0xbe18
    _ZN5Gpu3D11skipRunLazyEPKjS1_Pj 0xe068
""".split()


def scenes_for(only):
    """The scenes to run to train these modules (none named: all of them)"""
    return [s for s in SCENES if s[0] not in RASTER_SCENES or not only or only & RASTER_MODULES]


def require(ok, message):
    if not ok:
        sys.exit(message)


def ordering(training, order=BUILD / 'gen/hot_sections_arm.ld', paired=False):
    text = order.read_text()

    def edit(old, new, count=1):
        nonlocal text
        require(text.count(old) == count, f'Unexpected linker layout near {old}')
        text = text.replace(old, new)

    if training:
        # Instrumentation expands the cold sound objects. Keep the final 60 KiB assertion intact.
        edit('nds_cold_begin + 0xF000', 'nds_cold_begin + 0x40000', 2)
    else:
        # GCC merges sendInterrupt under the profile.
        edit('_ZN11Interpreter13sendInterruptEi.part.0)', '_ZN11Interpreter13sendInterruptEi)')
        # Wave A grew replayDlRef (0x8dc -> 0xda8 B): from a page boundary the replay chain stays within the 0x3000
        # the display-list group may take before the mask kernels (it overflowed from 0xc00 into page four).
        edit('    . = ALIGN(0x400);\n    *(.text._ZN5Gpu3D11replayDlRefEjiPKhS1_PKj)\n',
             '    . = ALIGN(0x1000);\n    *(.text._ZN5Gpu3D11replayDlRefEjiPKhS1_PKj)\n')
        # Keep the display-list group compact by moving two helpers before replay.
        for name in ('_ZN5Gpu3D10finishListEv', 'r3df_scan_shapes.constprop.0'):
            line = f'    *(.text.{name})\n'
            edit(line, '')
            anchor = '    *(.text._ZN5Gpu3D10skimStreamEPKhRPKjjj)\n'
            if name.startswith('r3df_'):   # (its room, as in hot_sections.ld)
                line = f'    nds_shapes_room = .;\n{line}    . = MAX(., nds_shapes_room + 0xa84);\n'
            edit(anchor, anchor + line)
        if paired:
            # PGO shrinks the hot stretch by ~2 KB vs PGO=0 (Dma::transfer, lazyEnd, interp_glue),
            # so jit_c_fallback fits back in its trace-searched slot while leaving >1 KB of headroom
            # inside 0x10000 (0xfbe8). Placing jit_head.constprop.0 + v35_decode right after
            # scanline355 offsets scanline355's -204 B PGO shrink so downstream trace-searched
            # cache-set offsets stay intact.
            edit('    *(.text.jit_c_fallback)\n', '')
            edit('  *(.text._ZL8g2dGet3dPvi)\n', '  *(.text._ZL8g2dGet3dPvi)\n  *(.text.jit_c_fallback)\n')
            edit('    *(.text.interp_scan_block .text.jit_head .text.jit_head.*)   /* EXP-0102: in the room before the next boundary */\n', '')
            edit('  *(.text._ZN3Gpu11scanline355Ev)\n',
                 '  *(.text._ZN3Gpu11scanline355Ev)\n  *(.text.jit_head.constprop.0)\n  *(.text.v35_decode)\n')
            # On-chip in place of the rasteriser's polygon record in C (712 bytes), which only the tests run since its kernel
            # is in assembler (r3df_kspan_poly_arm): the JIT's slow store (404 B) and the fast ARM/Thumb block scanner
            # (308 B, 404 + 308 = 712 = 0x2c8 exact fit). What is behind either keeps its place.
            edit('  *(.text.r3df_kspan_poly)\n',
                 '  nds_kspan_room = .;\n  *(.text.jit_g_write)\n  *(.text.interp_scan_block)\n  . = MAX(., nds_kspan_room + 0x2c8);\n')
            edit('    *(.text.jit_g_write)\n', '    . = . + 0x194;\n')
            # Keep clipPolygonSlow's inner lambda (1,000 B) right after nds_hot_end rather than
            # inside the 64 KB stretch: leaves >1 KB spare (0xfbe8 <= 0x10000) while preserving
            # the exact addresses of the post-stretch helpers (memo_irq etc.) and unlisted tail.
            edit('  KEEP(*(.text.nds_hot_end))\n',
                 '  KEEP(*(.text.nds_hot_end))\n'
                 '    *(.text._ZZN5Gpu3D15clipPolygonSlowEiENKUlbiP6VertexS1_E_clEbiS1_S1_)\n')
            for name, offset in zip(PLACES[::2], PLACES[1::2]):
                line = f'  *(.text.{name})\n'
                edit(line, f'  . = MAX(., nds_hot_begin + {offset});\n{line}')
            # Pack the fast block scanner's warm tails and thumb_to_arm's entry + hottest handlers into the free
            # on-chip SRAM padding ahead of the PLACES anchors above (each fits strictly within its existing gap,
            # so zero other functions move).
            sram_gaps = [
                ('interp_scan_arm_hi', '0x849c'),       # 124 B <= 128 B
                ('thumb_to_arm', '0x3680'),             # 112 B <= 116 B (entry + 16-way dispatch + inline BL)
                ('interp_scan_thumb_hi', '0xa3bc'),     #  80 B <=  92 B
                ('interp_scan_arm_rd15', '0x2148'),     #  92 B <=  92 B
                ('interp_scan_arm_cls0_hot', '0x11b0'), #  72 B <=  72 B
                ('interp_scan_arm_lse_hot', '0x400'),   #  64 B <=  68 B
                ('t2a_ldst_imm', '0xa54c'),             #  52 B <=  52 B
                ('interp_scan_thumb_bc', '0x5160'),     #  40 B <=  48 B
                ('interp_scan_thumb_br', '0x75e4'),     #  44 B <=  48 B
                ('interp_scan_thumb_back', '0xb044'),   #  44 B <=  48 B
                ('t2a_ldr_lit', '0x24ac'),              #  40 B <=  40 B
                ('t2a_shimm', '0x3ea8'),                #  40 B <=  40 B
                ('t2a_ldst_sp', '0x4e40'),              #  36 B <=  36 B
                ('t2a_mov_cmp_imm', '0xbe18'),          #  36 B <=  36 B
            ]
            for sec, offset in sram_gaps:
                edit(f'    *(.text.{sec})\n', '')
                anchor = f'  . = MAX(., nds_hot_begin + {offset});\n'
                edit(anchor, f'  *(.text.{sec})\n{anchor}')
            # Offset t2a_body inside nds_an2 to cache-set offset 0xc80..0x060, avoiding all 4-way conflicts with
            # interp_decode_raw (0x610..0xc1b) and interp_decode_arm (0x200..0xc7b).
            edit('    *(.text.t2a_body)\n', '    . = nds_an2 + 0x3a0;\n    *(.text.t2a_body)\n')
        else:
            # With jit.c profiled too (not in the shipped pair) GCC folds jit_step_post into its caller.
            edit('  *(.text.jit_step_post)\n', '')
    return text


def recipes(out, paired=False):
    # Inherit the real calibration link and object-specific flags (including cold sound).
    base = out if paired else BUILD
    modules = PAIRED if paired else MODULES
    target = base / 'calib-model/nds4nspire.elf'
    plan = sp.check_output(['make', '-Bn', 'CCACHE=', 'PGO=0', f'BUILD={base}', target], text=True)
    objects, commands, link = {}, {}, None
    for line in plan.splitlines():
        if not line.startswith('arm-none-eabi-'):
            continue
        cmd = shlex.split(line)
        obj = Path(cmd[-1])
        if obj == target:
            link = cmd
        elif '-c' in cmd and obj.is_relative_to(base / 'arm-qemu') and obj.stem in modules:
            require(obj.stem not in commands and cmd[-2] == '-o', f'Ambiguous recipe for {obj}')
            objects[str(obj)] = cmd[-1] = str(out / obj.name)
            if paired and obj.stem in PARITY:
                cmd = cmd[:-2] + ['-DNDS_TNS_PARITY'] + cmd[-2:]
            commands[obj.stem] = cmd
    require(link and link[-2] == '-o' and commands.keys() == modules
            and all(link.count(o) == 1 for o in objects), 'Unexpected calib-model recipes')
    return commands, [objects.get(x, x) for x in link]


def use_flags(name):
    return USE + (SMALL if name in LIMIT else [])


def profile_path_flags(out, dumpdir):
    """Keep GCC's local-function key on dumpdir while reading/writing .gcda counters inside out."""
    if dumpdir == out:
        return []
    return ['-dumpdir', f'{dumpdir}/', f'-fprofile-dir={out}', f'-fprofile-prefix-path={dumpdir.resolve()}']


def build(out, commands, link, training, base=BUILD, dumpdir=None):
    path_flags = profile_path_flags(out, dumpdir or out)

    def compile_one(name):
        flags = path_flags + (['-fprofile-generate'] if training else use_flags(name))
        # The C++ recipes suppress warnings. Keep missing/mismatched profile errors visible.
        cmd = ['-Wno-invalid-offsetof' if arg == '-w' else arg for arg in commands[name]]
        sp.check_call(cmd + flags)

    with ThreadPoolExecutor(4) as pool:
        list(pool.map(compile_one, commands))
    ld = out / ('train.ld' if training else 'hot.ld')
    order = base / 'gen/hot_sections_arm.ld'
    ld.write_text(ordering(training, order, paired=base == out))
    cmd = link.copy()
    cmd[cmd.index(f'-Wl,--section-ordering-file={order}')] = f'-Wl,--section-ordering-file={ld}'
    elf = out / ('train.elf' if training else 'nds4nspire.elf')
    cmd[-1] = str(elf)
    sp.check_call(cmd + (['-lgcov'] if training else [f'-Wl,-Map={out}/map']))
    return elf


def scene_rom(game, key):
    """The scene's source: the packed dump, or the published ROM (packed into the run's folder: the training program reads .ndz)."""
    if key:
        return f'build/ndz-usb/{game}.ndz'
    return sp.check_output(['tools/romdir.sh'], text=True).strip() + f'/{game}.nds'


def scene_words(game):
    for line in Path('tools/speed/scenes.txt').read_text().splitlines():
        if line.split()[:1] == [game]:
            return ' '.join(line.split()[4:])
    sys.exit(f'No scene {game} in tools/speed/scenes.txt')


def train(out, elf, modules=MODULES, scenes=SCENES):
    qemu = Path.home() / 'nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm'
    # Serial runs accumulate in the same counters. No concurrent writers or profile filtering.
    labels = [s[0] for s in scenes]
    require(labels == sorted(labels, key=RASTER_SCENES.__contains__), 'The rasteriser\'s scenes must run last')
    before = None   # (the other modules' counters without the rasteriser's scenes)
    for label, game, key, start, count, keys, turn in scenes:
        if label in RASTER_SCENES and before is None:
            before = {name: (out / f'{name}.gcda').read_bytes() for name in sorted(set(modules) - RASTER_MODULES)}
        args = out / f'{label}.args'
        rom = scene_rom(game, key)
        if not key:
            sp.check_call([sys.executable, 'tools/ndz.py', '-o', out, rom], stdout=sp.DEVNULL)
            rom = out / f'{game}.ndz'
        # the scene's keys and where it starts: a file and a state, or its line in scenes.txt and the ROM's boot
        begin = f'args={keys} loadstate=build/ckpt/on-{key}.state' if key else scene_words(game)
        args.write_text('\n'.join(f"""measure={start} {begin}
            r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 spusilent=0 audio=1
            out565=1 sram=2 rom=stream cache=2304 sndhle=3 turn={turn} quiet=1""".split()) + '\n')
        print('Training', label, flush=True)
        log = out / f'{label}.log'
        with log.open('w') as stream:
            sp.check_call(['tools/speed/qemu_guest.sh', qemu, '-cpu', 'arm926', '--',
                           elf, rom, str(start + count), f'args={args}'],
                          stdout=stream, stderr=sp.STDOUT)
        data = log.read_text()
        require(f'done frames={start + count} ' in data and 'profiling error' not in data,
                f'Incomplete profile, see {log}')

    for name, data in (before or {}).items():
        (out / f'{name}.gcda').write_bytes(data)
    profiles = [out / f'{name}.gcda' for name in sorted(modules)]
    dump = sp.check_output(['arm-none-eabi-gcov-dump', *profiles], text=True)
    runs = re.findall(r'OBJECT_SUMMARY runs=(\d+)', dump)
    # (a module that is not exported, a rasteriser's among them, may have run in fewer scenes than its own)
    want = [str(sum(s in scenes_of(name) for s in scenes)) for name in sorted(modules)]
    require(runs == want, 'Incomplete gcov training runs')


def check(elf, link, tns=False):
    # Match tests/suites/tns_link's checks for this link's crt0 and ARM cold tail.
    nm = sp.check_output(['arm-none-eabi-nm', elf], text=True)
    symbols = {name: int(addr, 16) for addr, name in
               re.findall(r'^([0-9a-f]+) [tTwW] (\S+)$', nm, re.M)}
    begin, end = symbols['nds_hot_begin'], symbols['nds_hot_end']
    require('__gcov' not in nm, 'Instrumentation in final link')
    if tns:
        require(symbols.get('_start') == 0 and 'jit_write_code' in symbols
                and not re.search(r' (?:blk_test_|jit_test_|_ZN7BlkGlue12check_tablesEv)', nm),
                'Bad calculator startup or test hooks')
    require(begin == (0x1000 if tns else 0x9000) and 0 < end - begin <= 0x10000, 'Bad hot stretch')
    idle_check = symbols.get('_ZZN3Gpu14rangeIdleLinesEjjRjPKjjENKUljE_clEj')
    require(symbols['_ZN3Gpu14rangeIdleLinesEjjRjPKjj']
            < symbols['_ZNK13Gpu3DRenderer11canFastNoopEi'] < begin
            and (idle_check is None or symbols['_ZN3Gpu14rangeIdleLinesEjjRjPKjj'] < idle_check
                 < symbols['_ZNK13Gpu3DRenderer11canFastNoopEi']), 'Idle helpers overflow')
    hot = {name for name, addr in symbols.items() if begin <= addr < end}
    order = (elf.parent / 'hot.ld').read_text()
    named = set(re.findall(r'^  \*\(\.text\.([\w.$]+)\)$', order, re.M))
    objects = [o for o in link if o.endswith('.o')]
    table = sp.check_output(['arm-none-eabi-objdump', '-t', *objects], text=True)
    thunks = set(re.findall(r' F \.text\.\S*jit_tk_\S*\s+\w+ (\S+)', table))
    cold = set(re.findall(r' F \.text\.unlikely\S*\s+\w+ (\S+)', table))
    require(len(named) > 50 and len(thunks) >= 50, 'Missing hot sections')
    missing = (named | thunks) - hot
    require(not missing, f'Outside hot pages: {missing}')
    clone = re.compile(r'(?:\.(?:isra|part|constprop)\.\d+)+$')
    roots = {clone.sub('', name) for name in named}
    for name in symbols.keys() - hot:
        require(clone.sub('', name) not in roots, f'Hot clone outside stretch: {name}')
    for name in hot:
        require(name not in cold and not re.search(r'\.cold(?:\.\d+)?$', name), f'Cold: {name}')
    replay = symbols['_ZN5Gpu3D6replayEii']
    ref = symbols['_ZN5Gpu3D11replayDlRefEjiPKhS1_PKj']
    mask = symbols['r3df_mask_w4_arm']
    require(end < symbols['_ZN5Gpu3D10skimStreamEPKhRPKjjj']
            < symbols['r3df_scan_shapes.constprop.0'] < symbols['_ZN5Gpu3D10finishListEv']
            < replay < ref < mask, 'Warm section order')
    require(replay % 4096 == 0 and symbols['r3df_p2b_gour_arm'] == replay + 4096
            and ref % 1024 == 0 and mask % 4096 == 0 and mask - ref <= 0x3000,
            'Replay group overflow or alignment')
    require(symbols['nds_cold_begin'] % 4096 == (0x26c if tns else 0x664)
            and symbols['nds_cold_end'] - symbols['nds_cold_begin'] == 0xf000,
            'Cold tail moved')
    require(symbols['nds_small_begin'] % 4096 == 0x9dc
            and symbols['nds_cold_begin'] < symbols['nds_small_begin'] <= symbols['r3df_small_poly']
            < symbols['nds_small_end'] <= symbols['nds_cold_end'], 'Small polygon section moved')
    print(f'Hot stretch {end-begin:#x}, display-list group {mask-ref:#x}')


def calculator(out, commands, dumpdir=None):
    # Let the SDK build *all* objects, apply its link wrappers and package the TNS.
    # GCC keys local functions on the dump path. Share only the counter directory.
    dumpdir = dumpdir or out
    tns = out / 'tns'
    order = tns / 'hot.ld'
    order.write_text(ordering(False, out / 'gen/hot_sections_tns.ld', paired=True))
    if dumpdir != out:
        (out / 'dumpdir').write_text(f'{dumpdir}\n')
    extra = profile_path_flags(out, dumpdir) or ['-dumpdir', f'{out}/']
    mk = out / 'paired.mk'
    rules = ['ARM_CXXFLAGS := $(filter-out -w,$(ARM_CXXFLAGS)) -Wno-invalid-offsetof']
    for name, cmd in commands.items():
        src = Path(cmd[cmd.index('-c') + 1])
        obj = tns / 'obj-block' / src.with_suffix('.o')
        variable = 'ARM_CXXFLAGS' if src.suffix == '.cpp' else 'TNS_CFLAGS'
        rules.append(f"{obj}: private {variable} += {' '.join(extra + use_flags(name))}")
    mk.write_text('\n'.join(rules) + '\n')
    package = tns / '_NDSpire.tns'
    log = out / 'tns.log'
    with log.open('w') as stream:
        sp.check_call(['make', '-j4', 'CCACHE=', 'PGO=0', '-f', 'Makefile', '-f', mk, f'BUILD={out}',
                       f'HOT_LD_TNS={order}', f'TNS_OUT={package}', 'tns'], stdout=stream)
    verify_calculator(out, dumpdir)


def verify_calculator(out, dumpdir=None):
    if dumpdir is None:
        marker = out / 'dumpdir'
        if marker.is_file():
            with marker.open() as stream:
                dumpdir = Path(stream.read().strip())
        else:
            dumpdir = out
    extra = profile_path_flags(out, dumpdir)
    tns = out / 'tns'
    log = (out / 'tns.log').read_text()
    seen = {}
    for line in log.splitlines():
        if '-fprofile-use' not in line:
            continue
        cmd = shlex.split(line)
        obj = Path(cmd[-1])
        name = obj.stem
        require(cmd[0] in ('nspire-gcc', 'nspire-g++') and '-w' not in cmd and name not in seen
                and '-c' in cmd and cmd[-2] == '-o'
                and '-dumpdir' in cmd and cmd[cmd.index('-dumpdir') + 1] == f'{dumpdir}/'
                and set(extra + use_flags(name)) <= set(cmd), f'Unexpected profile recipe: {name}')
        seen[name] = str(obj)
    require(seen.keys() == PAIRED, 'Incomplete calculator profile coverage')
    linkmap = tns / 'nds4nspire.map'
    objects = [obj for obj in re.findall(r'^LOAD (\S+\.o)$', linkmap.read_text(), re.M)
               if Path(obj).name not in ('crt0.o', 'crti.o', 'crtn.o')]
    root = (tns / 'obj-block').resolve()
    require(all(Path(obj).resolve().is_relative_to(root) for obj in objects)
            and set(seen.values()) <= set(objects), 'Foreign calculator object or missing module')
    elf = tns / 'nds4nspire.elf'
    header = sp.check_output(['arm-none-eabi-readelf', '-h', elf], text=True)
    require(re.search(r'Entry point address:\s*0x0$', header, re.M), 'Bad calculator entry')
    check(elf, objects, tns=True)
    require((tns / '_NDSpire.tns').stat().st_size > 0, 'Empty calculator package')
    sp.check_call([sys.executable, 'tools/cpu/core_stack_audit.py', elf, linkmap])


def kept_profile(dest=Path('pgo')):
    """The dump folder of the profile in pgo/: a partial retrain keeps GCC's local-function key on it while
    staging all builds and training counters in a temporary folder until everything passes."""
    return Path(re.search(r'^PGO_DUMPDIR := (\S+?)/?$', (dest / 'profile.mk').read_text(), re.M).group(1))


def read_gcda(data):
    """A .gcda file of GCC 12 or later (gcov-io.h): its first 16 bytes, its summary record and its functions, each as
    {(ident, control flow checksum): (function record, counter records)}, in the file's order"""
    require(len(data) >= 20, 'Truncated .gcda file')
    magic, = struct.unpack_from('<I', data)
    require(magic == 0x67636461, 'Not a .gcda file')
    pos, summary, functions, counters = 16, b'', {}, None
    while struct.unpack_from('<I', data, pos)[0]:
        tag, length = struct.unpack_from('<Ii', data, pos)   # (bytes; below 0: that many bytes of zeros, left out)
        record = data[pos:pos + 8 + max(length, 0)]
        pos += len(record)
        if tag == 0xa1000000:
            summary = record
        elif tag == 0x01000000:
            require(length == 12, 'A function record without its checksums')
            ident, _, cfg = struct.unpack_from('<3I', record, 8)
            counters = []
            functions[ident, cfg] = record, counters
        else:
            require(counters is not None, f'Unexpected record {tag:#x} before first function record')
            counters.append(record)
    return data[:16], summary, functions


def merge_counters(old, new):
    """new with old's counters where a function's control flow is the same, and old's summary (what counts as hot).
    The function records are new's: they hold the line, which the compile checks. -> (data, the functions that changed)"""
    head, new_summary, functions = read_gcda(new)
    old_head, summary, known = read_gcda(old)
    require(old_head[4:8] == head[4:8], 'Cannot merge .gcda files from different gcov versions')
    require(len(summary) >= 16 and len(new_summary) >= 16, 'Missing .gcda object summary record')
    old_runs, = struct.unpack_from('<I', summary, 8)
    new_runs, = struct.unpack_from('<I', new_summary, 8)
    require(old_runs == new_runs, f'Cannot merge .gcda files with different run counts ({old_runs} vs {new_runs})')
    out, changed = [head, summary], 0
    for key, (record, counters) in functions.items():
        if key in known:
            old_counters = known[key][1]
            require([r[:4] for r in old_counters] == [r[:4] for r in counters],
                    f'Counter tag-set mismatch for function ident={key[0]:#x} cfg={key[1]:#x}')
            out += [record, *old_counters]
        else:
            changed += 1
            out += [record, *counters]
    return b''.join(out) + bytes(4), changed


def check_changed_compat(only, dest=Path('pgo')):
    """Fail before training if any kept .gcda has another run count than its module's training will give it
    (merge_counters refuses to splice them)."""
    bad = []
    for name in sorted(only):
        path = dest / f'{name}.gcda'
        require(path.is_file(), f'Missing kept profile {path} for --changed; run plain --export {name}')
        _, summary, _ = read_gcda(path.read_bytes())
        require(len(summary) >= 16, f'Missing .gcda object summary record in {path}')
        old_runs, = struct.unpack_from('<I', summary, 8)
        if old_runs != len(scenes_of(name)):
            bad.append(f'{name} ({old_runs}, not {len(scenes_of(name))})')
    require(not bad,
            f'--changed cannot merge kept profiles with other run counts than the training\'s: {", ".join(bad)}; '
            f'run plain --export {" ".join(sorted(only))}')


def keep_counters(out, only, dest=Path('pgo'), changed=False):
    """After the training: the modules that are not retrained get the counters of pgo/ back; with changed, so do the
    functions of the others that pgo/ knows."""
    for name in sorted(PAIRED - only):
        shutil.copyfile(dest / f'{name}.gcda', out / f'{name}.gcda')
    for name in sorted(only) if changed else ():
        path = out / f'{name}.gcda'
        data, count = merge_counters((dest / path.name).read_bytes(), path.read_bytes())
        path.write_bytes(data)
        print(f'{name}: new counters for {count} functions')


def publish_counters(out, dest):
    """Atomically install validated counters into the live dump folder once every check passes."""
    dest.mkdir(exist_ok=True)
    for name in sorted(PAIRED):
        tmp = dest / f'.{name}.gcda.tmp'
        try:
            shutil.copyfile(out / f'{name}.gcda', tmp)
            tmp.replace(dest / f'{name}.gcda')
        except BaseException:
            tmp.unlink(missing_ok=True)
            raise


def export_profile(out, commands, dest=Path('pgo'), dumpdir=None):
    """The calculator half of a paired run as sources: its counters, link order and per-object flags. mk/pgo.mk
    copies the counters back to the same dump folder, so the default make tns compiles exactly as calculator()."""
    dumpdir = dumpdir or out
    dest.mkdir(exist_ok=True)
    for name in sorted(PAIRED):
        shutil.copyfile(out / f'{name}.gcda', dest / f'{name}.gcda')
    shutil.copyfile(out / 'tns/hot.ld', dest / 'hot_tns.ld')
    rules = ['# Generated by tools/calib/pgo.py --export from a paired run (FINDINGS). Used by mk/pgo.mk.',
             f'PGO_DUMPDIR := {dumpdir}/', 'PGO_OBJS :=']
    for name, cmd in sorted(commands.items()):
        src = Path(cmd[cmd.index('-c') + 1])
        obj = f'$(PGO_TNS_OBJ)/{src.with_suffix(".o")}'
        variable = 'ARM_CXXFLAGS' if src.suffix == '.cpp' else 'TNS_CFLAGS'
        rules.append(f'PGO_OBJS += {obj}')
        if variable == 'ARM_CXXFLAGS':
            # (recursive: the view cache's defines join ARM_CFLAGS after this file is read)
            rules.append(f'{obj}: private ARM_CXXFLAGS = $(ARM_CXXFLAGS_BASE) -Wno-invalid-offsetof '
                         f'-dumpdir $(PGO_DUMPDIR) {" ".join(use_flags(name))}')
        else:
            rules.append(f'{obj}: private TNS_CFLAGS += -dumpdir $(PGO_DUMPDIR) {" ".join(use_flags(name))}')
        rules.append(f'{obj}: $(PGO_DUMPDIR){name}.gcda')
    (dest / 'profile.mk').write_text('\n'.join(rules) + '\n')
    print('Exported', len(commands), 'profiles to', dest)


def main():
    if not os.getenv('CAPMEM_IN'):
        os.execv('tools/capmem.sh', ['tools/capmem.sh', sys.executable, *sys.argv])
    export = sys.argv[1:2] == ['--export']
    changed = export and sys.argv[2:3] == ['--changed']
    only = set(sys.argv[3 if changed else 2:]) if export else set()
    require(only or not changed, '--changed needs the modules')
    paired = export or sys.argv[1:] == ['--paired']
    if sys.argv[1:] and not paired:
        sys.exit(__doc__)
    require(only <= PAIRED, f'Not a profiled module: {" ".join(sorted(only - PAIRED))}')
    scenes = scenes_for(only)
    if changed:
        check_changed_compat(only)
    Path('build/tmp').mkdir(parents=True, exist_ok=True)
    os.environ['TMPDIR'] = str(Path('build/tmp').resolve())
    for _, game, key, *_ in scenes:
        for path in (scene_rom(game, key), *([f'build/ckpt/on-{key}.state'] if key else [])):
            require(Path(path).is_file(), f'Missing local fixture {path}')
    feed = BUILD / ('paired' if paired else 'feed')
    require(not feed.exists() or feed.is_symlink(), f'{feed} already exists as a directory or file')
    # Relative, so the dump path GCC keys local functions on is one any checkout can reproduce (export)
    dumpdir = None
    if only:
        dumpdir = kept_profile()
        require(dumpdir.parent == BUILD and dumpdir.name.startswith('pgo-') and not dumpdir.is_symlink(),
                f'Not a dump folder: {dumpdir}')
    out = Path(tempfile.mkdtemp(prefix='pgo-', dir='build')).relative_to(Path.cwd())
    if dumpdir is None:
        dumpdir = out
    elif out == dumpdir:
        out.rmdir()
        sys.exit(f'Temporary folder collided with {dumpdir}')
    print('Working in', out, flush=True)
    base = out if paired else BUILD
    sp.check_call(['make', '-s', '-j4', 'PGO=0', f'BUILD={base}', 'calib-model'])
    commands, link = recipes(out, paired)
    train(out, build(out, commands, link, True, base, dumpdir), commands, scenes)
    if only:
        keep_counters(out, only, changed=changed)
    elf = build(out, commands, link, False, base, dumpdir)
    check(elf, link)
    if paired:
        calculator(out, commands, dumpdir)
    if export:
        export_profile(out, commands, dumpdir=dumpdir)
        if only:
            publish_counters(out, dumpdir)
    shutil.copy(base / 'calib-model/headless', out / 'headless')
    (out / 'feed').symlink_to(out.name)
    (out / 'feed').replace(feed)
    print('Ready', feed / elf.name)
    if paired:
        print('Private calculator package', feed / 'tns/_NDSpire.tns')


if __name__ == '__main__':
    main()
