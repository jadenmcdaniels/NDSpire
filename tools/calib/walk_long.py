#!/usr/bin/env python3
"""Report the image-verified Twinleaf out-and-back route from calib/run.sh LABEL walk-long."""
import argparse
from collections import Counter
from itertools import accumulate
from pathlib import Path
import re
from statistics import mean
import sys

import buckets
import walk

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "speed"))
import present_report  # noqa: E402

MHZ = walk.MHZ
HZ = MHZ * 1_000_000
CHECKPOINT = 19049
OPENING = 19123
LAP_TWO = 19636
WALK_END = 20179
STILL_START = 20212
END = 20308  # exclusive
ROUTE = "tools/speed/games/plat-walk-long.keys"
# Top RGB565 hashes at the inspected image samples (approach, legs, turns and standing).
ANCHORS = {
    19059: "647658ac", 19123: "e8d3f3d1", 19155: "523f8a02", 19251: "c00ffc09",
    19347: "802bd951", 19443: "e1870ef5", 19539: "2025c999", 19587: "0f4d08ad",
    19635: "12647a9d", 19683: "fd048dae", 19731: "d44f6596", 19827: "c00ffc09",
    19923: "802bd951", 20019: "e7c552ee", 20115: "1149150e", 20147: "1d60e8e7",
    20179: "36cf369a", 20211: "e3c50134", 20259: "e385bc01", 20307: "1cf9bc93",
}


