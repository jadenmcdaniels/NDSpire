import contextlib
from hashlib import sha256
import io
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch
import wave

import boot


class BootChecks(unittest.TestCase):
    def setUp(self):
        self.run = Path(self.enterContext(tempfile.TemporaryDirectory(dir="build/tmp")))
        self.enterContext(contextlib.redirect_stdout(io.StringIO()))

    def write(self, name, data):
        path = self.run / name
        path.write_text(data)
        return path

    def pictures(self, frames, pc):
        self.write("model.out.pictures", frames)
        return boot.check_lcd(self.run, self.write("pc_run.txt", pc), end=2)

    def test_matching_unavailable_picture_still_fails_delivery(self):
        digest = "a" * 64
        _, missing, mismatches = self.pictures(
            f"0 396 0 1 1 12345678 {digest} 0\n1 396 32768 1 1 - - {boot.HZ}\n",
            "frame 0 top=12345678 bottom=-\nframe 1 top=- bottom=-\n",
        )
        self.assertEqual(missing, [1])
        self.assertEqual(mismatches, [])

    def test_reject_inconsistent_exact_timestamp(self):
        digest = "a" * 64
        with self.assertRaisesRegex(ValueError, "cycle timestamp"):
            self.pictures(
                f"0 396 0 1 1 12345678 {digest} 0\n1 396 32768 1 1 12345678 {digest} 10\n",
                "frame 0 top=12345678 bottom=-\nframe 1 top=12345678 bottom=-\n",
            )

    def test_reject_duplicate_or_truncated_frame_record(self):
        for data in ("0 0\n0 0\n", "0 0\n1 0"):
            path = self.write("model.out.stale", data)
            with self.subTest(data=data), self.assertRaisesRegex(ValueError, "expected ordered frame 1"):
                boot.frame_records(path, r"(\d+) (\d+)", end=2)

    def test_check_full_pcm_bytes_and_timed_total(self):
        payload = b"\0" * 4 + b"\1" * 4
        wav = self.run / "pc.wav"
        with wave.open(str(wav), "wb") as out:
            out.setparams((2, 2, 32728, 0, "NONE", "not compressed"))
            out.writeframes(payload)
        blocks = self.write("pc.blocks", "0 1\n1 1\n")
        first, second = (sha256(payload[i:i + 4]).hexdigest() for i in (0, 4))
        self.write("model.out.pcm", f"0 1 {first}\n1 1 {second}\n")
        self.assertTrue(boot.check_pcm(self.run, blocks, wav, 1, end=2, opening=0))
        self.assertFalse(boot.check_pcm(self.run, blocks, wav, 2, end=2, opening=0))
        self.write("model.out.pcm", f"0 1 {first}\n1 1 {first}\n")
        self.assertFalse(boot.check_pcm(self.run, blocks, wav, 1, end=2, opening=0))
        self.write("pc.blocks", "0 1\n2 1\n")
        with self.assertRaisesRegex(ValueError, "expected ordered frame 1"):
            boot.check_pcm(self.run, blocks, wav, 1, end=2, opening=0)

    def stale(self, total, rows, events, misses):
        self.write("model.out", f"stale {total} dfast_stores 0\n")
        self.write("model.out.stale", rows)
        self.write("model.out.stale-events", events)
        self.write("model.out.misses", "pc imiss dmiss stale\n" + misses)
        return boot.check_stale(self.run, end=2)

    def test_stale_counts_before_and_after_lcd_marks(self):
        self.assertTrue(self.stale(0, "0 0\n1 0\n", "", ""))
        self.assertFalse(self.stale(3, "0 1\n1 2\n", "4294967295 100\n0 100\n1 200\n",
                                    "100 1 0 2\n200 1 0 1\n"))

    def test_reject_inconsistent_stale_telemetry(self):
        with self.assertRaisesRegex(ValueError, "counter disagree at frame 1"):
            self.stale(1, "0 0\n1 0\n", "0 100\n", "100 1 0 1\n")
        with self.assertRaisesRegex(ValueError, "totals disagree"):
            self.stale(0, "0 0\n1 0\n", "1 100\n", "100 1 0 1\n")

    def test_unsupported_build_fails_binding(self):
        with patch("boot.subprocess.check_output", return_value="00000000 T main\n"):
            with self.assertRaisesRegex(ValueError, "unsupported ELF: missing"):
                boot.bind(self.run / "unsupported.elf")

    def setup_files(self, profclock):
        args = [f"{k}={v}" for k, v in {**boot.SETTINGS, **boot.DEVICE, "profclock": profclock}.items()]
        self.write("args.txt", "\n".join(args + ["out=x"]) + "\n")
        self.write("args_pc.txt", "\n".join(f"{k}={v}" for k, v in {**boot.SETTINGS, "hash": "565"}.items()) + "\n")
        (self.run / "lcd-timings.txt").write_bytes(Path(boot.__file__).with_name("stream_timings.txt").read_bytes())

    def test_setup_accepts_each_logger_mode(self):
        for profclock in "012":
            self.setup_files(profclock)
            boot.check_setup(self.run)
        self.setup_files("3")
        with self.assertRaises(ValueError):
            boot.check_setup(self.run)

    def test_rolling_inclusive_allowance(self):
        half_second = boot.HZ // 2
        cycles = [half_second] * 4
        self.assertEqual(boot.min_rolling(cycles), 2)
        self.assertEqual(boot.min_rolling(cycles, allowance=1), 1)


if __name__ == "__main__":
    unittest.main()
