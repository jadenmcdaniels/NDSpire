#!/usr/bin/env python3
# Written from scratch for NDSpire (#115) to classify tracked file origins and measure code similarity against external references.
"""Origin inventory and two-pass similarity audit for NDSpire (#115).

Usage:
  python3 tools/cc0_audit.py inventory [--root DIR] [--verbose] [--comments] [--json]
      How much of the tree is ours, by origin (ORIGIN_RULES below, kept in step with LICENSING.md).
  python3 tools/cc0_audit.py check [--root DIR]
      Needs no reference trees; make docs-check runs it. Exit 1 when a tracked file has no origin rule, or a file
      counted as ours carries somebody else's copyright or licence notice.
  python3 tools/cc0_audit.py compare --ref NAME=DIR [--ref NAME=DIR ...] [--fail-on-ours]
      [--root DIR] [--files PATH ...] [--changed-since REF] [--renamed] [--json]
      Looks for passages of other projects, whose source trees lie outside this repository (issue #115 rule 3):

        D=~/src; python3 tools/cc0_audit.py compare --fail-on-ours --ref noods=$D/NooDS/src \\
            --ref melonds=$D/melonDS/src --ref desmume=$D/desmume --ref seedless=$D/SeedlessDS-Core \\
            --ref gpsp=$D/lr-gpsp-nspire --ref psnes=$D/pocketsnes-nspire --ref ndless=$D/Ndless \\
            [--ref ndscreen=$D/nd-screen-mirror]

Two passes are run against every reference tree:
  1. verbatim - the tokens with comments and includes stripped and the names kept
  2. renamed  - the same with names and literals made equal, so that a copy with other names shows too. In assembler the
                mnemonics are kept, and stretches that are only numbers (tables) are left out.

--fail-on-ours (exit 1) goes by the first pass: a file counted as ours with more verbatim lines than tools/cc0_allow.txt
allows it. That list holds the matches that were looked at and are not copies (hardware tables, type names, interfaces),
each with its reason. The second pass only suggests where to look: short loops of the same shape are common. --renamed
makes --fail-on-ours count it too (for one file: --files PATH).
"""

import argparse
import fnmatch
import hashlib
import json
import os
import re
import subprocess
import sys
from collections import defaultdict
from pathlib import Path

SOURCE_EXTS = {
    ".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inc",
    ".s", ".S", ".py", ".sh", ".mk", ".ld", ".sed", ".awk",
}

C_KEYWORDS = frozenset({
    "alignas", "alignof", "asm", "auto", "bool", "break", "case", "catch",
    "char", "class", "const", "const_cast", "constexpr", "continue", "default",
    "delete", "do", "double", "dynamic_cast", "else", "enum", "explicit",
    "export", "extern", "false", "float", "for", "friend", "goto", "if",
    "inline", "int", "int8_t", "int16_t", "int32_t", "int64_t", "intptr_t",
    "long", "mutable", "namespace", "new", "noexcept", "nullptr", "operator",
    "override", "private", "protected", "public", "register", "reinterpret_cast",
    "restrict", "return", "short", "signed", "size_t", "sizeof", "ssize_t",
    "static", "static_assert", "static_cast", "struct", "switch", "template",
    "this", "throw", "true", "try", "typedef", "typeid", "typename",
    "uint8_t", "uint16_t", "uint32_t", "uint64_t", "uintptr_t", "union",
    "unsigned", "using", "virtual", "void", "volatile", "while",
    "u8", "u16", "u32", "u64", "s8", "s16", "s32", "s64",
    # Python / shell / assembly common keywords
    "def", "elif", "except", "finally", "from", "import", "in", "is", "lambda",
    "None", "not", "or", "and", "pass", "raise", "with", "yield",
    "fi", "then", "done", "esac", "local", "function",
})

