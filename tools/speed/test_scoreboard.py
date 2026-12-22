#!/usr/bin/env python3
"""tools/speed/scoreboard.py on made-up bench runs: the rows, replacing a commit's rows, the comparison, the digest.

  python3 -I tools/speed/test_scoreboard.py
"""
import contextlib
import csv
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import scoreboard  # noqa: E402
import speed_report  # noqa: E402

MHZ = 396


def make_run(root, label, scene, ms=(10, 20), insns=1000, imiss=300, dmiss=50, engine='core'):
    """A run directory as calc_speed.sh leaves it: 100 timed frames, the first 90 at ms[0] model ms, the rest ms[1]"""
    run = Path(root) / label / scene
    run.mkdir(parents=True)
    (run / 'engine').write_text(engine + '\n')
    (run / 'symbols.txt').write_text('00000010 T main\n')
    cycles = [round(MHZ * 1000 * (ms[0] if f < 90 else ms[1])) for f in range(100)]
    (run / 'model.out').write_text(
        'model x\nframes %s\nframe_insns %s\ncycles %d instructions %d imiss %d dmiss %d storemiss 0\npcs\n10 1 1\n'
        % (' '.join(map(str, cycles)), ' '.join([str(insns)] * 100), sum(cycles), insns * 100, imiss * 100,
           dmiss * 100))
    return str(run)


def run_cli(*argv):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        scoreboard.main(list(argv))
    return out.getvalue()


