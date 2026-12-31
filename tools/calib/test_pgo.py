"""Exercise the private PGO link gates on a local build and simulated linker drift."""
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import pgo


class Layout(unittest.TestCase):
    def test_link(self):
        out = Path('build/feed')
        elf = out / 'nds4nspire.elf'
        commands, link = pgo.recipes(out)
        self.assertEqual(commands.keys(), pgo.MODULES)
        pgo.check(elf, link)
        self.assertEqual((out / 'hot.ld').read_text(), pgo.ordering(False))
        self.assertEqual((out / 'train.ld').read_text(), pgo.ordering(True))
        nm = subprocess.check_output(['arm-none-eabi-nm', elf], text=True)
        table = subprocess.check_output(['arm-none-eabi-objdump', '-t',
                                         *(arg for arg in link if arg.endswith('.o'))], text=True)
        mask = int(re.search(r'^(\w+) \w r3df_mask_w4_arm$', nm, re.M)[1], 16)
        for name, address, error in [
            ('nds_hot_end', '00019004', 'Bad hot stretch'),
            # Still aligned and legal in the default link, too large for this layout.
            ('_ZN5Gpu3D11replayDlRefEjiPKhS1_PKj', f'{mask - 0x3400:08x}', 'Replay group'),
            ('jit_step', '00100000', 'Outside hot pages'),
            ('nds_cold_end', '00100000', 'Cold tail'),
        ]:
            with self.subTest(symbol=name):
                changed = re.sub(rf'^\w+(?= \w {name}$)', address, nm, flags=re.M)
                with patch.object(subprocess, 'check_output', side_effect=[changed, table]):
                    with self.assertRaisesRegex(SystemExit, error):
                        pgo.check(elf, link)


class Paired(unittest.TestCase):
    def test_pair(self):
        out = Path('build') / os.readlink('build/paired')
        commands, link = pgo.recipes(out, paired=True)
        self.assertEqual(commands.keys(), pgo.PAIRED)
        self.assertEqual({f.stem for f in out.glob('*.gcda')}, commands.keys())
        pgo.check(out / 'nds4nspire.elf', link)
        pgo.verify_calculator(out)
        for platform, root in [('arm', out), ('tns', out / 'tns')]:
            order = out / f'gen/hot_sections_{platform}.ld'
            self.assertEqual((root / 'hot.ld').read_text(), pgo.ordering(False, order, paired=True))
        # Compare instructions and relocations before the two platform links.
        def code(path):
            return subprocess.check_output(['arm-none-eabi-objdump', '-dr', path]).splitlines()[3:]

        for name, cmd in commands.items():
            source = Path(cmd[cmd.index('-c') + 1])
            obj = out / 'tns/obj-block' / source.with_suffix('.o')
            with self.subTest(module=name):
                self.assertTrue(code(obj) == code(out / f'{name}.o'), f'Different ARM code: {name}')

    def test_tns_link(self):
        # Run the unchanged calculator suite against private paths and the paired hot list.
        tns = Path('build/paired/tns').resolve()
        root = Path(tempfile.mkdtemp(dir='build/tmp'))
        (root / 'build/tests').mkdir(parents=True)
        (root / 'build/tns').symlink_to(tns)
        (root / 'src/core/sram').mkdir(parents=True)
        (root / 'src/core/sram/hot_sections.ld').symlink_to(tns / 'hot.ld')
        subprocess.check_call(['gcc', '-Itests/harness', '-DSUITE_NAME="tns_link"',
                               'tests/harness/main.c', 'tests/suites/tns_link/tns_link.c',
                               '-o', root / 'tns_link'])
        subprocess.check_call(['./tns_link'], cwd=root)

    def test_drift(self):
        out = Path('build') / os.readlink('build/paired')
        log = (out / 'tns.log').read_text()
        for flag in ('-Werror=coverage-mismatch', '-Werror=missing-profile', '-fprofile-use'):
            with self.subTest(flag=flag):
                with patch.object(Path, 'read_text', return_value=log.replace(flag, '', 1)):
                    with self.assertRaisesRegex(SystemExit, 'profile'):
                        pgo.verify_calculator(out)
        with patch.object(Path, 'read_text', side_effect=[log, 'LOAD build/arm-qemu/bad.o\n']):
            with self.assertRaisesRegex(SystemExit, 'Foreign calculator object'):
                pgo.verify_calculator(out)
        tns = out / 'tns/nds4nspire.elf'
        nm = subprocess.check_output(['arm-none-eabi-nm', tns], text=True)
        for changed, error in [
            (nm + '00000000 T __gcov_init\n', 'Instrumentation'),
            (nm.replace('00001000 T nds_hot_begin', '00009000 T nds_hot_begin'), 'Bad hot stretch'),
        ]:
            with patch.object(subprocess, 'check_output', return_value=changed):
                with self.assertRaisesRegex(SystemExit, error):
                    pgo.check(tns, [], tns=True)