# First matching rule wins. Kept in sync with LICENSING.md and issue #115.
ORIGIN_RULES = [
    # Third-party license texts
    ("LICENSE", "license_text", "GPL-3.0 licence text"),
    ("LICENSES/*", "license_text", "Licence texts"),
    ("src/noods/LICENSE", "license_text", "NooDS licence text"),
    ("third_party/nspire-usbms/fatfs/LICENSE.txt", "license_text", "FatFs licence text"),

    # NDSpire-authored files inside src/noods/ (sound driver / own additions)
    ("src/noods/noods_core.cpp", "ours", "NDSpire NooDS wrapper"),
    ("src/noods/rtc_fixed.cpp", "ours", "NDSpire fixed-clock RTC"),
    ("src/noods/devices.h", "ours", "NDSpire device glue header"),
    ("src/noods/nothreads.h", "ours", "NDSpire single-thread shim"),
    ("src/noods/PROVENANCE.md", "ours", "NDSpire provenance note"),
    ("src/noods/core/gpu/exact_div.cpp", "ours", "NDSpire exact divider"),
    ("src/noods/core/gpu/exact_div.h", "ours", "NDSpire exact divider"),
    ("src/noods/core/gpu/gpu_2d_g2d.cpp", "ours", "NDSpire 2D bridge"),
    ("src/noods/core/io/spu_arm.S", "ours", "NDSpire ARM SPU mixer"),
    ("src/noods/core/hle/snd_drv.cpp", "sound_drv", "Sound driver model (#115 part 3) + BIOS tables"),
    ("src/noods/core/hle/snd_drv.h", "sound_drv", "Sound driver model (#115 part 3)"),
    ("src/noods/core/hle/snd_hle.cpp", "sound_drv", "Sound driver HLE (#115 part 3)"),
    ("src/noods/core/hle/snd_hle.h", "sound_drv", "Sound driver HLE (#115 part 3)"),
    ("src/noods/core/hle/snd_shadow.cpp", "sound_drv", "Sound driver shadow (#115 part 3)"),

    ("tests/suites/snd_drv/*", "sound_drv", "Builds pieces of the games' sound driver (#115 part 3)"),

    # DSi-only NooDS files (#115 part 1, difficulty 1)
    ("src/noods/core/memory/sd_mmc.*", "noods_dsi", "NooDS DSi-only SD/MMC"),
    ("src/noods/core/memory/ndma.*", "noods_dsi", "NooDS DSi-only NDMA"),
    ("src/noods/core/io/aes.*", "noods_dsi", "NooDS DSi-only AES"),
    ("src/noods/core/io/i2c.*", "noods_dsi", "NooDS DSi-only I2C"),

    # Remaining NooDS core files (#115 part 1)
    ("src/noods/core/*", "noods_core", "NooDS emulation core"),

    # NDSpire files containing NooDS passages (#115 part 2)
    ("src/video/r3d/r3df_raster.c", "noods_in_ours", "NooDS colour conversion, interpolation and edge trimming"),
    ("src/video/r3d/r3df_walk3.h", "noods_in_ours", "NooDS edge trimming"),
    ("src/video/r3d/r3df_band_body.h", "noods_in_ours", "NooDS edge trimming"),
    ("src/video/geom/geom_kernels.h", "noods_in_ours", "NooDS cross-product passage"),
    ("src/video/geom/geom_v35_fast.cpp", "noods_in_ours", "NooDS vertex-unpack passage"),
    ("src/video/r3d/r3d_raster.c", "noods_in_ours", "NooDS polygon setup/texel passages"),
    ("src/video/r3d/r3d_kernels.h", "noods_in_ours", "NooDS blending/texel passages"),
    ("src/video/r3d/r3d_finish.c", "noods_in_ours", "NooDS blending passages"),
    ("src/video/r3d/r3df_tex.c", "noods_in_ours", "NooDS texture-wrap passages"),
    ("src/video/r3d/r3dx_setup.c", "noods_in_ours", "NooDS setup/wrap passages"),
    ("src/video/r3d/r3df_span.c", "noods_in_ours", "NooDS colour-conversion passages"),
    ("src/video/g2d_bg.c", "noods_in_ours", "NooDS affine BG setup passage"),
    ("src/core/cpu/interp_glue.cpp", "noods_in_ours", "NooDS run loops"),
    ("src/core/cpu/noods_tables.h", "noods_in_ours", "Generated from NooDS decode tables"),
    ("tests/suites/spu_mix/*", "noods_in_ours", "NooDS SPU reference in test"),
    ("tools/r3dbench/r3dbench.c", "noods_in_ours", "NooDS polygon bounds loop"),

    # Other third-party parts (#115 part 3)
    ("third_party/nspire-usbms/fatfs/*", "fatfs", "ChaN FatFs (BSD-style)"),
    ("data/gamedb.bin", "gamedb", "Save-type list from melonDS/SeedlessDS"),
    ("tests/suites/ndz/small.ndz", "gamedb", "Contains gamedb metadata"),
    ("src/core/cpu/thumb2arm.*", "seedlessds", "Ported from SeedlessDS-Core"),
    ("src/core/cpu/analyze.*", "seedlessds", "Ported from SeedlessDS-Core"),
    ("src/core/jit/jit.c", "gpsp_upstream", "Contains gpSP cache-maintenance routine"),
    ("src/rom/inflate.c", "puff_in_ours", "Slow path follows zlib's contrib/puff/puff.c"),
    ("tools/pgo_cc.sh", "pr18_pending", "PR #18 contributor build fix"),
    ("mk/pgo.mk", "pr18_pending", "PR #18 contributor build fix"),
    ("tools/calib/test_pgo.py", "pr18_pending", "PR #18 contributor build fix"),

    # Ours. No rule for everything: a file somewhere new has to be given an origin here (check).
    ("src/app/*", "ours", "Frontend"),
    ("src/common/*", "ours", "Shared helpers"),
    ("src/core/*", "ours", "Block interpreter, JIT, on-chip memory"),
    ("src/core_stub/*", "ours", "Stub core"),
    ("src/fe/*", "ours", "Core interface, runners"),
    ("src/platform/*", "ours", "Platform shims"),
    ("src/prof/*", "ours", "Profiler"),
    ("src/rom/*", "ours", "ROM formats"),
    ("src/video/*", "ours", "Renderers"),
    ("tests/*", "ours", "Tests"),
    ("tools/*", "ours", "Tools"),
    ("mk/*", "ours", "Build"),
    ("ci/*", "ours", "CI"),
    (".github/*", "ours", "CI"),
    ("docs/*", "ours", "Documents"),
    ("pgo/*", "ours", "Profile of our own runs"),
    ("third_party/README.md", "ours", "Notes on the vendored libraries"),
    ("third_party/nspire-usbaudio/*", "ours", "The author's USB audio library"),
    ("third_party/nspire-usbshim/*", "ours", "The author's USB shim"),
    ("third_party/nspire-usbms/*", "ours", "The author's USB storage library"),
    ("Makefile", "ours", "Build"),
    ("README.md", "ours", "Documents"),
    ("LICENSING.md", "ours", "Documents"),
    ("CLAUDE.md", "ours", "Documents"),
    (".gitignore", "ours", "Build"),
    (".gitattributes", "ours", "Build"),
]