class Rows(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = self.tmp.name
        self.csv = os.path.join(self.root, 'scoreboard.csv')

    def tearDown(self):
        self.tmp.cleanup()

    def add(self, commit, date, label, setup='s1', **kw):
        runs = [make_run(self.root, label, s, **kw) for s in ('nsmb', 'mkds')]
        run_cli('add', self.csv, '--config', 'calc-1', '--commit', commit, '--date', date, '--setup', setup, *runs)

    def rows(self):
        with open(self.csv, newline='') as f:
            return list(csv.DictReader(f))

    def test_row_metrics(self):
        r = scoreboard.run_row(make_run(self.root, 'a', 'nsmb'))
        self.assertEqual((r['scene'], r['frames'], r['model_ms'], r['model_ms_p95']), ('nsmb', 100, '11.00', '20.00'))
        self.assertEqual((r['host_insns'], r['imiss'], r['dmiss']), ('1000', '300', '50'))

    def test_csv_command(self):
        out = run_cli('csv', make_run(self.root, 'a', 'nsmb'))
        self.assertEqual(out.splitlines(), ['scene,frames,model_ms,model_ms_p95,host_insns,imiss,dmiss,no_profile',
                                            'nsmb,100,11.00,20.00,1000,300,50,'])

    def test_add_replaces_the_commits_rows_only(self):
        self.add('aaaa', '2026-12-01', 'a1')
        self.add('bbbb', '2026-12-02', 'b1')
        self.add('aaaa', '2026-12-01', 'a2', ms=(30, 30))
        rows = self.rows()
        self.assertEqual(len(rows), 4)
        self.assertEqual([r['model_ms'] for r in rows if r['commit'] == 'aaaa'], ['30.00', '30.00'])
        self.assertEqual(list(rows[0]), scoreboard.COLUMNS)

    def test_add_refuses_noods_runs(self):
        run = make_run(self.root, 'a', 'nsmb', engine='noods')
        with self.assertRaises(SystemExit):
            run_cli('add', self.csv, '--config', 'c', '--commit', 'x', '--date', 'd', '--setup', 's', run)

    def test_show_newest_against_the_one_before(self):
        self.add('aaaa', '2026-12-01', 'a')
        self.add('cccc', '2026-12-03', 'c', ms=(9, 9), insns=900)
        self.add('bbbb', '2026-12-02', 'b', ms=(20, 20))   # benched later, but an older commit
        out = run_cli('show', self.csv)
        self.assertIn('cccc (2026-12-03) against bbbb (2026-12-02)', out)
        nsmb = [l for l in out.splitlines() if l.startswith('nsmb')][0].split()
        self.assertEqual(nsmb[:3], ['nsmb', '9.00', '9.00'])
        self.assertEqual(nsmb[3], '-55.0%')   # 20 -> 9 ms
        self.assertEqual(nsmb[5], '-10.0%')   # 1000 -> 900 instructions

    def test_show_names_a_lost_profile(self):
        self.add('aaaa', '2026-12-01', 'a')
        self.add('bbbb', '2026-12-02', 'b')
        self.assertNotIn('profile', run_cli('show', self.csv))
        run = make_run(self.root, 'c', 'nsmb')
        (Path(run) / 'nopgo').write_text('interp gpu_3d\n')
        run_cli('add', self.csv, '--config', 'calc-1', '--commit', 'cccc', '--date', '2026-12-03', '--setup', 's1', run)
        out = run_cli('show', self.csv)
        self.assertIn('cccc was built without the profile of: gpu_3d interp', out)
        self.assertIn('bbbb was built without the profile of: none', out)

    def test_show_two_commits_and_one(self):
        self.add('aaaa111', '2026-12-01', 'a')
        self.add('bbbb222', '2026-12-02', 'b', ms=(22, 22))
        self.add('cccc333', '2026-12-03', 'c')
        self.assertIn('cccc333 (2026-12-03) against aaaa111', run_cli('show', self.csv, 'aaaa', 'cccc'))
        self.assertIn('bbbb222 (2026-12-02) against aaaa111', run_cli('show', self.csv, 'bbbb'))
        self.assertIn('the first commit benched', run_cli('show', self.csv, 'aaaa'))

    def test_show_skips_other_setups(self):
        self.add('aaaa', '2026-12-01', 'a', setup='s1')
        self.add('bbbb', '2026-12-02', 'b', setup='s2')
        self.add('cccc', '2026-12-03', 'c', setup='s1')
        self.assertIn('cccc (2026-12-03) against aaaa', run_cli('show', self.csv))
        with self.assertRaises(SystemExit):
            run_cli('show', self.csv, 'bbbb', 'cccc')

    def test_show_orders_same_day_commits_by_time(self):
        self.add('aaaa', '2026-12-20T09:00:00Z', 'a1', ms=(20, 20))
        self.add('bbbb', '2026-12-20T15:00:00Z', 'b', ms=(10, 10))
        self.add('aaaa', '2026-12-20T09:00:00Z', 'a2', ms=(20, 20))   # benched again: its rows move to the end
        out = run_cli('show', self.csv)
        self.assertIn('bbbb (2026-12-20) against aaaa (2026-12-20)', out)
        self.assertEqual([l for l in out.splitlines() if l.startswith('nsmb')][0].split()[3], '-50.0%')

    def test_show_two_commits_on_the_setup_both_have(self):
        self.add('aaaa', '2026-12-01', 'a1', setup='s1', ms=(20, 20))
        self.add('bbbb', '2026-12-02', 'b', setup='s1', ms=(10, 10))
        self.add('aaaa', '2026-12-01', 'a2', setup='s2', ms=(40, 40))   # again after, say, a qemu upgrade
        out = run_cli('show', self.csv, 'aaaa', 'bbbb')
        self.assertIn('setup s1: bbbb (2026-12-02) against aaaa', out)
        self.assertEqual([l for l in out.splitlines() if l.startswith('nsmb')][0].split()[3], '-50.0%')
        self.assertIn('setup s2: aaaa', run_cli('show', self.csv, 'aaaa'))


class Digest(unittest.TestCase):
    def test_the_frozen_config_matches(self):
        self.assertEqual(scoreboard.config_name(str(HERE / 'scoreboard.txt')), 'calc-4')

    def variant(self, text):
        with tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False) as f:
            f.write(text)
        self.addCleanup(os.unlink, f.name)
        return f.name

    def test_a_changed_line_is_refused(self):
        text = (HERE / 'scoreboard.txt').read_text()
        with self.assertRaises(SystemExit):
            scoreboard.config_name(self.variant(text.replace('render=1', 'render=2', 1)))

    def test_other_timings_are_refused(self):
        with tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False) as f:
            f.write('fill=118,write=6\n')
        self.addCleanup(os.unlink, f.name)
        self.addCleanup(setattr, scoreboard, 'TIMINGS_TXT', scoreboard.TIMINGS_TXT)
        scoreboard.TIMINGS_TXT = f.name
        with self.assertRaisesRegex(SystemExit, 'measured_timings'):
            scoreboard.config_name(str(HERE / 'scoreboard.txt'))

    def test_comments_and_spacing_change_nothing(self):
        text = (HERE / 'scoreboard.txt').read_text()
        same = self.variant('# a note\n' + text.replace('nsmb games', 'nsmb        games', 1))
        self.assertEqual(scoreboard.config_name(same), 'calc-4')


