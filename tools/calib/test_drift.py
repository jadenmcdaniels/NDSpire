#!/usr/bin/env python3
"""tools/calib/drift.py on a made-up bench run and logger file: a row only when both sides measured the same thing.

  python3 -I tools/calib/test_drift.py
"""
import contextlib
import io
import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import drift  # noqa: E402
from drift import proflog  # noqa: E402

MHZ = 396
ROM = b"NEW MARIO\0\0\0A2DE"   # the header's name (12 bytes) and game code
ARGS = ["measure=1300", "quiet=0", "dump=1299+1599", "jit=1", "r3d=fast", "spusilent=1", "loadstate=RUN/boot.state"]


def make_run(root, label="base", scene="nsmb-intro", engine="core", args=ARGS, build="abc1234", state=1290,
             mhz=MHZ, rom=ROM):
    """A run as tools/speed/calc_speed.sh leaves it: frames 1300-1599 timed, 10 ms each before frame 1450, then 20."""
    run = Path(root) / "runs" / label / scene
    run.mkdir(parents=True)
    (run / "engine").write_text(engine + "\n")
    (run / "args.txt").write_text("\n".join(args) + "\n")
    if state is not None:
        (run / "args_state.txt").write_text("quiet=1\nsavestate=%d:RUN/boot.state\n" % state)
    cycles = [MHZ * 1000 * (10 if f < 1450 else 20) for f in range(1300, 1600)]
    (run / "model.out").write_text("model x\nframes %s\nframe_insns %s\npcs\n"
                                   % (" ".join(map(str, cycles)), " ".join(["1"] * 300)))
    (run / "report.txt").write_text("300 frames measured; host ARM instructions per DS frame: mean 1\n"
                                    "  at %d MHz, CPI 2.58: 1.0 ms per frame (mean)\n" % mhz)
    if build is not None:
        (run / "build").write_text(build + "\n")
    (run / "rom.nds").write_bytes(rom)
    return run


def i_line(frame0, frames, ms, swch=0):
    """An interval line; ms: {bucket: ms a frame}."""
    buckets = " ".join("%7.2f" % ms.get(b, 0.0) for b in proflog.BUCKETS)
    counters = " ".join([str(swch)] + ["0"] * (len(proflog.COUNTERS) - 1))
    wall = int(sum(ms.values()) * frames)
    return f"I {wall:6d} {frame0:7d} {frames:4d} {frames:4d} {frames:4d} {frames:4d}   0  50.0 | {buckets} | {counters} | 0 L1 1"


def game(code="A2DE", name="NEW MARIO", build="abc1234", cpu="FAST (JIT)", r3d="FAST", sound="silent mode (x)",
         mhz=MHZ):
    return [f"==== nds4nspire run: build {build}, 2026-12-18 10:00:00, the time buckets on ====",
            f'H game {code} "{name}" (New Mario), file nsmb.nds.tns, 1 bytes; opened 2026-12-18 10:00:01; build {build}',
            f"H machine: OS 6.2; cpu {mhz} MHz; clock 32768 Hz; switch 500 ns",
            f"H cpu speed: NORMAL, not raised, measured {mhz} MHz; x; timer 1/s, watch 1/s (1 windows)",
            f"H settings: layout L1 swap 0, frameskip auto (max 3), hud 0, sound 0 (none) volume 5, cpu {cpu}, "
            f"3d {r3d}, flags 0x1",
            f"H sound: {sound}",
            "C   wall  frame0 frms drwn  top  bot  3d spd% | ... | ... | n lay snd"]


