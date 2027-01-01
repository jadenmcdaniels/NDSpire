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

            # (src/rom/ counts as ours; a path without an origin rule does not)
            (tgt / "src/rom").mkdir(parents=True)
            copied = tgt / "src/rom/copied.c"

            def compare(*extra):
                p = subprocess.run(
                    [sys.executable, str(ROOT / "tools/cc0_audit.py"), "compare",
                     "--root", str(tgt), "--ref", f"donor={ref}", "--fail-on-ours", "--json", *extra],
                    capture_output=True, text=True, check=False,
                )
                self.assertIn(p.returncode, (0, 1), p.stderr)
                return p.returncode, json.loads(p.stdout)

            # a renamed copy is shown, and fails only when asked for
            copied.write_text(RENAMED_COPY)
            code, data = compare()
            self.assertEqual((code, data["failures"]), (0, []))
            self.assertEqual([m["path"] for m in data["matches"]], ["src/rom/copied.c"])
            code, data = compare("--renamed")
            self.assertEqual((code, data["failures"]), (1, ["src/rom/copied.c"]))

            # a verbatim one fails, unless the allowlist gives the file that many lines
            copied.write_text(REF_SAMPLE)
            code, data = compare()
            self.assertEqual((code, data["failures"]), (1, ["src/rom/copied.c"]))
            lines = data["matches"][0]["raw_lines"]
            allow = td / "allow.txt"
            allow.write_text(f"# why\n\nsrc/rom/copied.c {lines} looked at\n")
            self.assertEqual(compare("--allow", str(allow))[0], 0)
            allow.write_text(f"src/rom/copied.c {lines - 1} looked at\n")
            self.assertEqual(compare("--allow", str(allow))[0], 1)

    def test_allowlist_format(self):
        with tempfile.TemporaryDirectory() as td:
            f = Path(td) / "allow.txt"
            for bad in ("src/a.c 3\n", "src/a.c many because\n", "src/a.c 1 x\nsrc/a.c 2 y\n"):
                f.write_text(bad)
                with self.assertRaises(ValueError):
                    cc0_audit.load_allowlist(f)
        for rel, (lines, reason) in cc0_audit.load_allowlist(cc0_audit.ALLOW_FILE).items():
            self.assertTrue(lines and reason, rel)

    def test_check(self):
        def check(files):
            with tempfile.TemporaryDirectory() as td:
                for rel, text in files.items():
                    (Path(td) / rel).parent.mkdir(parents=True, exist_ok=True)
                    (Path(td) / rel).write_text(text)
                p = subprocess.run([sys.executable, str(ROOT / "tools/cc0_audit.py"), "check", "--root", td],
                                   capture_output=True, text=True, check=False)
                return p.returncode, p.stderr
        self.assertEqual(check({"src/app/a.c": INDEPENDENT_CODE})[0], 0)
        code, err = check({"vendor/a.c": INDEPENDENT_CODE})
        self.assertEqual(code, 1)
        self.assertIn("vendor/a.c: no origin", err)
        code, err = check({"tests/oracle/x.cpp": "/*\n    Copyright 2016-2025 melonDS team\n*/\n"})   # the oracle put back
        self.assertEqual(code, 1)
        self.assertIn("tests/oracle/x.cpp:2", err)
        self.assertEqual(check({"src/noods/core/x.cpp": "/* Copyright 2019-2026 Hydr8gon */\n"})[0], 0)
        for notice in ("/* BSD-2-Clause */\n", "/* MIT License */\n", "/* GPLv3 */\n",
                       "/* This software is provided 'as-is' */\n"):
            self.assertEqual(check({"src/app/n.c": notice})[0], 1, notice)

    def test_inc_and_per_ref_bucket_cap(self):
        with tempfile.TemporaryDirectory() as td:
            td = Path(td)
            ref1, ref2, tgt = td / "ref1", td / "ref2", td / "tgt"
            for d in (ref1, ref2, tgt / "src/video"):
                d.mkdir(parents=True)
            # 20 copies in ref1 must not starve ref2's match on the same snippet
            for i in range(20):
                (ref1 / f"dup{i}.c").write_text(REF_SAMPLE)
            (ref2 / "late.c").write_text(REF_SAMPLE)
            (tgt / "src/video/copied.inc").write_text(REF_SAMPLE)
            p = subprocess.run(
                [sys.executable, str(ROOT / "tools/cc0_audit.py"), "compare",
                 "--root", str(tgt), "--ref", f"early={ref1}", "--ref", f"late={ref2}",
                 "--fail-on-ours", "--json"],
                capture_output=True, text=True, check=False,
            )
            self.assertEqual(p.returncode, 1, p.stderr)
            data = json.loads(p.stdout)
            self.assertEqual(data["failures"], ["src/video/copied.inc"])
            top_names = {r[0] for r in data["matches"][0]["raw_refs"]}
            self.assertIn("late", top_names)

    def test_assembler_and_tables(self):
        asm = "start:\n    ldr r0, [r1, #4]\n    add r0, r0, #1   @ one more\n"
        _, norm, _, _ = cc0_audit.tokenize_source(asm, ".S")
        self.assertIn("ldr", norm)
        self.assertIn("add", norm)
        self.assertNotIn("r0", norm)
        table = "static const int t[] = { " + ", ".join(map(str, range(40))) + " };"
        _, norm, _, _ = cc0_audit.tokenize_source(table, ".c")
        self.assertTrue(cc0_audit.is_table(norm))
        _, norm, _, _ = cc0_audit.tokenize_source(INDEPENDENT_CODE, ".c")
        self.assertFalse(cc0_audit.is_table(norm))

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