class Shipped(unittest.TestCase):
    """tools/speed/shipped.txt: the scoreboard runs it, and tables of two configurations are not compared"""
    def test_the_scoreboard_runs_the_shipped_settings(self):
        shipped = scoreboard.scene_lines(str(HERE / 'shipped.txt'))
        self.assertEqual(len(shipped), 1)
        for line in scoreboard.scene_lines(str(HERE / 'scoreboard.txt')):
            self.assertTrue(line.endswith(' ' + shipped[0]), line)

    def test_the_scoreboard_digest_covers_the_timings_bench_sh_uses(self):
        timings = (HERE.parent / 'calib' / 'measured_timings.txt').read_text().strip()
        self.assertIn(' TIMINGS=%s ' % timings, scoreboard.FIXED)

    def table(self, engine, ms):
        with tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False) as f:
            f.write('nsmb 300 1000 1.0 %.1f 0 0 0 - -\nengine: %s\n' % (ms, engine))
        self.addCleanup(os.unlink, f.name)
        return f.name

    def test_two_configurations_are_not_compared(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = speed_report.compare(self.table('core', 20), self.table('core/shipped-1', 10), 1.0)
        self.assertEqual(rc, 1)
        self.assertIn('not comparable', out.getvalue())
        self.assertNotIn('nsmb', out.getvalue())

    def test_scenes_of_their_own_configuration(self):
        def table(second, ms):
            with tempfile.NamedTemporaryFile('w', suffix='.txt', delete=False) as f:
                f.write('nsmb 300 1000 1.0 %.1f 0 0 0 - -\nmkds 300 1000 1.0 %.1f 0 0 0 - -\n'
                        'engine: core/shipped-1 nsmb\nengine: %s mkds\n' % (ms, ms, second))
            self.addCleanup(os.unlink, f.name)
            return f.name

        def compare(*tables):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                return speed_report.compare(*tables, 1.0), out.getvalue()
        rc, out = compare(table('core/bare', 20), table('core/bare', 10))
        self.assertEqual((rc, out.count('-50.00%')), (0, 2))
        rc, out = compare(table('core/bare', 20), table('core/bare+nopgo', 10))
        self.assertEqual((rc, out.count('-50.00%')), (1, 1))
        self.assertIn('not comparable (mkds)', out)

    def test_a_table_of_two_configurations_names_both(self):
        with tempfile.TemporaryDirectory() as root:
            runs = [make_run(root, 'l', s) for s in ('nsmb', 'mkds')]
            for run, config in zip(runs, ('shipped-1', 'shipped-1+scene')):
                (Path(run) / 'config').write_text(config + '\n')
            table = os.path.join(root, 't.txt')
            with open(table, 'w') as f, contextlib.redirect_stdout(f):
                speed_report.print_table(runs)
            self.assertEqual(speed_report.table_engines(table),
                             {'nsmb': 'core/shipped-1', 'mkds': 'core/shipped-1+scene'})

    def test_one_configuration_is(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = speed_report.compare(self.table('core/shipped-1', 20), self.table('core/shipped-1', 10), 1.0)
        self.assertEqual(rc, 0)
        self.assertIn('-50.00%', out.getvalue())

    def test_a_rounding_step_is_not_a_slowdown(self):
        out = io.StringIO()
        with tempfile.TemporaryDirectory() as root:
            tables = []
            for label, ms in (('a', 9.649), ('b', 9.651)):
                run = make_run(root, label, 'nsmb', ms=(ms, ms))
                with open(os.path.join(root, label + '.txt'), 'w') as f, contextlib.redirect_stdout(f):
                    speed_report.print_table([run])
                tables.append(f.name)
            with contextlib.redirect_stdout(out):
                rc = speed_report.compare(*tables, 1.0)
        self.assertEqual(rc, 0, out.getvalue())
        self.assertIn('+0.02%', out.getvalue())

    def test_a_lost_profile_is_named(self):
        with tempfile.TemporaryDirectory() as root:
            tables = []
            for label in 'ab':
                run = make_run(root, label, 'nsmb')
                if label == 'b':
                    (Path(run) / 'nopgo').write_text('interp gpu_3d\n')
                with open(os.path.join(root, label + '.txt'), 'w') as f, contextlib.redirect_stdout(f):
                    speed_report.print_table([run])
                tables.append(f.name)
            self.assertEqual(speed_report.table_nopgo(tables[1]), {'interp', 'gpu_3d'})
            self.assertIn('only in the new one: gpu_3d, interp', speed_report.nopgo_note(*tables))
            self.assertIn('only in the base: gpu_3d, interp', speed_report.nopgo_note(*tables[::-1]))
            self.assertIsNone(speed_report.nopgo_note(tables[1], tables[1]))

    def test_a_run_names_its_configuration(self):
        with tempfile.TemporaryDirectory() as root:
            run = make_run(root, 'l', 'nsmb')
            self.assertEqual(speed_report.run_engine(run), 'core')
            (Path(run) / 'config').write_text('shipped-1\n')
            self.assertEqual(speed_report.run_engine(run), 'core/shipped-1')


if __name__ == '__main__':
    unittest.main()