def test(first=1292, finished=True, cpu=(15.0, 17.0)):
    """A speed test: way 1 from frame FIRST in 100-frame intervals. Only the intervals whole inside the model's frames
    count; with first=1292 those are frames 1392-1491 (cpu[0] + 3 ms of 2d) and 1492-1591 (cpu[1] + 3), each with
    2 ms of presentation and 0.5 ms a frame of bucket switches (1000 switches at 500 ns)."""
    out = ["T speed test: 600 game frames in each of 3 ways, unpaced",
           f"T speed test way 1 (all frames drawn, both screens): from frame {first}"]
    for k in range(6 if finished else 3):
        c = cpu[0] if k < 2 else cpu[1]
        out.append(i_line(first + 100 * k, 100, {"cpu": c, "2d": 3.0, "pres": 2.0}, swch=100000))
    if not finished:
        return out + ["T speed test stopped: a menu opened"]
    return out + ["T way 1: 600 frames, 12000 ms, 20.00 ms per game frame, largest cpu | ... |",
                  f"T speed test way 2 (the layout, 1 frame in 6 drawn): from frame {first + 600}",
                  i_line(first + 600, 600, {"cpu": 5.0}),
                  "T way 2: 600 frames, 3000 ms, 5.00 ms per game frame, largest cpu | ... |"]


