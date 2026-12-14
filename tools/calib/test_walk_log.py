"""Whole-interval calculator comparisons with synthetic logger records."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

import walk_log

proflog = walk_log.proflog
HEADER = """==== nds4nspire run: build abc1234, test ====
H game CPUE "POKEMON PL" (Pokemon Platinum), file test.ndz, 1 bytes; opened now; build abc1234
H machine: OS 6 CX II, timer mode 1 rate 12000000 Hz; cpu 396 MHz; clock 32768 Hz; switch 396 ns
H cpu speed: 432 MHz, not raised, measured 0 MHz
H memory: ROM cache 2304 KB (asked 4096)
H settings: layout L1 swap 0, cpu FAST (JIT), 3d FAST, flags 0xbb
H sound: mixing
H on-chip memory: setting On 2, 35 pages moved
"""


def interval(frame, *, drawn=2, sound=1, cpu="20.00", io=False):
    buckets = [cpu] + ["0.00"] * 15
    counters = "1 2 3 1 32 1 7 1 10 0 0" if io else "1 2 3 0 0 0 7 0 0"
    return f"I 40 {frame} 2 {drawn} 0 0 1 80.0 | {' '.join(buckets)} | {counters} | 0 L1 {sound}\n"


def parse(records, header=HEADER):
    with TemporaryDirectory() as directory:
        path = Path(directory) / "log"
        path.write_text(header + records)
        return proflog.read_runs(path)[0]


def report(run, first, last):
    with redirect_stdout(StringIO()) as out:
        _, mismatches, _ = walk_log.report_calc(run, (first, last), None)
    return out.getvalue(), mismatches


class LogComparison(unittest.TestCase):
    def test_partial_interval_is_excluded_and_prevents_full_draw_claim(self):
        run = parse(interval(10) + interval(12) + interval(14))
        text, issues = report(run, 11, 14)
        self.assertIn("excluded boundary intervals 10-11, 14-15", text)
        self.assertIn("2/2 drawn", text)
        self.assertNotIn("requested sample fully drawn", text)
        self.assertIn("requested window lacks exact contiguous coverage", issues)

    def test_gap_or_rewind_prevents_full_draw_claim(self):
        for records in (interval(10) + interval(14), interval(12) + interval(10) + interval(14)):
            with self.subTest(records=records):
                text, _ = report(parse(records), 10, 15)
                self.assertNotIn("requested sample fully drawn", text)

    def test_skip_and_mute_separate_game_and_drawn_rates(self):
        text, issues = report(parse(interval(10, drawn=1, sound=0)), 10, 11)
        self.assertIn("20.00 ms/game frame, 50.00 game FPS, 25.00 drawn FPS", text)
        self.assertIn("audio at open mixing; interval-end playback gate snd=0 (muted)", text)
        self.assertNotIn("requested sample fully drawn", text)
        self.assertIn("skipped or undelivered draws", issues)

    def test_full_draw_with_rom_work_does_not_remove_usb_wait(self):
        text, issues = report(parse(interval(10, io=True)), 10, 11)
        self.assertIn("requested sample fully drawn at 50.00 FPS", text)
        self.assertIn("USB_reads=1 USB_ms=10", text)
        self.assertIn("hardware walking is unverified", issues)
        self.assertTrue(any("physical USB wait unmodeled" in issue for issue in issues))

    def test_menu_and_state_timings_remain_at_their_own_boundaries(self):
        run = parse(interval(8) + "M menu 80 ms after frame 9\n"
                    "D state save slot 0 result 0 io_ms 17 extra_ms 2 frame 11 context input wait_ms 0\n"
                    + interval(10) + "M menu 100 ms after frame 11\n" + interval(12))
        self.assertIs(run["states"][0]["interval"], run["intervals"][1])
        text, issues = report(run, 10, 11)
        self.assertIn("menu after frame 11: 100 ms outside interval wall", text)
        self.assertIn("2/2 drawn, n=[0], 40 ms interval wall", text)
        self.assertIn("io_ms 17 extra_ms 2 frame 11", text)
        self.assertNotIn("menu after frame 9", text)
        self.assertNotIn("requested sample fully drawn", text)
        self.assertIn("state operation in window or without frame anchor", issues)

    def test_invalid_intervals_stay_in_parser_diagnostics(self):
        for invalid in (interval(10, cpu="bad"), interval(10, drawn=3),
                        interval(10).replace("80.0", "8..0"), interval(10).replace("1 2 3 0", "1 ? 3 0")):
            with self.subTest(invalid=invalid):
                run = parse(invalid + interval(10))
                self.assertEqual(len(run["bad"]), 1)
                self.assertEqual(len(run["intervals"]), 1)
                _, issues = report(run, 10, 11)
                self.assertIn("log failed proflog validation", issues)

    def test_clock_prefers_measured_cpu_to_request_or_startup(self):
        self.assertEqual(walk_log.open_clock(parse("")), (396, "startup reading (game-open measurement unavailable)", True))
        for speed, expected in (("raised, measured 432 MHz", 432), ("raised, measured 0 MHz", 0),
                                ("raised, measured 420 MHz, real-time clock 432 MHz", 0)):
            with self.subTest(speed=speed):
                run = parse("", HEADER.replace("not raised, measured 0 MHz", speed))
                self.assertEqual(walk_log.open_clock(run)[0], expected)
        text, issues = report(parse(interval(10), HEADER.replace("timer mode 1", "timer mode 0")), 10, 11)
        self.assertNotIn("requested sample fully drawn", text)
        self.assertIn("CX II interval wall timing unverified", issues)


if __name__ == "__main__":
    unittest.main()
