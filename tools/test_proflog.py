#!/usr/bin/env python3
"""logger-off: tools/proflog.py on the logger's line kinds, old and new, without a calculator log (fe_e2e runs it).

  python3 -I tools/test_proflog.py
"""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import proflog  # noqa: E402

RUN = "==== nds4nspire run: build x, 2026-12-13 00:00:00, the time buckets on ===="
COLS = "C   wall  frame0 frms drwn  top  bot  3d spd% | ... | swch tasks romrd rommis romkb ndzpg gxin usbrd usbms gskip grepl | n lay snd"
ZEROS = " ".join(["   0.00"] * 16)


def i_line(wall, frame0, frames, buckets=ZEROS, counters="0 0 0 0 0 0 0 0 0 0 0"):
    return f"I {wall:6d} {frame0:7d} {frames:4d} {frames:4d} {frames:4d}    0   0  50.0 | {buckets} | {counters} | 0 L1 1"


DIAG = [
    "D usb win 40 served 38 spin_us 1200 sleeps 9 sleep_us 90000 comp 140 stalls 0 starve 1 core 65456 res 95998 "
    "taken 95998 dev_ms 2000 ringmin 2112 rate 48000",
    "D pace poll_us 2000 snd_us 3000 hub_us 0 hub_n 0 wait_us 40000",
    "D pres hud_us 500 hud_n 2 rects_us 300 drain_us 30 flip_us 900 turned 30 same 4 direct 0 full 0 fallback 1 refused 2",
    "D pad scan_us 5100 scans 35",
    "D chg frames 30 us 1800000 min_us 50000 max_us 80000",
    "D held frames 5 us 200000 min_us 30000 max_us 50000",
    "D clock mhz 396 a7zone 1732 a7zone_size 16384",
]


def write(lines):
    tmp_root = Path(__file__).resolve().parents[1] / "build" / "tmp"
    tmp_root.mkdir(parents=True, exist_ok=True)
    d = tempfile.mkdtemp(dir=str(tmp_root))
    p = Path(d) / "log.txt"
    p.write_text("\n".join(lines) + "\n")
    return p


class Parse(unittest.TestCase):
    def test_old_formats_still_parse(self):
        on = " ".join(["  25.00"] + ["   0.00"] * 15)
        p = write([RUN, "H game ABCD \"X\" (X), file x.nds, 1 bytes", COLS,
                   i_line(2000, 10, 80, on),
                   i_line(2000, 90, 80, on, "1 2 3 4 5 6 7 8 9"),   # before geom2: 9 counters
                   "D state save slot 1 result 0 io_ms 500 extra_ms 3",
                   "S total: 160 game frames"])
        run, = proflog.read_runs(p)
        self.assertEqual(len(run["intervals"]), 2)
        self.assertEqual(run["bad"], [])
        self.assertFalse(run["buckets_off"])
        self.assertEqual(proflog.check([run]), 0)

    def test_buckets_off_run_has_no_sum_check(self):
        lines = [RUN, "H game ABCD \"X\" (X), file x.nds, 1 bytes", COLS, i_line(2000, 10, 40)]
        run, = proflog.read_runs(write(lines))
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(proflog.check([run]), 1)   # (zeros against 2000 ms: a failure when buckets run)
        lines.insert(2, proflog.BUCKETS_OFF + " (one clock read a frame; ...)")
        run, = proflog.read_runs(write(lines))
        self.assertTrue(run["buckets_off"])
        self.assertEqual(proflog.check([run]), 0)

    def test_diag_lines(self):
        p = write([RUN, "H game ABCD \"X\" (X), file x.nds, 1 bytes", proflog.BUCKETS_OFF, COLS,
                   i_line(2000, 10, 35), *DIAG, i_line(2000, 45, 35), *DIAG])
        run, = proflog.read_runs(p)
        self.assertEqual(run["bad"], [])
        iv = run["intervals"][0]
        self.assertEqual(sorted(iv["diag"]), sorted(proflog.DIAG_KEYS))
        self.assertEqual(iv["diag"]["usb"]["ringmin"], 2112)
        self.assertEqual(iv["diag"]["pres"]["refused"], 2)
        self.assertEqual(iv["diag"]["clock"]["a7zone"], 1732)
        sums = proflog.diag_sums(run["intervals"])
        self.assertEqual(sums["usb"]["win"], 80)
        self.assertEqual(sums["chg"]["frames"], 60)
        self.assertEqual(sums["chg"]["min_us"], 50000)
        self.assertEqual(sums["held"]["max_us"], 50000)
        self.assertEqual(sums["clock"]["mhz"], 396)
        self.assertEqual(proflog.check([run]), 0)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            proflog.table(run, None, None, None)
        self.assertIn("diagnostics over 2 intervals, 70 game frames", out.getvalue())
        self.assertIn("pad    scan 0.146 ms/f, scans 70", out.getvalue())
        self.assertIn("chg    frames 60, total 3600.0 ms, min 50.0 ms, max 80.0 ms, mean 60.0 ms", out.getvalue())

    def test_bad_diag_lines(self):
        for bad in ("D usb win 1", "D pace poll_us x snd_us 0 hub_us 0 hub_n 0 wait_us 0",
                    "D pad scans 1 scan_us 2"):
            run, = proflog.read_runs(write([RUN, "H game A \"X\" (X)", COLS, i_line(2000, 1, 30), bad]))
            self.assertEqual(run["bad"], [bad])
        # a diagnostic line before any interval, and a topic twice for one interval
        run, = proflog.read_runs(write([RUN, "H game A \"X\" (X)", DIAG[3], COLS, i_line(2000, 1, 30), DIAG[3], DIAG[3]]))
        self.assertEqual(run["bad"], [DIAG[3], DIAG[3]])
        # other D lines are still summary lines
        run, = proflog.read_runs(write([RUN, "H game A \"X\" (X)", COLS, i_line(2000, 1, 30), "D something else"]))
        self.assertEqual(run["bad"], [])
        self.assertIn("D something else", run["summary"])


if __name__ == "__main__":
    unittest.main()
