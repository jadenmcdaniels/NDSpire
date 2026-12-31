#!/usr/bin/env python3
# Written from scratch for NDSpire (#115) to self-test tools/cc0_audit.py without external reference trees.
"""Unit tests for tools/cc0_audit.py (runs on synthetic snippets, no reference repos needed)."""

import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import cc0_audit  # noqa: E402


REF_SAMPLE = """\
#include <stdint.h>

/* Reference mixer loop */
uint32_t mix_channels(const int16_t *src, int32_t *dst, int count, int gain) {
    uint32_t acc = 0;
    for (int i = 0; i < count; i++) {
        int32_t sample = (int32_t)src[i] * gain;
        sample = (sample + 128) >> 8;
        if (sample > 32767) sample = 32767;
        if (sample < -32768) sample = -32768;
        dst[i] += sample;
        acc ^= (uint32_t)(dst[i] + i * 17);
    }
    return acc;
}
"""

RENAMED_COPY = """\
#include <stdint.h>

uint32_t blend_voices(const int16_t *in_buf, int32_t *out_buf, int len, int vol) {
    uint32_t hash = 0;
    for (int k = 0; k < len; k++) {
        int32_t val = (int32_t)in_buf[k] * vol;
        val = (val + 64) >> 7;
        if (val > 30000) val = 30000;
        if (val < -30000) val = -30000;
        out_buf[k] += val;
        hash ^= (uint32_t)(out_buf[k] + k * 31);
    }
    return hash;
}
"""

INDEPENDENT_CODE = """\
#include <stddef.h>

static int binary_search(const int *arr, size_t n, int key) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (arr[mid] < key) lo = mid + 1;
        else hi = mid;
    }
    return (lo < n && arr[lo] == key) ? (int)lo : -1;
}
"""


class TestCC0Audit(unittest.TestCase):
    def test_exact_and_renamed_and_clean(self):
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            ref = td / "ref_proj"
            tgt = td / "target"
            ref.mkdir()
            tgt.mkdir()

            (ref / "mixer.c").write_text(REF_SAMPLE)
            (tgt / "exact.c").write_text(REF_SAMPLE)
            (tgt / "renamed.c").write_text(RENAMED_COPY)
            (tgt / "clean.c").write_text(INDEPENDENT_CODE)

            raw_idx, norm_idx, ref_files = cc0_audit.build_ref_index([("donor", str(ref))], 20, 28, 4)

            def check(name):
                txt = (tgt / name).read_text()
                rt, nt, tl, _ = cc0_audit.tokenize_source(txt, ".c")
                rm = cc0_audit.match_pass(rt, tl, 20, 4, raw_idx, ref_files, 24, 4)
                nm = cc0_audit.match_pass(nt, tl, 28, 4, norm_idx, ref_files, 36, 4)
                return rm, nm

            rm_exact, nm_exact = check("exact.c")
            self.assertGreaterEqual(len(rm_exact["matched_lines"]), 6)
            self.assertGreaterEqual(len(nm_exact["matched_lines"]), 6)

            rm_ren, nm_ren = check("renamed.c")
            self.assertEqual(rm_ren["matched_lines"], [], "renamed identifiers should not match raw pass")
            self.assertGreaterEqual(len(nm_ren["matched_lines"]), 6, "normalized pass must catch renamed copy")

            rm_clean, nm_clean = check("clean.c")
            self.assertEqual(rm_clean["matched_lines"], [])
            self.assertEqual(nm_clean["matched_lines"], [])

    def test_fail_on_ours_cli(self):
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            ref = td / "ref_proj"
            tgt = td / "target"
            ref.mkdir()
            tgt.mkdir()
            (ref / "mixer.c").write_text(REF_SAMPLE)
            (tgt / "clean.c").write_text(INDEPENDENT_CODE)

            p_ok = subprocess.run(
                [sys.executable, str(ROOT / "tools/cc0_audit.py"), "compare",
                 "--root", str(tgt), "--ref", f"donor={ref}", "--fail-on-ours", "--json"],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(p_ok.returncode, 0, p_ok.stderr)
            self.assertEqual(json.loads(p_ok.stdout)["matches"], [])

            (tgt / "copied.c").write_text(RENAMED_COPY)
            p_bad = subprocess.run(
                [sys.executable, str(ROOT / "tools/cc0_audit.py"), "compare",
                 "--root", str(tgt), "--ref", f"donor={ref}", "--fail-on-ours", "--json"],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(p_bad.returncode, 1)
            data = json.loads(p_bad.stdout)
            self.assertEqual([m["path"] for m in data["matches"]], ["copied.c"])

    def test_comment_scanner(self):
        code = "// clean comment\n/* ported from NooDS gpu_3d */\nint x = 1;\n"
        hits = cc0_audit.scan_comments(code, ".c")
        self.assertEqual(len(hits), 1)
        self.assertEqual(hits[0][0], 2)
        self.assertEqual(hits[0][1].lower(), "noods")

    def test_repo_inventory(self):
        p = subprocess.run(
            [sys.executable, str(ROOT / "tools/cc0_audit.py"), "inventory",
             "--root", str(ROOT), "--json"],
            capture_output=True, text=True, check=True,
        )
        data = json.loads(p.stdout)
        self.assertGreater(data["total_files"], 1000)
        self.assertIn("ours", data["buckets"])
        self.assertIn("noods_core", data["buckets"])
        self.assertIn("noods_in_ours", data["buckets"])


if __name__ == "__main__":
    unittest.main()