class Drift(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def log(self, *parts):
        p = self.root / "log.txt"
        p.write_text("\n".join(line for part in parts for line in part) + "\n")
        return str(p)

    def skip(self, run, log, text):
        with self.assertRaises(drift.Skip) as e:
            drift.compare(str(run), log)
        self.assertIn(text, str(e.exception))

    def test_same_frames_and_only_what_the_model_runs(self):
        run = make_run(self.root)
        a, b, frames, model, calc, build = drift.compare(str(run), self.log(game(), test()))
        self.assertEqual((a, b, frames, build), (1392, 1591, 200, "abc1234"))
        self.assertAlmostEqual(model, (58 * 10 + 142 * 20) / 200)   # the model's frames 1392-1591, not all 300
        self.assertAlmostEqual(calc, (18.0 + 20.0) / 2 - 0.5)       # cpu + 2d, no presentation, less the switches

    def test_report_of_the_other_engine_is_refused(self):
        run = make_run(self.root, engine="noods")
        self.skip(run, self.log(game(), test()), "unmodified NooDS")

    def test_present_model_and_partly_drawn_runs_are_refused(self):
        log = self.log(game(), test())
        self.skip(make_run(self.root, label="a", args=ARGS + ["lcd=device"]), log, "lcd=device")
        self.skip(make_run(self.root, label="b", args=ARGS + ["render=3"]), log, "render=3")
        self.skip(make_run(self.root, label="c", args=ARGS + ["shown=top"]), log, "shown=top")

    def test_another_games_test_is_not_taken(self):
        run = make_run(self.root)
        other = game(code="AMCE", name="MARIOKART")
        self.skip(run, self.log(other, test()), "no run of A2DE")
        # the other game's finished test, then this game left before way 1 ended
        self.skip(run, self.log(other, test(), game(), test(finished=False)), "no speed test with a finished way 1")

    def test_the_newest_test_on_the_models_frames_is_taken(self):
        run = make_run(self.root)
        old, new = test(cpu=(30.0, 30.0)), test()
        self.assertAlmostEqual(drift.compare(str(run), self.log(game(), old, game(), new))[4], 18.5)
        # a later test of the same game on another scene's frames does not hide it
        self.assertAlmostEqual(drift.compare(str(run), self.log(game(), new, game(), test(first=3400)))[4], 18.5)

    def test_an_older_matching_test_is_not_hidden_by_another_build(self):
        run = make_run(self.root)
        log = self.log(game(), test(), game(build="def5678"), test(cpu=(30.0, 30.0)))
        self.assertAlmostEqual(drift.compare(str(run), log)[4], 18.5)
        self.skip(run, self.log(game(build="def5678"), test()), "calculator ran build def5678")

    def test_frames_not_in_common(self):
        self.skip(make_run(self.root), self.log(game(), test(first=1550)), "fewer than 100 frames in common")

    def test_keys_after_the_state_are_refused(self):
        log = self.log(game(), test())
        before = make_run(self.root, label="a", args=ARGS + ["keys=600-1280:a@60/5"])
        self.assertEqual(drift.compare(str(before), log)[2], 200)
        self.skip(make_run(self.root, label="b", args=ARGS + ["keys=600-1280:a,1400-1500:right"]), log,
                  "presses keys in frames 1400-1500")
        # in a file (args=), and a run from boot: every key counts
        keys = self.root / "x.keys"
        keys.write_text("keys=1295:a\n\n")
        self.skip(make_run(self.root, label="c", args=ARGS + ["args=" + str(keys)]), log, "frames 1295-1295")
        booted = [a for a in ARGS if not a.startswith("loadstate=")] + ["keys=5-9:start"]
        self.skip(make_run(self.root, label="d", args=booted, state=None), log, "replays no input")
        # a checkpoint (loadstate=, no args_state.txt): its frame is not known, so a key before the timed frames counts
        self.skip(make_run(self.root, label="e", args=ARGS + ["keys=900-1000:a"], state=None), log,
                  "a checkpoint whose frame is not known")
        self.assertEqual(drift.compare(str(make_run(self.root, label="f", state=None)), log)[2], 200)

    def test_build_clock_and_settings_must_match(self):
        run = make_run(self.root)
        self.skip(run, self.log(game(build="def5678"), test()), "calculator ran build def5678")
        self.skip(run, self.log(game(mhz=432), test()), "432 MHz")
        self.skip(run, self.log(game(cpu="exact"), test()), "CPU mode")
        self.skip(run, self.log(game(r3d="EXACT"), test()), "3D mode")
        self.skip(run, self.log(game(sound="mixing"), test()), "sound")
        self.skip(make_run(self.root, label="old", build=None), self.log(game(), test()), "bench again")
        self.skip(make_run(self.root, label="dirty", build="abc1234+"), self.log(game(build="abc1234+"), test()),
                  "uncommitted changes")
        self.skip(make_run(self.root, label="pre", build="unknown"), self.log(game(build="unknown"), test()),
                  "prebuilt")
        plain = [a for a in ARGS if a.split("=")[0] not in ("jit", "r3d", "spusilent")]   # bench.sh's own arguments
        self.skip(make_run(self.root, label="plain", args=plain), self.log(game(), test()), "CPU mode")

    def main(self, *argv):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            status = drift.main(["base", *argv, "--runs", str(self.root / "runs"),
                                 "--record", str(self.root / "DRIFT.md")])
        return status, out.getvalue()

    def test_rows_and_exit_status(self):
        make_run(self.root)
        make_run(self.root, scene="mkds", engine="noods")
        log = self.log(game(), test())
        status, out = self.main("nsmb-intro=" + log)
        self.assertEqual(status, 0, out)
        self.assertIn("1392-1591", out)
        self.assertIn("-7.6%", out)   # 17.10 against 18.50
        status, out = self.main("nsmb-intro=" + log, "--threshold", "5")
        self.assertEqual(status, 2, out)
        self.assertIn("DRIFT", out)
        status, out = self.main("nsmb-intro=" + log, "mkds=" + log, "--threshold", "5")
        self.assertEqual(status, 1, out)   # a scene with no row is not hidden by another's drift
        self.assertIn("DRIFT", out)
        self.assertIn("mkds             no row", out)
        status, out = self.main("mkds=" + log)
        self.assertEqual(status, 1, out)
        rows = (self.root / "DRIFT.md").read_text().split("\n")
        self.assertEqual(rows[4], "| date | build | label | scene | frames | model ms | calculator ms | error |")
        self.assertEqual([r.split(" | ", 1)[1] for r in rows[6:] if r],
                         ["abc1234 | base | nsmb-intro | 1392-1591 | 17.10 | 18.50 | -7.6% |"] * 3)


if __name__ == "__main__":
    unittest.main()