class Export(unittest.TestCase):
    """The committed pgo/profile.mk is what export_profile writes, and mk/pgo.mk can take its flags off again (the
    compile without the profile, tools/pgo_cc.sh). Needs no toolchain or fixtures."""
    def committed(self):
        text = Path('pgo/profile.mk').read_text()
        out = Path(re.search(r'^PGO_DUMPDIR := (\S+)/$', text, re.M)[1])
        commands = {}
        for obj, variable, name in re.findall(r'^PGO_OBJS \+= \$\(PGO_TNS_OBJ\)/(\S+)\.o\n'
                                              r'\S+: private (\w+) .*\n\S+: \$\(PGO_DUMPDIR\)(\w+)\.gcda$', text, re.M):
            src = obj + ('.cpp' if variable == 'ARM_CXXFLAGS' else '.c')
            commands[name] = ['nspire-gcc', '-c', src, '-o', f'{name}.o']
        return text, out, commands

    def test_profile_mk(self):
        text, out, commands = self.committed()
        self.assertEqual(commands.keys(), pgo.PAIRED)
        with tempfile.TemporaryDirectory() as dest, patch.object(pgo.shutil, 'copyfile'):
            pgo.export_profile(out, commands, Path(dest))
            self.assertEqual((Path(dest) / 'profile.mk').read_text(), text)
            pgo.export_profile(Path('build/pgo-staged'), commands, Path(dest), dumpdir=out)
            self.assertEqual((Path(dest) / 'profile.mk').read_text(), text)

    def test_fallback_flags(self):
        mk = Path('mk/pgo.mk').read_text().replace('\\\n', ' ')
        strip = set(re.search(r'^export PGO_USE_FLAGS := (.*)$', mk, re.M)[1].split())
        self.assertEqual(strip, set(pgo.USE + pgo.SMALL))
        text = self.committed()[0]
        for flags in re.findall(r'^\S+: private \w+ \+?= (.*)$', text, re.M):
            rest = [f for f in flags.split() if f not in strip]
            self.assertIn(rest, (['-dumpdir', '$(PGO_DUMPDIR)'],
                                 ['$(ARM_CXXFLAGS_BASE)', '-Wno-invalid-offsetof', '-dumpdir', '$(PGO_DUMPDIR)']))