UNCLASSIFIED = "unclassified"
ALLOW_FILE = Path(__file__).resolve().parent / "cc0_allow.txt"

# A notice that gives a file to somebody else: a copyright line or the head of a licence. (Files that only talk about
# licences, this one among them, are named in NOTICE_OK.)
NOTICE_RE = re.compile(
    r"copyright\s*(?:\(c\)|\u00a9)?\s*(?:[0-9]{4}|by\b)|SPDX-License-Identifier|GNU (?:Lesser )?General Public License|"
    r"Redistribution and use in source and binary|Permission is hereby granted|SIL Open Font License|"
    r"This software is provided ['\"]as-is['\"]|THE SOFTWARE IS PROVIDED \"AS IS\"|"
    r"Licensed under the (?:Apache|MIT|BSD|GPL|LGPL)|"
    r"(?:^|[/*#]\s*)(?:GPLv[23]|BSD-[23]-Clause|MIT Licen[cs]e)\b",
    re.IGNORECASE,
)
NOTICE_OK = frozenset({
    "LICENSING.md", "README.md", "tools/cc0_audit.py", "tools/test_cc0_audit.py",
})

SOURCE_ATTRIBUTION_RE = re.compile(
    r"\b(NooDS|Hydr8gon|melonDS|DeSmuME|SeedlessDS|DraStic|Exophase|andymcca|"
    r"Cult of GBA|FatFs|Spleen|IBM Plex|ND Screen Mirror|Ndless)\b",
    re.IGNORECASE,
)

# C/C++/asm/python/shell comments & preprocessor include stripping
BLOCK_COMMENT_RE = re.compile(r"/\*.*?\*/", re.DOTALL)
LINE_COMMENT_C_RE = re.compile(r"//[^\n]*")
LINE_COMMENT_HASH_RE = re.compile(r"#[^\n]*")
LINE_COMMENT_ASM_RE = re.compile(r"@[^\n]*")
INCLUDE_LINE_RE = re.compile(r"^\s*#\s*include\b[^\n]*", re.MULTILINE)

TOKEN_RE = re.compile(
    r'"(?:\\.|[^"\\])*"'
    r"|'(?:\\.|[^'\\])*'"
    r"|0[xX][0-9a-fA-F]+[uUlL]*"
    r"|0[bB][01]+[uUlL]*"
    r"|[0-9]+(?:\.[0-9]+)?(?:[eE][+-]?[0-9]+)?[uUlLfF]*"
    r"|[A-Za-z_][A-Za-z0-9_]*"
    r"|<<=|>>=|->|<<|>>|<=|>=|==|!=|&&|\|\||\+\+|--|::"
    r"|[{}()\[\].,;:+\-*/%&|^~!<>?=]"
)


