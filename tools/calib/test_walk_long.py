"""ROM-free checks for the timed route report."""
from contextlib import redirect_stdout
import io
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

import walk
from walk_long import picture_marks, selected, whole_seconds


class Windows(unittest.TestCase):
    def test_exact_boundary_and_partial_second(self):
        self.assertEqual(whole_seconds([3, 7, 4, 6, 5], 10), ([2, 2], (0.5, 1)))
        self.assertEqual(whole_seconds([2, 8], 10), ([2], (0, 0)))

    def test_long_stall_leaves_whole_seconds_empty(self):
        self.assertEqual(whole_seconds([22, 1, 7], 10), ([0, 0, 3], (0, 0)))

    def test_inclusive_fps_counts_holds_and_slow_frames(self):
        pictures = {2: ("a", "a"), 3: ("a", "a"), 4: ("b", "b")}
        rows = [
            dict(frame=frame, drawn=1, cycles=cycles, insns=100, n=[0] * 3, t=[0] * len(walk.buckets.B))
            for frame, cycles in ((3, 3960000), (4, 35640000))
        ]
        with redirect_stdout(io.StringIO()) as out:
            self.assertEqual(selected(rows, pictures, 3, 4, {"aud": 50}), [3960000, 35640000])
        self.assertIn("drawn=2/2 LCD_changes=1 LCD_holds=1", out.getvalue())
        self.assertIn("raw=50.000 ms/frame (20.000 drawn FPS)", out.getvalue())
        self.assertIn("inclusive=100.000 ms/frame (10.000 drawn FPS)", out.getvalue())


class Delivery(unittest.TestCase):
    def test_reject_missing_skipped_duplicate_wrong_clock_or_divisor(self):
        sha = "a" * 64
        first = f"3 396 0 1 1 12345678 {sha}\n"
        last = f"4 396 1 1 1 12345678 {sha}\n"
        with TemporaryDirectory() as d:
            path = Path(d) / "pictures"
            path.write_text(first + last)
            self.assertEqual(picture_marks(path, 3, 5), dict.fromkeys((3, 4), ("12345678", sha)))
            for bad in ("", last, first + first, last + first, first + "4 396 1 0 1 - -\n",
                        first + last.replace("396", "432"), first + last.replace("1 1 123", "1 2 123")):
                with self.subTest(trace=bad), self.assertRaises(ValueError):
                    path.write_text(bad)
                    picture_marks(path, 3, 5)


if __name__ == "__main__":
    unittest.main()
