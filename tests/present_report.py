"""Focused regressions for repeat, skip, endpoint and fixture accounting, without a ROM."""
import io
from contextlib import redirect_stdout
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/speed"))
from present_report import report


class PresentationReport(unittest.TestCase):
    def setUp(self):
        self.tmp = TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.run_dir = Path(self.tmp.name)

    def fixture(self, start, game, drawn, cycles):
        records, reference = [], []
        for i, pixel in enumerate(game):
            frame = start + i
            yes = frame in drawn
            records.append(f"{frame} 432 {i * 1024} {int(yes)} 1 "
                           + (f"{pixel} {int(pixel, 16):064x}" if yes else "- -"))
            reference.append(f"frame {frame} top={pixel} bottom=-")
        (self.run_dir / "model.out.pictures").write_text("\n".join(records) + "\n")
        (self.run_dir / "pc_run.txt").write_text("\n".join(reference) + "\n")
        header = ("model fill 118 write 6 word 6 writeback 60 repl 0 ibase 0 imap 0\ncycles 0\n"
                  "stale 0 dfast_stores 0 mcr 0 dfill 29 dwt 1\nfast fill 34 ifills 6 dfills 9 marks 1\n")
        (self.run_dir / "model.out").write_text(header + "frames " + " ".join(str(n) for n in cycles) + "\n")
        (self.run_dir / "lcd-timings.txt").write_text("fill=118,write=6,word=6,writeback=60,fastfill=34\n")
        core = "args=tools/speed/games/nsmb.keys r3d=fast shown=top slices=1 jit=1 geomskip=1 spusilent=1 out565=1 sram=2"
        for name, extra in (("args_state", f"quiet=1 render=1 savestate=3330:{self.run_dir}/boot.state"),
                            ("args_pc", f"quiet=0 render=1 measure=3400 hash=565 out={self.run_dir}/pc"),
                            ("args", f"quiet=0 render=auto measure=3400 lcd=device devicehz=432 "
                                     f"loadstate={self.run_dir}/boot.state out={self.run_dir}/arm")):
            (self.run_dir / f"{name}.txt").write_text("\n".join((core + " " + extra).split()) + "\n")
        (self.run_dir / "rom.nds").write_bytes(bytes(12) + b"A2DE")

    def verify(self, first, end, world=False):
        out = io.StringIO()
        with redirect_stdout(out):
            rc = report(self.run_dir, first, end, 0, 432, world)
        return rc, out.getvalue()

    def test_intervals_and_preexisting_picture(self):
        self.fixture(8, [f"{n:08x}" for n in (1, 1, 2, 3, 1, 3)], {8, 10, 12, 13}, [1000] * 4)
        rc, line = self.verify(9, 14)
        self.assertEqual(rc, 0)
        self.assertIn("delivered=3 changed=3 distinct=2", line)
        self.assertIn("gate=CUSTOM_SAMPLE", line)

    def test_wrong_pc_pixel_and_missing_skip(self):
        self.fixture(0, ["00000001", "00000002", "00000003"], {0, 2}, [10, 10])
        file = self.run_dir / "pc_run.txt"
        original = file.read_text()
        file.write_text(original.replace("top=00000003", "top=00000004"))
        with self.assertRaisesRegex(ValueError, "different delivered"):
            self.verify(0, 3)
        file.write_text(re.sub(r"^frame 1.*\n", "", original, flags=re.MULTILINE))
        with self.assertRaisesRegex(ValueError, "incomplete top-only"):
            self.verify(0, 3)

    def test_world_fixture_and_threshold(self):
        game = [f"{i:08x}" for i in range(300)]
        game[0], game[-1] = "9e02ab79", "31ced953"
        frames = set(range(3400, 3700))
        self.fixture(3400, game, frames, [14_400_000] * 299)
        self.assertIn("gate=PASS", self.verify(3400, 3700, True)[1])
        model = self.run_dir / "model.out"
        baseline = model.read_text()
        model.write_text(baseline.replace("fast fill 34", "fast fill 29"))
        with self.assertRaisesRegex(ValueError, "effective ARM926"):
            self.verify(3400, 3700, True)
        model.write_text(baseline)
        timing = self.run_dir / "lcd-timings.txt"
        timing.write_text(timing.read_text().strip() + ",fast=1000-ffff")
        with self.assertRaisesRegex(ValueError, "timing options"):
            self.verify(3400, 3700, True)
        self.fixture(3400, game, frames, [14_400_000] * 299)
        pc_args = self.run_dir / "args_pc.txt"
        pc_args.write_text(pc_args.read_text() + "render=6\n")
        with self.assertRaisesRegex(ValueError, "unsupported World setup"):
            self.verify(3400, 3700, True)
        self.fixture(3400, game, frames - {3401}, [14_400_000] * 299)
        rc, line = self.verify(3400, 3700, True)
        self.assertEqual(rc, 3)
        self.assertIn("gate=BELOW_30", line)
        game[-1] = "00000055"
        self.fixture(3400, game, frames, [1] * 299)
        with self.assertRaisesRegex(ValueError, "anchors"):
            self.verify(3400, 3700, True)
        (self.run_dir / "rom.nds").write_bytes(bytes(16))
        with self.assertRaisesRegex(ValueError, "unsupported"):
            self.verify(3400, 3700, True)

    def exact_fixture(self, game, cycles, sample_times, divisor=1, old_ticks=False):
        start = 3400
        hz = 396_000_000
        frames = range(start, start+len(game))
        drawn = {f for f in frames if f % divisor == 0}
        self.fixture(start, [f"{n:08x}" for n in game], drawn, cycles)
        args = self.run_dir / "args.txt"
        args.write_text(args.read_text().replace("render=auto", f"render={divisor}").replace("devicehz=432", "devicehz=396"))
        records = self.run_dir / "model.out.pictures"
        lines = []
        for i, line in enumerate(records.read_text().splitlines()):
            row = line.split()
            row[1:3] = ["396", str(sample_times[i] if old_ticks else (sample_times[i]*32768//hz) % 2**32)]
            row[4] = str(divisor)
            if not old_ticks:
                row.append(str(sample_times[i]))
            lines.append(" ".join(row))
        records.write_text("\n".join(lines)+"\n")
        self.exact_args = (self.run_dir, start, start+len(game), divisor, 396)

    def exact(self, **gate):
        out = io.StringIO()
        with redirect_stdout(out):
            rc = report(*self.exact_args, **(gate or {"exact_60": True}))
        return rc, out.getvalue()

    # The full-speed gate (2026-12-05): the DS's own 59.8261 FPS. At 396 MHz one tick of the pacer's 32,768 Hz clock
    # is 12,084.96 cycles, a frame is 547.72 ticks = 6,619,180 cycles, and paced releases are 547 or 548 ticks apart.
    T547, T548, T549 = 6_610_473, 6_622_558, 6_634_643

    def full_fixture(self, steps):
        times = [0]
        for step in steps:
            times.append(times[-1] + step)
        self.exact_fixture(list(range(1, len(steps) + 2)), steps, times)

    def test_full_speed_paced_frames_pass_where_literal_60_fails(self):
        self.full_fixture([self.T548, self.T548, self.T547] * 4)
        rc, out = self.exact(full_speed=True)
        self.assertEqual(rc, 0)
        self.assertIn("full_speed=PASS budget_cycles=6634643 deadline_misses=0/12", out)
        self.assertIn("native_fps=59.8261", out)
        self.assertIn("lcd_interval_misses=0", out)
        rc, out = self.exact(exact_60=True)
        self.assertEqual(rc, 3)
        self.assertIn("exact_60=FAIL budget_cycles=6600000 deadline_misses=12/12", out)
        rc, out = self.exact(exact_60=True, full_speed=True)
        self.assertEqual(rc, 3)
        self.assertIn("exact_60=FAIL", out)
        self.assertIn("full_speed=PASS", out)

    def test_full_speed_one_late_frame_fails(self):
        self.full_fixture([self.T548, self.T549 + 1, self.T547, self.T547])
        rc, out = self.exact(full_speed=True)
        self.assertEqual(rc, 3)
        self.assertIn("full_speed=FAIL budget_cycles=6634643 deadline_misses=1/4", out)
        self.assertIn("lcd_interval_misses=1", out)

    def test_full_speed_window_cannot_drift(self):
        # every interval inside its own budget, the window 0.23% slow: a game running below the DS's rate
        self.full_fixture([self.T549] * 12)
        rc, out = self.exact(full_speed=True)
        self.assertEqual(rc, 3)
        self.assertIn("deadline_misses=0/12", out)
        self.assertIn("full_speed_window cycles=79615716 budget_cycles=79454387", out)
        self.assertIn("full_speed=FAIL", out)

    def test_full_speed_late_lcd_even_when_marks_pass(self):
        self.exact_fixture([1, 2, 3], [self.T548, self.T547], [0, self.T549 + 1, self.T548 + self.T547])
        rc, out = self.exact(full_speed=True)
        self.assertEqual(rc, 3)
        self.assertIn("deadline_misses=0/2", out)
        self.assertIn("lcd_interval_misses=1", out)

    def test_full_speed_needs_every_picture(self):
        self.exact_fixture([1, 2, 2, 1], [1000]*3, [0, 1000, 2000, 3000], divisor=2)
        rc, out = self.exact(full_speed=True)
        self.assertEqual(rc, 3)
        self.assertIn("full_speed=FAIL", out)

    def test_exact_budget_native_holds_and_return(self):
        self.exact_fixture([1, 2, 1, 1], [6_600_000]*3, [0, 6_600_000, 13_200_000, 19_800_000])
        rc, out = self.exact()
        self.assertEqual(rc, 0)
        self.assertIn("exact_60=PASS", out)
        self.assertIn("changed=2 distinct=1", out)
        self.assertIn("source_transitions=2 source_holds=1 displayed_transitions=2", out)
        self.assertIn("returning_source_transitions=1 delivered_native_holds=1", out)
        self.assertIn("deadline_misses=0/3", out)
        self.assertIn("delivery_max_gap_frames=1 delivery_max_gap_cycles=6600000", out)

    def test_exact_average_cannot_hide_one_cycle_dip(self):
        self.exact_fixture([1, 1, 1], [6_599_999, 6_600_001], [0, 6_600_000, 13_200_000])
        rc, out = self.exact()
        self.assertEqual(rc, 3)
        self.assertIn("emulated_fps=60.000", out)
        self.assertIn("deadline_misses=1/2 worst_interval=3401->3402 worst_cycles=6600001", out)
        self.assertIn("display_change_max_gap_frames=2", out)
        self.assertIn("source_transition_deadline_misses=0/0 source_hold_deadline_misses=1/2", out)

    def test_exact_late_lcd_even_when_marks_pass(self):
        self.exact_fixture([1, 2, 3], [6_600_000]*2, [0, 6_600_001, 13_200_000])
        rc, out = self.exact()
        self.assertEqual(rc, 3)
        self.assertIn("deadline_misses=0/2", out)
        self.assertIn("lcd_interval_misses=1 lcd_interval_uncertain=0", out)

    def test_exact_missing_delivery_and_transition_catchup(self):
        self.exact_fixture([1, 2, 2, 1], [1000]*3, [0, 1000, 2000, 3000], divisor=2)
        rc, out = self.exact()
        self.assertEqual(rc, 3)
        self.assertIn("missing_deliveries=2", out)
        self.assertIn("missed_transitions=2 unexpected_transitions=1 wrong_visible_intervals=2", out)
        self.assertIn("delivery_max_gap_frames=2", out)
        self.exact_fixture([1, 1, 1], [1000]*2, [0, 1000, 2000], divisor=2)
        rc, out = self.exact()
        self.assertEqual(rc, 3)
        self.assertIn("missing_deliveries=1 source_transitions=0 source_holds=2", out)

    def test_opening_delivery_is_separate_from_timed_deliveries(self):
        self.exact_fixture([1, 1, 1], [1000], [0, 1000, 2000], divisor=2)
        self.exact_args = (self.run_dir, 3401, 3403, 2, 396)
        for name in ("args.txt", "args_pc.txt"):
            path = self.run_dir / name
            path.write_text(path.read_text().replace("measure=3400", "measure=3401"))
        rc, out = self.exact()
        self.assertEqual(rc, 3)
        self.assertIn("opening_delivered=0 missing_deliveries=0", out)

    def test_archived_ticks_wrap_and_boundary_uncertainty(self):
        for delta, verdict in ((545, "PASS"), (546, "INCONCLUSIVE"), (547, "INCONCLUSIVE"), (548, "FAIL")):
            with self.subTest(delta=delta):
                self.exact_fixture([1, 1], [6_600_000], [2**32-1, delta-1], old_ticks=True)
                rc, out = self.exact()
                self.assertEqual(rc, 0 if verdict == "PASS" else 3)
                self.assertIn(f"exact_60={verdict}", out)
                self.assertIn(f"delivery_max_gap_ticks={delta}", out)

    def test_exact_requires_matching_reference_and_real_pacer(self):
        self.exact_fixture([1, 2], [1000], [0, 1000])
        pc_args = self.run_dir / "args_pc.txt"
        baseline = pc_args.read_text()
        pc_args.write_text(baseline.replace("render=1", "render=2"))
        with self.assertRaisesRegex(ValueError, "all-draw"):
            self.exact()
        pc_args.write_text(baseline.replace("nsmb.keys", "other.keys"))
        with self.assertRaisesRegex(ValueError, "replay options differ"):
            self.exact()
        pc_args.write_text(baseline)
        arm_args = self.run_dir / "args.txt"
        arm_args.write_text(arm_args.read_text().replace("render=1", "render=auto"))
        self.exact_args = (*self.exact_args[:3], 0, 396)
        with self.assertRaisesRegex(ValueError, "cadence check failed"):
            self.exact()

    def test_exact_rejects_unverified_memory_timings(self):
        self.exact_fixture([1, 1], [1000], [0, 1000])
        (self.run_dir / "lcd-timings.txt").write_text("fill=1\n")
        with self.assertRaisesRegex(ValueError, "memory timing options"):
            self.exact()

    def test_exact_bad_cycle_stamp(self):
        self.exact_fixture([1, 1], [1000], [0, 1000])
        path = self.run_dir / "model.out.pictures"
        path.write_text(path.read_text().replace(" 1000\n", " 9999999\n"))
        with self.assertRaisesRegex(ValueError, "invalid LCD cycle"):
            self.exact()


if __name__ == "__main__":
    unittest.main()