def classify_path(rel_path: str):
    """Return (bucket, reason) for a repository-relative POSIX path."""
    for pattern, bucket, reason in ORIGIN_RULES:
        if fnmatch.fnmatch(rel_path, pattern):
            return bucket, reason
    return UNCLASSIFIED, "no origin rule"


def git_tracked_files(root: Path):
    """Return sorted repo-relative POSIX paths tracked by git, or walk dir if not a git repo."""
    try:
        out = subprocess.check_output(
            ["git", "-C", str(root), "ls-files", "-z"],
            stderr=subprocess.DEVNULL,
        )
        return sorted(p for p in out.decode("utf-8", errors="replace").split("\0") if p)
    except (subprocess.CalledProcessError, FileNotFoundError):
        files = []
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = sorted(d for d in dirnames if d not in {".git", "build", "__pycache__"})
            for name in sorted(filenames):
                full = Path(dirpath) / name
                files.append(full.relative_to(root).as_posix())
        return files


def strip_comments_preserve_lines(text: str, ext: str) -> str:
    """Replace comments and #include lines with spaces, preserving line numbers."""
    def keep_newlines(m):
        return "\n" * m.group(0).count("\n")

    if ext in {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inc", ".ld"}:
        text = INCLUDE_LINE_RE.sub("", text)
        text = BLOCK_COMMENT_RE.sub(keep_newlines, text)
        text = LINE_COMMENT_C_RE.sub("", text)
    elif ext in {".s", ".S"}:
        text = INCLUDE_LINE_RE.sub("", text)
        text = BLOCK_COMMENT_RE.sub(keep_newlines, text)
        text = LINE_COMMENT_C_RE.sub("", text)
        text = LINE_COMMENT_ASM_RE.sub("", text)
    elif ext in {".py", ".sh", ".mk", ".awk"}:
        text = LINE_COMMENT_HASH_RE.sub("", text)
    return text


ASM_EXTS = {".s", ".S"}
ASM_MNEMONIC_RE = re.compile(r"^\s*(?:[A-Za-z_.$][\w.$]*:|\d+:)?\s*(\.?[A-Za-z][\w.]*)")


def tokenize_source(text: str, ext: str):
    """Return (raw_tokens, norm_tokens, token_lines, sig_lines).

    raw_tokens[i] and norm_tokens[i] correspond to 1-based line number token_lines[i].
    sig_lines is the set of 1-based line numbers containing at least one token.
    """
    cleaned = strip_comments_preserve_lines(text, ext)
    raw_tokens = []
    norm_tokens = []
    token_lines = []
    sig_lines = set()

    for lineno, line in enumerate(cleaned.splitlines(), start=1):
        line_tokens = TOKEN_RE.findall(line)
        if not line_tokens:
            continue
        sig_lines.add(lineno)
        keep = None
        if ext in ASM_EXTS:   # without its mnemonics one line of assembler looks like any other
            m = ASM_MNEMONIC_RE.match(line)
            keep = m.group(1).lstrip(".") if m else None
        for tok in line_tokens:
            raw_tokens.append(tok)
            if keep is not None and tok == keep:
                norm_tokens.append(tok.lower())
                token_lines.append(lineno)
                keep = None
                continue
            c0 = tok[0]
            if c0 in {'"', "'"}:
                norm_tokens.append("STR")
            elif c0.isdigit():
                norm_tokens.append("NUM")
            elif (c0.isalpha() or c0 == "_") and tok not in C_KEYWORDS:
                norm_tokens.append("ID")
            else:
                norm_tokens.append(tok)
            token_lines.append(lineno)

    return raw_tokens, norm_tokens, token_lines, sig_lines


def kgram_hashes(tokens, k: int):
    """A 61-bit rolling hash of every run of k tokens."""
    n = len(tokens)
    if n < k:
        return []
    P = (1 << 61) - 1  # (a Mersenne prime)
    B = 1315423911
    tok_ids = {}
    ids = []
    for t in tokens:
        tid = tok_ids.get(t)
        if tid is None:
            # Deterministic across runs (unlike Python's salted hash())
            tid = int.from_bytes(hashlib.blake2b(t.encode("utf-8"), digest_size=8).digest(), "little") & ((1 << 60) - 1)
            tok_ids[t] = tid
        ids.append(tid)

    bk = pow(B, k - 1, P)
    h = 0
    for i in range(k):
        h = (h * B + ids[i]) % P
    out = [h]
    for i in range(k, n):
        h = (h - ids[i - k] * bk) % P
        h = (h * B + ids[i]) % P
        out.append(h)
    return out


def winnow(hashes, window: int):
    """Return list of (pos, hash_val) selected by Schleimer-Wilkerson-Aiken winnowing."""
    n = len(hashes)
    if n == 0:
        return []
    if window <= 1 or n <= window:
        return list(enumerate(hashes))

    selected = []
    min_idx = -1
    min_val = None
    for end in range(window - 1, n):
        start = end - window + 1
        if min_idx < start:
            # Re-scan window, rightmost minimum breaks ties
            min_idx = start
            min_val = hashes[start]
            for j in range(start + 1, end + 1):
                if hashes[j] <= min_val:
                    min_val = hashes[j]
                    min_idx = j
            selected.append((min_idx, min_val))
        else:
            if hashes[end] <= min_val:
                min_val = hashes[end]
                min_idx = end
                selected.append((min_idx, min_val))
    return selected


def scan_comments(text: str, ext: str):
    """Return list of (lineno, keyword, line_snippet) for attribution comments."""
    hits = []
    for lineno, line in enumerate(text.splitlines(), start=1):
        # Quick filter: line should look like it has a comment or markdown/doc note
        if ext in {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx", ".inc", ".ld", ".s", ".S"}:
            if not any(m in line for m in ("//", "/*", "*", "@")):
                continue
        elif ext in {".py", ".sh", ".mk", ".awk"}:
            if "#" not in line:
                continue
        m = SOURCE_ATTRIBUTION_RE.search(line)
        if m:
            hits.append((lineno, m.group(1), line.strip()[:120]))
    return hits


def build_ref_index(ref_dirs, k_raw: int, k_norm: int, win: int):
    """Index all source files in reference directories."""
    raw_idx = defaultdict(list)   # hash -> list of (ref_id, tok_pos)
    norm_idx = defaultdict(list)
    ref_files = []                # ref_id -> (ref_name, rel_path, token_lines)

    for ref_name, ref_path in ref_dirs:
        root = Path(ref_path)
        if not root.is_dir():
            raise FileNotFoundError(f"reference directory not found: {ref_path}")
        raw_seen = defaultdict(int)   # cap per (ref_name, hash) so early repos never starve later ones
        norm_seen = defaultdict(int)
        for dirpath, dirnames, filenames in os.walk(root):
            dirnames[:] = sorted(d for d in dirnames if d not in {".git", "build", "__pycache__"})
            for name in sorted(filenames):
                full = Path(dirpath) / name
                ext = full.suffix
                if ext not in SOURCE_EXTS:
                    continue
                try:
                    text = full.read_text(encoding="utf-8", errors="replace")
                except OSError:
                    continue
                raw_t, norm_t, tlines, _ = tokenize_source(text, ext)
                if len(raw_t) < min(k_raw, k_norm):
                    continue
                ref_id = len(ref_files)
                rel = full.relative_to(root).as_posix()
                ref_files.append((ref_name, rel, tlines))

                for pos, h in winnow(kgram_hashes(raw_t, k_raw), win):
                    if raw_seen[h] < 16:  # cap ultra-common boilerplate hashes within one ref tree
                        raw_seen[h] += 1
                        raw_idx[h].append((ref_id, pos))
                for pos, h in winnow(kgram_hashes(norm_t, k_norm), win):
                    if norm_seen[h] < 16:
                        norm_seen[h] += 1
                        norm_idx[h].append((ref_id, pos))

    return raw_idx, norm_idx, ref_files


def is_table(tokens):
    """Mostly numbers and their separators: a table's shape says nothing about where its numbers are from."""
    plain = sum(1 for t in tokens if t in {"NUM", "STR", ",", "{", "}", "-", "(", ")"})
    return plain >= 0.8 * len(tokens)


def match_pass(tokens, token_lines, k: int, win: int, index, ref_files,
               min_tokens: int, min_lines: int, min_distinct: int = 5, skip_tables: bool = False):
    """Match one token stream against a winnowed k-gram index.

    Returns dict with matched_lines (sorted list), spans (list of (lo, hi)),
    top_refs (list of (ref_name, ref_rel, matched_line_count)).
    """
    n = len(tokens)
    if n < max(k, min_tokens):
        return {"matched_lines": [], "spans": [], "top_refs": []}

    hits_by_ref = defaultdict(list)  # ref_id -> list of (target_pos, ref_pos)
    for pos, h in winnow(kgram_hashes(tokens, k), win):
        entries = index.get(h)
        if not entries:
            continue
        for ref_id, rpos in entries:
            hits_by_ref[ref_id].append((pos, rpos))

    if not hits_by_ref:
        return {"matched_lines": [], "spans": [], "top_refs": []}

    # Merge hits per reference along nearby positions into spans
    all_matched_lines = set()
    ref_line_counts = []

    for ref_id, pairs in hits_by_ref.items():
        pairs.sort()
        intervals = []
        for tpos, _ in pairs:
            lo, hi = tpos, min(n - 1, tpos + k - 1)
            if intervals and lo <= intervals[-1][1] + win + 4:
                intervals[-1][1] = max(intervals[-1][1], hi)
            else:
                intervals.append([lo, hi])

        ref_lines = set()
        for lo, hi in intervals:
            tok_span = hi - lo + 1
            if tok_span < min_tokens:
                continue
            if len(set(tokens[lo:hi + 1])) < min_distinct:
                continue
            if skip_tables and is_table(tokens[lo:hi + 1]):
                continue
            lines_in_span = set(token_lines[lo:hi + 1])
            if len(lines_in_span) < min_lines:
                continue
            ref_lines.update(lines_in_span)

        if ref_lines:
            all_matched_lines.update(ref_lines)
            rname, rrel, _ = ref_files[ref_id]
            ref_line_counts.append((len(ref_lines), rname, rrel))

    ref_line_counts.sort(reverse=True)
    sorted_lines = sorted(all_matched_lines)
    spans = []
    for ln in sorted_lines:
        if spans and ln <= spans[-1][1] + 2:
            spans[-1][1] = ln
        else:
            spans.append([ln, ln])

    return {
        "matched_lines": sorted_lines,
        "spans": [tuple(s) for s in spans],
        "top_refs": [(rname, rrel, cnt) for cnt, rname, rrel in ref_line_counts[:3]],
    }


def load_allowlist(path: Path):
    """{path: (verbatim lines allowed, reason)} from lines of 'PATH LINES REASON...'."""
    allow = {}
    for n, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        f = line.split(None, 2)
        if len(f) != 3 or not f[1].isdigit() or f[0] in allow:
            raise ValueError(f"{path}:{n}: wanted 'PATH LINES REASON', once per path")
        allow[f[0]] = (int(f[1]), f[2])
    return allow


def cmd_check(args):
    root = Path(args.root).resolve()
    files = git_tracked_files(root)
    bad = []
    for rel in files:
        full = root / rel
        if not full.is_file():
            continue
        bucket, _ = classify_path(rel)
        if bucket == UNCLASSIFIED:
            bad.append(f"{rel}: no origin (ORIGIN_RULES in tools/cc0_audit.py, and LICENSING.md if it is not ours)")
        elif bucket == "ours" and rel not in NOTICE_OK:
            data = full.read_bytes()
            if b"\x00" in data[:4096]:
                continue
            for lineno, line in enumerate(data.decode("utf-8", errors="replace").splitlines(), start=1):
                if NOTICE_RE.search(line):
                    bad.append(f"{rel}:{lineno}: counted as ours, but: {line.strip()[:90]}")
                    break
    if ALLOW_FILE.is_file() and root == Path(__file__).resolve().parent.parent:
        for rel in load_allowlist(ALLOW_FILE):
            if not (root / rel).is_file() or classify_path(rel)[0] != "ours":
                bad.append(f"tools/cc0_allow.txt: {rel} is gone or not counted as ours: take its line out")
    for b in bad:
        print(b, file=sys.stderr)
    print(f"cc0_audit check: {len(files)} files, {len(bad)} to settle")
    return 1 if bad else 0


def cmd_inventory(args):
    root = Path(args.root).resolve()
    files = git_tracked_files(root)

    buckets = defaultdict(lambda: {"files": 0, "lines": 0, "sig_lines": 0, "paths": []})
    comment_hits = {}

    for rel in files:
        full = root / rel
        if not full.is_file():
            continue
        bucket, reason = classify_path(rel)
        ext = full.suffix
        try:
            raw_bytes = full.read_bytes()
        except OSError:
            continue
        # Treat files with NUL bytes as binary
        if b"\x00" in raw_bytes[:4096]:
            total_lines = 0
            sig_count = 0
        else:
            text = raw_bytes.decode("utf-8", errors="replace")
            total_lines = text.count("\n") + (1 if text and not text.endswith("\n") else 0)
            if ext in SOURCE_EXTS:
                _, _, _, sig_lines = tokenize_source(text, ext)
                sig_count = len(sig_lines)
                if args.comments and bucket == "ours":
                    chits = scan_comments(text, ext)
                    if chits:
                        comment_hits[rel] = chits
            else:
                sig_count = 0

        b = buckets[bucket]
        b["files"] += 1
        b["lines"] += total_lines
        b["sig_lines"] += sig_count
        if bucket != "ours":
            b["paths"].append({"path": rel, "lines": total_lines, "sig_lines": sig_count, "reason": reason})

    if args.json:
        out = {
            "total_files": len(files),
            "buckets": {k: {fk: fv for fk, fv in v.items() if fk != "paths" or args.verbose}
                        for k, v in sorted(buckets.items())},
        }
        if args.comments:
            out["ours_comment_hits"] = comment_hits
        print(json.dumps(out, indent=2))
        return 0

    print(f"Repository: {root} ({len(files)} tracked files)")
    print(f"{'Bucket':<18} {'Files':>6} {'Lines':>9} {'SigLines':>9}")
    print("-" * 46)
    tot_f = tot_l = tot_s = 0
    for name in sorted(buckets.keys(), key=lambda k: (k != "ours", -buckets[k]["sig_lines"], k)):
        b = buckets[name]
        print(f"{name:<18} {b['files']:>6} {b['lines']:>9} {b['sig_lines']:>9}")
        tot_f += b["files"]
        tot_l += b["lines"]
        tot_s += b["sig_lines"]
    print("-" * 46)
    print(f"{'TOTAL':<18} {tot_f:>6} {tot_l:>9} {tot_s:>9}")
    ours_pct = (100.0 * buckets["ours"]["sig_lines"] / tot_s) if tot_s else 100.0
    print(f"\nClean-bucket share of significant source lines: {ours_pct:.1f}%")

    if args.verbose:
        print("\nNon-clean files:")
        for name, b in sorted(buckets.items()):
            if name == "ours":
                continue
            for item in b["paths"]:
                print(f"  [{name}] {item['path']} ({item['sig_lines']} sig lines) — {item['reason']}")

    if args.comments:
        print(f"\nAttribution-keyword comments in 'ours' files ({len(comment_hits)} files):")
        for rel, hits in sorted(comment_hits.items()):
            for ln, kw, snip in hits[:5]:
                print(f"  {rel}:{ln} [{kw}] {snip}")
            if len(hits) > 5:
                print(f"  {rel}: ... (+{len(hits) - 5} more)")
    return 0


def cmd_compare(args):
    root = Path(args.root).resolve()
    refs = []
    for spec in args.ref:
        if "=" not in spec:
            print(f"error: --ref must be NAME=DIR, got {spec!r}", file=sys.stderr)
            return 2
        name, path = spec.split("=", 1)
        refs.append((name, path))

    raw_idx, norm_idx, ref_files = build_ref_index(refs, args.k_raw, args.k_norm, args.window)

    if args.files:
        targets = sorted(args.files)
    elif args.changed_since:
        out = subprocess.check_output(
            ["git", "-C", str(root), "diff", "--name-only", "--diff-filter=ACMR", args.changed_since],
            text=True,
        )
        targets = sorted(p for p in out.splitlines() if p)
    else:
        targets = git_tracked_files(root)

    allow = load_allowlist(Path(args.allow)) if args.allow else {}
    results = []
    ours_failures = []

    for rel in targets:
        full = root / rel
        if not full.is_file() or full.suffix not in SOURCE_EXTS:
            continue
        try:
            text = full.read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        raw_t, norm_t, tlines, sig_lines = tokenize_source(text, full.suffix)
        if len(raw_t) < min(args.k_raw, args.k_norm) or not sig_lines:
            continue

        raw_m = match_pass(raw_t, tlines, args.k_raw, args.window, raw_idx, ref_files,
                           args.min_raw_tokens, args.min_lines)
        norm_m = match_pass(norm_t, tlines, args.k_norm, args.window, norm_idx, ref_files,
                            args.min_norm_tokens, args.min_lines, skip_tables=True)
        if not raw_m["matched_lines"] and not norm_m["matched_lines"]:
            continue

        bucket, _ = classify_path(rel)
        sig_n = len(sig_lines)
        raw_pct = 100.0 * len(raw_m["matched_lines"]) / sig_n
        norm_pct = 100.0 * len(norm_m["matched_lines"]) / sig_n
        rec = {
            "path": rel,
            "bucket": bucket,
            "sig_lines": sig_n,
            "raw_lines": len(raw_m["matched_lines"]),
            "raw_pct": round(raw_pct, 1),
            "raw_spans": raw_m["spans"],
            "raw_refs": raw_m["top_refs"],
            "norm_lines": len(norm_m["matched_lines"]),
            "norm_pct": round(norm_pct, 1),
            "norm_spans": norm_m["spans"],
            "norm_refs": norm_m["top_refs"],
        }
        allowed, why = allow.get(rel, (0, ""))
        rec["allowed_lines"] = allowed
        results.append(rec)
        if bucket == "ours" and (rec["raw_lines"] > allowed or (args.renamed and rec["norm_lines"])):
            ours_failures.append(rec)

    results.sort(key=lambda r: (-max(r["raw_lines"], r["norm_lines"]), r["path"]))

    if args.json:
        print(json.dumps({"ref_file_count": len(ref_files), "matches": results,
                          "failures": [r["path"] for r in ours_failures]}, indent=2))
    else:
        print(f"Indexed {len(ref_files)} reference files across {len(refs)} tree(s).")
        ours = [r for r in results if r["bucket"] == "ours"]
        print(f"Matched {len(results)} target file(s), {len(ours)} of them counted as ours: "
              f"{sum(1 for r in ours if r['raw_lines'])} with verbatim lines ({len(ours_failures)} to settle), "
              f"the others only of the same shape.\n")
        if results:
            print(f"{'Bucket':<14} {'Raw%':>6} {'Norm%':>6} {'Lines':>6}  {'File':<42} Top match")
            print("-" * 105)
            for r in results:
                top = (r["raw_refs"] or r["norm_refs"])[0]
                top_s = f"{top[0]}:{top[1]} ({top[2]}L)"
                print(f"{r['bucket']:<14} {r['raw_pct']:>5.1f}% {r['norm_pct']:>5.1f}% {r['sig_lines']:>6}  "
                      f"{r['path']:<42} {top_s}")
            for r in ours_failures:
                print(f"\nto settle: {r['path']}: {r['raw_lines']} verbatim lines, {r['allowed_lines']} allowed; "
                      f"at {', '.join(f'{a}-{b}' for a, b in r['raw_spans'][:12])}")

    if args.fail_on_ours and ours_failures:
        return 1
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd")

    p_inv = sub.add_parser("inventory", help="Classify tracked files by origin and summarize progress")
    p_inv.add_argument("--root", default=".", help="Repository root (default: .)")
    p_inv.add_argument("--verbose", "-v", action="store_true", help="List every non-clean file")
    p_inv.add_argument("--comments", action="store_true", help="Scan 'ours' files for donor/reference mentions in comments")
    p_inv.add_argument("--json", action="store_true", help="Emit JSON output")

    p_cmp = sub.add_parser("compare", help="Compare tracked files against external reference trees")
    p_cmp.add_argument("--root", default=".", help="Repository root (default: .)")
    p_cmp.add_argument("--ref", action="append", required=True, metavar="NAME=DIR",
                       help="External reference tree (repeatable)")
    p_cmp.add_argument("--files", nargs="+", help="Restrict comparison to specific repo-relative files")
    p_cmp.add_argument("--changed-since", help="Restrict comparison to files changed since git ref")
    p_cmp.add_argument("--k-raw", type=int, default=18, help="Token k-gram size for raw pass (default: 18)")
    p_cmp.add_argument("--k-norm", type=int, default=24, help="Token k-gram size for normalized pass (default: 24)")
    p_cmp.add_argument("--window", type=int, default=4, help="Winnowing window size (default: 4)")
    p_cmp.add_argument("--min-raw-tokens", type=int, default=20, help="Minimum raw matched tokens per span")
    p_cmp.add_argument("--min-norm-tokens", type=int, default=30, help="Minimum normalized matched tokens per span")
    p_cmp.add_argument("--min-lines", type=int, default=3, help="Minimum matched significant lines per span")
    p_cmp.add_argument("--fail-on-ours", action="store_true",
                       help="Exit 1 if a file counted as ours has more verbatim lines than the allowlist gives it")
    p_cmp.add_argument("--renamed", action="store_true", help="Count matches of the second pass as failures too")
    p_cmp.add_argument("--allow", default=str(ALLOW_FILE), help="The allowlist (default: tools/cc0_allow.txt; '' = none)")
    p_cmp.add_argument("--json", action="store_true", help="Emit JSON output")

    p_chk = sub.add_parser("check", help="Every file has an origin, and none of ours carries another's notice")
    p_chk.add_argument("--root", default=".", help="Repository root (default: .)")

    args = ap.parse_args(argv)
    if args.cmd == "check":
        return cmd_check(args)
    if args.cmd == "compare":
        return cmd_compare(args)
    if args.cmd is None:
        args = p_inv.parse_args([])
    return cmd_inventory(args)


if __name__ == "__main__":
    sys.exit(main())