class Partial(unittest.TestCase):
    """Partial retrains (--export MODULE...) stage in a temporary folder and only touch the live dump folder
    once training, layout checks and calculator verification all pass. Needs no toolchain or fixtures."""
    def _setup_workspace(self, root):
        build_dir = root / 'build'
        pgo_dir = root / 'pgo'
        kept = build_dir / 'pgo-live0000'
        (build_dir / 'tmp').mkdir(parents=True)
        pgo_dir.mkdir()
        kept.mkdir()
        (build_dir / 'paired').symlink_to(kept.name)
        for name in sorted(pgo.PAIRED):
            data = f'old-{name}'.encode()
            (pgo_dir / f'{name}.gcda').write_bytes(data)
            (kept / f'{name}.gcda').write_bytes(data)
            os.utime(kept / f'{name}.gcda', (1_700_000_000, 1_700_000_000))
        (pgo_dir / 'hot_tns.ld').write_text('old-hot-ld\n')
        (pgo_dir / 'profile.mk').write_text(f'PGO_DUMPDIR := build/{kept.name}/\n')
        return build_dir, pgo_dir, Path('build') / kept.name

    def _run_partial(self, root, fail_in=None):
        build_dir, pgo_dir, kept_rel = self._setup_workspace(root)
        commands = {name: ['arm-none-eabi-gcc', '-c', f'src/{name}.c', '-o', f'{name}.o']
                    for name in sorted(pgo.PAIRED)}
        seen = {}
        old_cwd = Path.cwd()
        os.chdir(root)
        try:
            def fake_check_call(cmd, **_kw):
                seen.setdefault('calls', []).append(cmd)

            def fake_recipes(out, paired=False):
                seen['out'] = out
                return commands, ['arm-none-eabi-gcc', '-o', str(out / 'nds4nspire.elf')]

            def fake_build(out, cmds, link, training, base=pgo.BUILD, dumpdir=None):
                seen.setdefault('build', []).append((out, training, dumpdir))
                return out / ('train.elf' if training else 'nds4nspire.elf')

            def fake_train(out, elf, mods=pgo.MODULES, scenes=pgo.SCENES):
                seen['train_out'] = out
                seen['scenes'] = scenes
                for name in sorted(mods):
                    (out / f'{name}.gcda').write_bytes(f'new-{name}'.encode())
                if fail_in == 'train':
                    raise KeyboardInterrupt

            def fake_check(elf, link, tns=False):
                if fail_in == 'check':
                    sys.exit('Bad hot stretch')

            def fake_calc(out, cmds, dumpdir=None):
                seen['calc'] = (out, dumpdir)
                (out / 'tns').mkdir(exist_ok=True)
                (out / 'tns/hot.ld').write_text('new-hot-ld\n')
                (out / 'calib-model').mkdir(exist_ok=True)
                (out / 'calib-model/headless').write_bytes(b'hl')
                if fail_in == 'calc':
                    sys.exit('Replay group overflow')

            with (patch.object(sys, 'argv', ['pgo.py', '--export', 'r3df_span']),
                  patch.dict(os.environ, {'CAPMEM_IN': '1'}),
                  patch.object(pgo, 'scene_rom', return_value='pgo/profile.mk'),
                  patch.object(Path, 'is_file', return_value=True),
                  patch.object(pgo.sp, 'check_call', side_effect=fake_check_call),
                  patch.object(pgo, 'recipes', side_effect=fake_recipes),
                  patch.object(pgo, 'build', side_effect=fake_build),
                  patch.object(pgo, 'train', side_effect=fake_train),
                  patch.object(pgo, 'check', side_effect=fake_check),
                  patch.object(pgo, 'calculator', side_effect=fake_calc)):
                pgo.main()
        finally:
            os.chdir(old_cwd)
        return seen, kept_rel

    def test_failed_partial_preserves_live_dumpdir(self):
        for stage, exc in [('train', KeyboardInterrupt), ('check', SystemExit), ('calc', SystemExit)]:
            with self.subTest(stage=stage), tempfile.TemporaryDirectory() as td:
                root = Path(td)
                with self.assertRaises(exc):
                    self._run_partial(root, fail_in=stage)
                kept = root / 'build/pgo-live0000'
                for name in pgo.PAIRED:
                    gcda = kept / f'{name}.gcda'
                    self.assertEqual(gcda.read_bytes(), f'old-{name}'.encode())
                    self.assertEqual(int(gcda.stat().st_mtime), 1_700_000_000)
                    self.assertEqual((root / 'pgo' / f'{name}.gcda').read_bytes(), f'old-{name}'.encode())
                self.assertEqual(os.readlink(root / 'build/paired'), 'pgo-live0000')
                self.assertEqual((root / 'pgo/hot_tns.ld').read_text(), 'old-hot-ld\n')

    def test_successful_partial_stages_and_publishes(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            seen, kept_rel = self._run_partial(root, fail_in=None)
            out = seen['out']
            self.assertNotEqual(out, kept_rel)
            self.assertEqual(seen['train_out'], out)
            self.assertEqual(seen['build'], [(out, True, kept_rel), (out, False, kept_rel)])
            self.assertEqual(seen['calc'], (out, kept_rel))
            kept = root / kept_rel
            self.assertEqual((root / 'pgo/r3df_span.gcda').read_bytes(), b'new-r3df_span')
            self.assertEqual((kept / 'r3df_span.gcda').read_bytes(), b'new-r3df_span')
            self.assertEqual((root / 'pgo/gpu_3d.gcda').read_bytes(), b'old-gpu_3d')
            self.assertEqual((kept / 'gpu_3d.gcda').read_bytes(), b'old-gpu_3d')
            self.assertIn(f'PGO_DUMPDIR := {kept_rel}/\n', (root / 'pgo/profile.mk').read_text())
            self.assertEqual(os.readlink(root / 'build/paired'), out.name)

    @staticmethod
    def _gcda(stamp, sum_max, functions, version=0x42342a42, runs=5, counter_tag=0x01a10000):
        """functions: (ident, line, control flow, [arc counters])"""
        out = [struct.pack('<4I', 0x67636461, version, stamp, 0), struct.pack('<IiII', 0xa1000000, 8, runs, sum_max)]
        for ident, line, cfg, arcs in functions:
            out.append(struct.pack('<Ii3I', 0x01000000, 12, ident, line, cfg))
            out.append(struct.pack(f'<Ii{len(arcs)}q', counter_tag, 8 * len(arcs), *arcs) if any(arcs) else
                       struct.pack('<Ii', counter_tag, -8 * len(arcs)))
        return b''.join(out) + bytes(4)

    def test_changed_functions_only(self):
        """--changed: old counters where the control flow is the same, whatever the line; the rest and the lines are new"""
        old = self._gcda(1, 900, [(10, 5, 77, [1, 2, 3]), (11, 6, 78, [0, 0]), (12, 7, 79, [4, 5]), (13, 8, 80, [6])])
        new = self._gcda(2, 800, [(10, 4, 77, [10, 20, 30]), (11, 6, 78, [7, 7]), (12, 7, 99, [40]), (14, 9, 81, [50])])
        want = self._gcda(2, 900, [(10, 4, 77, [1, 2, 3]), (11, 6, 78, [0, 0]), (12, 7, 99, [40]), (14, 9, 81, [50])])
        self.assertEqual(pgo.merge_counters(old, new), (want, 2))
        self.assertEqual(pgo.merge_counters(new, new), (new, 0))
        # Reject gcov version mismatch, run-count mismatch, counter tag-set mismatch, and counter-before-function records
        with self.assertRaisesRegex(SystemExit, 'different gcov versions'):
            pgo.merge_counters(self._gcda(1, 900, [(10, 5, 77, [1])], version=0x42332a42), new)
        with self.assertRaisesRegex(SystemExit, 'different run counts'):
            pgo.merge_counters(self._gcda(1, 900, [(10, 5, 77, [1])], runs=4), new)
        with self.assertRaisesRegex(SystemExit, 'Counter tag-set mismatch'):
            pgo.merge_counters(self._gcda(1, 900, [(10, 5, 77, [1, 2, 3])], counter_tag=0x01a30000), new)
        bad_order = struct.pack('<4I', 0x67636461, 0x42342a42, 1, 0) + struct.pack('<Ii', 0x01a10000, -8) + bytes(4)
        with self.assertRaisesRegex(SystemExit, 'before first function'):
            pgo.read_gcda(bad_order)
        for name in ('spu', 'memory'):   # (the committed ones are read whole)
            data = (Path('pgo') / f'{name}.gcda').read_bytes()
            self.assertEqual(pgo.merge_counters(data, data), (data, 0))

    def test_scenes_for(self):
        games = ['platinum-t1', 'plat-walk-t0', 'nsmb-t0', 'mkds-t1']
        self.assertEqual([s[0] for s in pgo.scenes_for({'spu'})], games)
        for only in ({'r3df_span'}, {'spu', 'r3df_span'}, set()):
            self.assertEqual([s[0] for s in pgo.scenes_for(only)], games + ['jamclown-t0'])
        for name in pgo.MODULES:
            self.assertEqual([s[0] for s in pgo.scenes_of(name)],
                             games + ['jamclown-t0'] * (name in pgo.RASTER_MODULES))

    def _train(self, only, modules, scenes=None, lose=None):
        """train() with a program that only counts: each module's file holds the scenes that ran. -> {module: scenes}"""
        with tempfile.TemporaryDirectory() as td:
            out = Path(td)

            def fake_check_call(cmd, stdout=None, **_kw):
                if cmd[0] != 'tools/speed/qemu_guest.sh':
                    return   # (tools/ndz.py)
                label = Path(cmd[-1].removeprefix('args=')).stem
                for name in modules:
                    if (name, label) != lose:
                        with (out / f'{name}.gcda').open('a') as f:
                            f.write(label + '\n')
                stdout.write(f'done frames={cmd[-2]} \n')

            def fake_dump(cmd, **_kw):
                return ''.join(f'OBJECT_SUMMARY runs={len(Path(f).read_text().split())}\n' for f in cmd[1:])

            with (patch.object(pgo, 'scene_rom', return_value='x.ndz'),
                  patch.object(pgo.sp, 'check_call', side_effect=fake_check_call),
                  patch.object(pgo.sp, 'check_output', side_effect=fake_dump), patch('builtins.print')):
                pgo.train(out, out / 'train.elf', modules, scenes or pgo.scenes_for(only))
            return {name: (out / f'{name}.gcda').read_text().split() for name in modules}

    def test_every_export_trains_a_module_on_its_own_scenes(self):
        """A full or a mixed export must not count jamclown in the modules that a partial one keeps it out of."""
        want = {name: [s[0] for s in pgo.scenes_of(name)] for name in pgo.MODULES}
        for only in (set(), {'spu', 'r3df_span'}, {'r3df_raster', 'r3df_span', 'r3df_tex'}):
            with self.subTest(only=only):
                self.assertEqual(self._train(only, pgo.MODULES), want)
        # Without a rasteriser module its scene does not run; theirs are then short of it, and not exported
        self.assertEqual(self._train({'spu'}, pgo.MODULES), {name: want['spu'] for name in pgo.MODULES})
        # A run that a module's counters missed is still noticed, before the rasteriser's scene and in it
        for lose in (('spu', 'nsmb-t0'), ('r3df_span', 'jamclown-t0')):
            with self.subTest(lose=lose), self.assertRaisesRegex(SystemExit, 'Incomplete gcov training runs'):
                self._train(set(), pgo.MODULES, lose=lose)
        with self.assertRaisesRegex(SystemExit, 'must run last'):
            self._train(set(), pgo.MODULES, scenes=pgo.SCENES[::-1])

    def test_changed_fails_fast_on_run_count_mismatch(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            self._setup_workspace(root)
            (root / 'pgo/interp.gcda').write_bytes(self._gcda(1, 900, [(10, 5, 77, [1])], runs=4))
            (root / 'pgo/r3df_span.gcda').write_bytes(self._gcda(1, 900, [(10, 5, 77, [1])], runs=5))
            old_cwd = Path.cwd()
            os.chdir(root)
            try:
                # Each module is asked for its own training's count, also when a rasteriser module is named with another.
                for only in ({'interp'}, {'r3df_span'}, {'interp', 'r3df_span'}):
                    pgo.check_changed_compat(only)
                # A profile of an older training (jamclown counted in every module) fails before training.
                (root / 'pgo/interp.gcda').write_bytes(self._gcda(1, 900, [(10, 5, 77, [1])], runs=5))
                with (patch.object(sys, 'argv', ['pgo.py', '--export', '--changed', 'interp', 'r3df_span']),
                      patch.dict(os.environ, {'CAPMEM_IN': '1'}),
                      patch.object(pgo.sp, 'check_call') as mock_call,
                      patch.object(pgo, 'train') as mock_train):
                    with self.assertRaisesRegex(SystemExit, r'interp \(5, not 4\); run plain --export interp r3df_span'):
                        pgo.main()
                    mock_call.assert_not_called()
                    mock_train.assert_not_called()
            finally:
                os.chdir(old_cwd)

    def test_profile_path_flags_and_verify_staging(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            old_cwd = Path.cwd()
            os.chdir(root)
            try:
                out = Path('build/pgo-stage123')
                kept = Path('build/pgo-live0000')
                (out / 'tns/obj-block/src').mkdir(parents=True)
                self.assertEqual(pgo.profile_path_flags(out, out), [])
                flags = pgo.profile_path_flags(out, kept)
                self.assertEqual(flags, ['-dumpdir', f'{kept}/', f'-fprofile-dir={out}',
                                         f'-fprofile-prefix-path={kept.resolve()}'])
                (out / 'dumpdir').write_text(f'{kept}\n')
                lines = []
                map_lines = []
                for name in sorted(pgo.PAIRED):
                    obj = out / f'tns/obj-block/src/{name}.o'
                    lines.append(f"nspire-gcc -c src/{name}.c {' '.join(flags + pgo.use_flags(name))} -o {obj}")
                    map_lines.append(f'LOAD {obj}')
                (out / 'tns.log').write_text('\n'.join(lines) + '\n')
                (out / 'tns/nds4nspire.map').write_text('\n'.join(map_lines) + '\n')
                (out / 'tns/_NDSpire.tns').write_bytes(b'tns')
                with (patch.object(pgo.sp, 'check_output', return_value='Entry point address: 0x0\n'),
                      patch.object(pgo, 'check'),
                      patch.object(pgo.sp, 'check_call')):
                    pgo.verify_calculator(out)
                    bad_log = (out / 'tns.log').read_text().replace(f'-fprofile-dir={out}', '', 1)
                    (out / 'tns.log').write_text(bad_log)
                    with self.assertRaisesRegex(SystemExit, 'Unexpected profile recipe'):
                        pgo.verify_calculator(out)
            finally:
                os.chdir(old_cwd)


if __name__ == '__main__':
    if not os.getenv('CAPMEM_IN'):
        os.execv('tools/capmem.sh', ['tools/capmem.sh', sys.executable, *sys.argv])
    # Keep the original calibration-only test independent of private calculator output.
    unittest.main(defaultTest='Layout')
