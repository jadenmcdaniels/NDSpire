#!/usr/bin/env python3
"""Private profile-guided builds. From the root after sourcing the toolchain env:
    tools/calib/pgo.py           # calibration only, build/feed
    tools/calib/pgo.py --paired  # calibration + calculator, build/paired
    tools/calib/pgo.py --export  # --paired, then the calculator profile into pgo/ (mk/pgo.mk: make tns uses it)
Requires the existing build/ndz-usb/{platinum,nsmb,mkds}.ndz and
build/ckpt/on-{p,n,m}.state fixtures. Each run trains afresh under build/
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
import subprocess as sp
import sys
import tempfile

BUILD = Path('build')
MODULES = set("""
    interp analyze thumb2arm jit jit_emit g2d g2d_bg g2d_fast g2d_obj
    r3df_raster r3df_span r3df_tex timers core gpu gpu_2d gpu_2d_g2d
    gpu_3d gpu_3d_renderer div_sqrt spu dma memory snd_drv snd_hle
""".split())
# Different control flow for cache maintenance, self-tests and emission diagnostics
# in the JIT, and an extra C walker in the calibration rasterizer.
PAIRED = MODULES - {'jit', 'jit_emit', 'r3df_raster'}
LIMIT = 'gpu gpu_3d spu jit dma core snd_drv snd_hle'.split()
USE = """-fprofile-use -fprofile-partial-training -fno-reorder-functions
    -fno-unroll-loops -fno-peel-loops -fno-ipa-cp-clone -fno-reorder-blocks-and-partition
    -Werror=missing-profile -Werror=coverage-mismatch""".split()
SMALL = """-fno-tracer --param=inline-unit-growth=8 --param=large-unit-insns=0
    --param=inline-min-speedup=65 -fno-inline-functions-called-once""".split()
SCENES = [('platinum', 'p', 19060), ('nsmb', 'n', 3400), ('mkds', 'm', 2160)]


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
        # GCC merges sendInterrupt and changes the hot set. Keep the stretch within 16 pages.
        for name in ('_ZN3Spu11decodeAheadEj', 'jit_step_post', '_ZNK3Spu13captureLockedEii'):
            edit(f'  *(.text.{name})\n', '')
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
            edit(anchor, anchor + line)
        if paired:
            # The unprofiled rasterizer overfills the display-list group by 84 bytes.
            # Keep the two mask kernels together on the following aligned page.
            line = '    *(.text.r3df_k_mask_pw_c)\n'
            anchor = '    *(.text.r3df_mask_w4_arm)\n'
            edit(line, '')
            edit(anchor, anchor + line)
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
            commands[obj.stem] = cmd
    require(link and link[-2] == '-o' and commands.keys() == modules
            and all(link.count(o) == 1 for o in objects), 'Unexpected calib-model recipes')
    return commands, [objects.get(x, x) for x in link]


def use_flags(name):
    return USE + (SMALL if name in LIMIT else [])


def build(out, commands, link, training, base=BUILD):
    def compile_one(name):
        flags = ['-fprofile-generate'] if training else use_flags(name)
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


def train(out, elf, modules=MODULES):
    qemu = Path.home() / 'nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm'
    # Serial runs accumulate in the same counters. No concurrent writers or profile filtering.
    for game, key, start in SCENES:
        args = out / f'{game}.args'
        args.write_text('\n'.join(f"""measure={start} args=tools/speed/games/{game}.keys
            r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 spusilent=0 audio=1
            out565=1 sram=2 rom=stream cache=2304 sndhle=3
            loadstate=build/ckpt/on-{key}.state quiet=1""".split()) + '\n')
        print('Training', game, flush=True)
        log = out / f'{game}.log'
        with log.open('w') as stream:
            sp.check_call(['tools/speed/qemu_guest.sh', qemu, '-cpu', 'arm926', '--',
                           elf, f'build/ndz-usb/{game}.ndz', str(start + 300), f'args={args}'],
                          stdout=stream, stderr=sp.STDOUT)
        data = log.read_text()
        require(f'done frames={start + 300} ' in data and 'profiling error' not in data,
                f'Incomplete profile, see {log}')

    profiles = [out / f'{name}.gcda' for name in sorted(modules)]
    dump = sp.check_output(['arm-none-eabi-gcov-dump', *profiles], text=True)
    runs = re.findall(r'OBJECT_SUMMARY runs=(\d+)', dump)
    require(runs == [str(len(SCENES))] * len(profiles), 'Incomplete gcov training runs')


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
    require(symbols['_ZN3Gpu14rangeIdleLinesEjjRjPKjj']
            < symbols['_ZZN3Gpu14rangeIdleLinesEjjRjPKjjENKUljE_clEj']
            < symbols['_ZNK13Gpu3DRenderer11canFastNoopEi'] < begin, 'Idle helpers overflow')
    hot = {name for name, addr in symbols.items() if begin <= addr < end}
    order = (elf.parent / 'hot.ld').read_text()
    named = set(re.findall(r'^  \*\(\.text\.([\w.$]+)\)$', order, re.M))
    named.remove('jit_io_hot')
    objects = [o for o in link if o.endswith('.o')]
    table = sp.check_output(['arm-none-eabi-objdump', '-t', *objects], text=True)
    thunks = set(re.findall(r' F \.text\.jit_io_hot\s+\w+ (\S+)', table))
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
    require(symbols['nds_small_begin'] % 4096 == (0x020 if tns else 0x9dc)
            and symbols['nds_cold_begin'] < symbols['nds_small_begin'] <= symbols['r3df_small_poly']
            < symbols['nds_small_end'] <= symbols['nds_cold_end'], 'Small polygon section moved')
    print(f'Hot stretch {end-begin:#x}, display-list group {mask-ref:#x}')


def calculator(out, commands):
    # Let the SDK build *all* objects, apply its link wrappers and package the TNS.
    # GCC keys local functions on the dump path. Share only the counter directory.
    tns = out / 'tns'
    order = tns / 'hot.ld'
    order.write_text(ordering(False, out / 'gen/hot_sections_tns.ld', paired=True))
    mk = out / 'paired.mk'
    rules = ['ARM_CXXFLAGS := $(filter-out -w,$(ARM_CXXFLAGS)) -Wno-invalid-offsetof']
    for name, cmd in commands.items():
        src = Path(cmd[cmd.index('-c') + 1])
        obj = tns / 'obj-block' / src.with_suffix('.o')
        variable = 'ARM_CXXFLAGS' if src.suffix == '.cpp' else 'TNS_CFLAGS'
        rules.append(f"{obj}: private {variable} += -dumpdir {out}/ {' '.join(use_flags(name))}")
    mk.write_text('\n'.join(rules) + '\n')
    package = tns / '_NDSpire.tns'
    log = out / 'tns.log'
    with log.open('w') as stream:
        sp.check_call(['make', '-j4', 'CCACHE=', 'PGO=0', '-f', 'Makefile', '-f', mk, f'BUILD={out}',
                       f'HOT_LD_TNS={order}', f'TNS_OUT={package}', 'tns'], stdout=stream)
    verify_calculator(out)


def verify_calculator(out):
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
                and '-dumpdir' in cmd and cmd[cmd.index('-dumpdir') + 1] == f'{out}/'
                and set(use_flags(name)) <= set(cmd), f'Unexpected profile recipe: {name}')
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


def export_profile(out, commands, dest=Path('pgo')):
    """The calculator half of a paired run as sources: its counters, link order and per-object flags. mk/pgo.mk
    copies the counters back to the same dump folder, so the default make tns compiles exactly as calculator()."""
    dest.mkdir(exist_ok=True)
    for name in sorted(PAIRED):
        shutil.copyfile(out / f'{name}.gcda', dest / f'{name}.gcda')
    shutil.copyfile(out / 'tns/hot.ld', dest / 'hot_tns.ld')
    rules = ['# Generated by tools/calib/pgo.py --export from a paired run (FINDINGS). Used by mk/pgo.mk.',
             f'PGO_DUMPDIR := {out}/', 'PGO_OBJS :=']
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
    export = sys.argv[1:] == ['--export']
    paired = export or sys.argv[1:] == ['--paired']
    if sys.argv[1:] and not paired:
        sys.exit(__doc__)
    Path('build/tmp').mkdir(parents=True, exist_ok=True)
    os.environ['TMPDIR'] = str(Path('build/tmp').resolve())
    for game, key, _ in SCENES:
        for path in (f'build/ndz-usb/{game}.ndz', f'build/ckpt/on-{key}.state'):
            require(Path(path).is_file(), f'Missing local fixture {path}')
    feed = BUILD / ('paired' if paired else 'feed')
    require(not feed.exists() or feed.is_symlink(), f'{feed} already exists as a directory or file')
    # Relative, so the dump path GCC keys local functions on is one any checkout can reproduce (export)
    out = Path(tempfile.mkdtemp(prefix='pgo-', dir='build')).relative_to(Path.cwd())
    print('Working in', out, flush=True)
    base = out if paired else BUILD
    sp.check_call(['make', '-s', '-j4', 'PGO=0', f'BUILD={base}', 'calib-model'])
    commands, link = recipes(out, paired)
    train(out, build(out, commands, link, True, base), commands)
    elf = build(out, commands, link, False, base)
    check(elf, link)
    if paired:
        calculator(out, commands)
    if export:
        export_profile(out, commands)
    shutil.copy(base / 'calib-model/headless', out / 'headless')
    (out / 'feed').symlink_to(out.name)
    (out / 'feed').replace(feed)
    print('Ready', feed / elf.name)
    if paired:
        print('Private calculator package', feed / 'tns/_NDSpire.tns')


if __name__ == '__main__':
    main()
