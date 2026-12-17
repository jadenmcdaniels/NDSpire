"""Exercise the private PGO link gates on a local build and simulated linker drift."""
import os
from pathlib import Path
import re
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
        out = Path('build/paired').resolve()
        commands, link = pgo.recipes(out, paired=True)
        self.assertEqual(commands.keys(), pgo.MODULES - {'jit', 'jit_emit', 'r3df_raster'})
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
        out = Path('build/paired').resolve()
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

    def test_fallback_flags(self):
        mk = Path('mk/pgo.mk').read_text().replace('\\\n', ' ')
        strip = set(re.search(r'^export PGO_USE_FLAGS := (.*)$', mk, re.M)[1].split())
        self.assertEqual(strip, set(pgo.USE + pgo.SMALL))
        text = self.committed()[0]
        for flags in re.findall(r'^\S+: private \w+ \+?= (.*)$', text, re.M):
            rest = [f for f in flags.split() if f not in strip]
            self.assertIn(rest, (['-dumpdir', '$(PGO_DUMPDIR)'],
                                 ['$(ARM_CXXFLAGS_BASE)', '-Wno-invalid-offsetof', '-dumpdir', '$(PGO_DUMPDIR)']))


if __name__ == '__main__':
    if not os.getenv('CAPMEM_IN'):
        os.execv('tools/capmem.sh', ['tools/capmem.sh', sys.executable, *sys.argv])
    # Keep the original calibration-only test independent of private calculator output.
    unittest.main(defaultTest='Layout')
