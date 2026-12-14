"""Window and accounting checks for the walking report, without ROMs or external logs."""
from contextlib import redirect_stdout
from hashlib import sha256
import io
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import walk


def calculator_interval(frame0=1, frames=2, wall=100, bucket_ms=0, sound=0, **counters):
    io_counts = dict.fromkeys((*walk.IO_KEYS[:-1], "usbms"), 0)
    io_counts.update(counters)
    return dict(frame0=frame0, frames=frames, drawn=frames, wall=wall, sound=sound,
                ms=dict.fromkeys(walk.buckets.B, bucket_ms), n=io_counts)


def model_row(counters):
    return dict(insns=100, cycles=3960000, n=counters, t=[39600] * len(walk.buckets.B))


class Windows(unittest.TestCase):
    def test_selection(self):
        rows = [{"frame": i, "drawn": 1} for i in range(19092, 19460)]
        self.assertEqual(len(walk.select(rows, walk.LEGS)), 192)
        self.assertEqual(len(walk.select(rows, walk.IDLE)), 84)
        for incomplete in (rows[1:], rows[:1] + rows, list(reversed(rows))):
            with self.assertRaises(ValueError):
                walk.select(incomplete, walk.LEGS)
        rows[0]["drawn"] = 0
        with self.assertRaises(ValueError):
            walk.select(rows, walk.LEGS)

    def test_hardware_accounting(self):
        ivs = [calculator_interval(1, 1, 10, 1), calculator_interval(2, 3, 60, 2)]
        run = dict(intervals=ivs)
        self.assertEqual(walk.intervals(run, 1, 4), ivs)
        with self.assertRaises(ValueError):
            walk.intervals(run, 1, 3)
        values, wall = walk.reference(ivs)
        self.assertEqual(values["cpu"], 1.75)
        self.assertEqual(wall, 17.5)

    def test_inclusive_rate_uses_full_cycles_and_only_missing_frontend_cost(self):
        row = model_row([0, 0, 0])
        raw, inclusive, costs = walk.model_timing([row], {"aud": .12, "pace": .09})
        self.assertEqual(raw, 10.0)
        self.assertAlmostEqual(inclusive, 10.02)
        self.assertEqual(costs["aud"], .10)
        self.assertEqual(costs["pace"], .10)

        ivs = [calculator_interval(18344, 104, 8107)]
        with redirect_stdout(io.StringIO()) as out:
            walk.compare("walking", [row] * 192, ivs, {"aud": .12, "pace": .09})
        self.assertIn("model drawn=192/192", out.getvalue())
        self.assertIn("inclusive=10.02 ms/frame (99.80 drawn FPS)", out.getvalue())
        self.assertIn("historical calculator walking frames=18344-18447 drawn=104/104", out.getvalue())
        self.assertIn("wall=77.95 ms/frame (12.83 drawn FPS), playback muted (snd=0)", out.getvalue())
        self.assertNotIn("delta_vs_archive", out.getvalue())

    def test_logger_off_prices_frontend_from_its_pair(self):
        off = dict(model_row([0, 0, 0]), frame=7, t=[3960000] + [0] * (len(walk.buckets.B) - 1))
        on = dict(model_row([0, 0, 0]), frame=7)
        raw, inclusive, _ = walk.model_timing([off], {"aud": .12, "pace": .09})
        self.assertAlmostEqual(inclusive - raw, .21)   # no frontend buckets of its own: the whole medians
        pair = walk.paired([off], [on])
        self.assertIs(pair[0], on)
        raw, inclusive, costs = walk.model_timing([off], {"aud": .12, "pace": .09}, pair)
        self.assertAlmostEqual(inclusive - raw, .02)   # only the part the buckets-on run lacks
        self.assertEqual(costs["aud"], .10)
        with self.assertRaises(ValueError):
            walk.paired([dict(off, frame=8)], [on])

    def test_io_accounting(self):
        iv = calculator_interval(usbrd=1, usbms=50)
        warm = model_row([1, 2, 3, 4, 0, 0, 0, 0, 0])
        miss = model_row([1, 2, 3, 1, 1, 32, 1, 1, 4096])
        self.assertIsNone(walk.model_io([model_row([1, 2, 3])]))
        self.assertEqual(walk.model_io([warm, miss]), dict(zip(walk.IO_KEYS, [5, 1, 32, 1, 1, 4096])))
        with redirect_stdout(io.StringIO()) as out:
            walk.compare("miss", [warm, miss], [iv], {}, show_io=True)
            walk.compare("warm", [warm], [calculator_interval()], {})
        self.assertNotIn("delta_vs_archive", out.getvalue())
        self.assertIn("page_KiB=32 inflates=1 fixture_reads=1 packed_bytes=4096", out.getvalue())
        self.assertIn("file_model_ms=0.20 decode_model_ms=0.20", out.getvalue())
        self.assertIn("USB_reads=1 USB_ms=50", out.getvalue())

    def test_calibration_requires_warm_muted_archive_and_legacy_model(self):
        row = model_row([0, 0, 0])
        warm = calculator_interval()
        with redirect_stdout(io.StringIO()) as out:
            walk.compare("walking", [row], [warm], {}, calibration=True)
        self.assertIn("historical calibration delta_vs_archive=-80.00%", out.getvalue())
        for iv, sample in ((calculator_interval(sound=1), row),
                           (calculator_interval(usbms=50), row),
                           (calculator_interval(rommis=1), row),
                           (warm, model_row([0] * 9))):
            with self.subTest(iv=iv, sample=sample), redirect_stdout(io.StringIO()) as out:
                with self.assertRaises(ValueError):
                    walk.compare("walking", [sample], [iv], {}, calibration=True)
                self.assertNotIn("delta_vs_archive", out.getvalue())

    def test_reject_wrong_route_or_window_before_reading_trace(self):
        with TemporaryDirectory() as d:
            path = Path(d)
            for route, opening in ((walk.PLAT_ROUTE, 19091), (walk.ROUTE, 19092)):
                (path / "args.txt").write_text(f"args={route}\nmeasure={opening}\n")
                with self.assertRaisesRegex(ValueError, "route or measurement window"):
                    walk.replay(path, {}, 368, route=walk.ROUTE, opening=19091)

    def test_calibration_trace_checks_content_and_route(self):
        with TemporaryDirectory() as d, patch.dict(walk.CALIBRATION_TRACES, {
            walk.ROUTE: sha256(b"model outputrunner trace").hexdigest(),
        }):
            path = Path(d)
            (path / "model.out").write_bytes(b"model output")
            (path / "run.txt").write_bytes(b"runner trace")
            walk.verify_calibration(path, walk.ROUTE)
            with self.assertRaises(ValueError):
                walk.verify_calibration(path, walk.PLAT_ROUTE)
            for name in ("model.out", "run.txt"):
                artifact = path / name
                original = artifact.read_bytes()
                artifact.write_bytes(original + b" changed")
                with self.assertRaises(ValueError):
                    walk.verify_calibration(path, walk.ROUTE)
                artifact.write_bytes(original)


if __name__ == "__main__":
    unittest.main()