def whole_seconds(cycles, hz):
    """Count frame completions in adjacent (start, end] bins and the trailing partial bin."""
    seconds, tail = divmod(sum(cycles), hz)
    counts = Counter((end - 1) // hz for end in accumulate(cycles))
    return [counts[i] for i in range(seconds)], (tail / hz, counts[seconds])


def picture_marks(path, first, end):
    frames = {}
    for line in path.read_text().splitlines():
        match = re.fullmatch(r"(\d+) 396 \d+ 1 1 ([0-9a-f]{8}) ([0-9a-f]{64})(?: \d+)?", line)
        if not match:
            raise ValueError("invalid, skipped or undelivered LCD picture")
        frame = int(match[1])
        if frame != first + len(frames):
            raise ValueError("missing, duplicate or unordered LCD picture")
        frames[frame] = match[2], match[3]
    if first + len(frames) != end:
        raise ValueError("incomplete LCD trace")
    return frames


def selected(rows, pics, lo, hi, frontend):
    chosen = walk.select(rows, [(lo, hi)])
    cycles = [r["cycles"] for r in chosen]
    changes, holds = [], []
    for r in chosen:
        f = r["frame"]
        group = changes if pics[f][1] != pics[f - 1][1] else holds
        group.append(r["cycles"])
    raw, adjusted, costs = walk.model_timing(chosen, frontend)
    print(f"frames {lo}–{hi} drawn={len(chosen)}/{len(chosen)} LCD_changes={len(changes)} LCD_holds={len(holds)}")
    print(f"raw={raw:.3f} ms/frame ({1000/raw:.3f} drawn FPS); "
          f"inclusive={adjusted:.3f} ms/frame ({1000/adjusted:.3f} drawn FPS); "
          f"host instructions/frame={mean(r['insns'] for r in chosen):.0f}")
    ordered = sorted(cycles)
    print(f"frame ms (nearest-rank percentiles) min={ordered[0]/(MHZ*1000):.3f} " + " ".join(
        f"{label}={ordered[(len(ordered)*p + 99)//100 - 1]/(MHZ*1000):.3f}"
        for label, p in (("p50", 50), ("p90", 90), ("p95", 95), ("p99", 99), ("max", 100))))
    late = sum(c * present_report.DS_FRAME_DEN > HZ * present_report.DS_FRAME_NUM for c in cycles)
    worst = max(chosen, key=lambda r: r["cycles"])
    largest = sorted(zip(worst["t"], buckets.B), reverse=True)[:3]
    print(f"native frame deadline exceeded={late}/{len(cycles)}; worst frame={worst['frame']} "
          + " ".join(f"{b}={c/(MHZ*1000):.3f} ms" for c, b in largest))
    for label, group in (("LCD change", changes), ("LCD hold", holds)):
        if group:
            print(f"{label} intervals mean={mean(group)/(MHZ*1000):.3f} ms")
    print("mean bucket ms " + " ".join(f"{b}={ms:.3f}" for b, ms in costs.items()))
    print("per-frame counters " + " ".join(f"{k}={mean(r['n'][i] for r in chosen):.2f}"
                                           for i, k in enumerate(("switches", "tasks", "GX_words"))))
    walk.report_model_io(chosen, walk.model_io(chosen))
    return cycles


def contention(model):
    # These plugin totals include work after the last frame mark, unlike the timing distribution.
    print("plugin scope includes post-frame work; fill wait includes LCD wait")
    keys = ("cycles", "imiss", "dmiss", "storemiss", "wbstall", "fillwait")
    counters = dict(zip(model["cycles"][::2], map(int, model["cycles"][1::2])))
    tlb = dict(zip(model["tlb"][1::2], map(int, model["tlb"][2::2])))
    calib = dict(zip(model["calib"][1::2], map(int, model["calib"][2::2])))
    print("  " + " ".join(f"{k}={counters[k]}" for k in keys)
          + f" lcdwait={calib['lcdwait']} tlbstall={tlb['stall']} scatter_stores={model['scatter'][-1]}")
    if model["stale"][1] != "0":
        raise ValueError("nonzero stale JIT fetches")


def report(run, frontend):
    timing = Path(__file__).with_name("stream_timings.txt").read_text().strip()
    if (run / "lcd-timings.txt").read_text().strip() != timing:
        raise ValueError("expected the unmodified stream calibration")
    rows = walk.replay(run, ANCHORS, END - OPENING - 1, route=ROUTE, opening=OPENING)
    pics = picture_marks(run / "model.out.pictures", CHECKPOINT + 1, END)
    # Recheck the original trace against the independent PC replay at every mark,
    # including the loaded checkpoint's warm-up before the timing window.
    pc = {}
    for line in (run / "pc_run.txt").read_text().splitlines():
        match = re.fullmatch(r"frame (\d+) top=([0-9a-f]{8}) bottom=-", line)
        if match and int(match[1]) in pics:
            frame = int(match[1])
            if frame in pc:
                raise ValueError(f"duplicate PC picture at {frame}")
            pc[frame] = match[2]
    if pc != {f: p[0] for f, p in pics.items()}:
        raise ValueError("LCD pictures disagree with the from-boot PC replay")
    present_report.report(run, OPENING, END, 1, MHZ)
    model = {}
    with (run / "model.out").open() as stream:
        for line in stream:
            if line.startswith("pcs"):
                break
            words = line.split()
            if words:
                model[words[0]] = words
    text = (run / "run.txt").read_text()
    pcm = int(re.search(r"^model audio frames=(\d+)$", text, re.M)[1])
    print(f"PC match={len(pics)}/{len(pics)}, timed PCM stereo frames={pcm}")
    print("Walking (warm-up excluded, turns included)")
    cycles = selected(rows, pics, OPENING + 1, WALK_END, frontend)
    counts, (tail, completions) = whole_seconds(cycles, HZ)
    print("drawn completions per full raw modeled second " + " ".join(map(str, counts))
          + f"; trailing {tail:.3f} s={completions}")
    for lo, hi in ((OPENING + 1, LAP_TWO - 1), (LAP_TWO, WALK_END)):
        lap = walk.select(rows, [(lo, hi)])
        io = walk.model_io(lap)
        reads = f", fixture_reads={io['usbrd']}" if io is not None else ""
        raw, inclusive, _ = walk.model_timing(lap, frontend)
        print(f"walking frames {lo}–{hi} raw={1000/raw:.3f} drawn FPS; "
              f"inclusive={1000/inclusive:.3f} drawn FPS{reads}")
    print("Standing after release and settle")
    selected(rows, pics, STILL_START, END - 1, frontend)
    contention(model)
    return pics, pcm


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("log", type=Path, help="Dec 12 archived calculator log for the frontend allowance")
    parser.add_argument("--match", type=Path, help="also report and require identical LCD marks and PCM count")
    args = parser.parse_args()
    try:
        archive = walk.calculator_run(args.log)
        frontend = walk.frontend_allowance(archive)
        walk.report_reference(frontend)
        walk.report_hardware("short-route walking context", walk.intervals(archive, *walk.ARCHIVE_WALK))
        print("Long route model replay")
        evidence = report(args.run, frontend)
        if args.match:
            print("Second long route model replay for LCD and PCM matching")
            if report(args.match, frontend) != evidence:
                raise ValueError("replays differ in LCD marks or PCM counts")
            print("Both replays agree on every LCD mark and the timed PCM count.")
    except (IndexError, KeyError, ValueError, OSError) as e:
        parser.error(str(e))
