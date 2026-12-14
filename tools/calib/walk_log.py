#!/usr/bin/env python3
"""Compare a supplied NDSpire game log with the verified short 396 MHz walking replay."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
from statistics import mean

import walk

proflog = walk.buckets.proflog
# Medians from the archived muted control intervals, FINDINGS "Twinleaf walking validation".
FRONTEND = {"input": .49, "aud": .12, "pace": 1.02}
TARGET_FPS = 60
STORAGE = ("rommis", "romkb", "ndzpg", "usbrd", "usbms")
SOUND_GATE = {0: "muted", 1: "enabled"}


def frame_range(text):
    match = re.fullmatch(r"(\d+)-(\d+)", text)
    if match and int(match[1]) <= int(match[2]):
        return int(match[1]), int(match[2])
    raise argparse.ArgumentTypeError("expected inclusive first-last frame numbers")


def span(iv):
    return iv["frame0"], iv["frame0"] + iv["frames"] - 1


def extent(iv):
    return "%d-%d" % span(iv)


def window(intervals, lo, hi):
    whole, partial = [], []
    for iv in intervals:
        start, end = span(iv)
        if lo <= start and end <= hi:
            whole.append(iv)
        elif start <= hi and end >= lo:
            partial.append(iv)
    # Keep log order to detect reset, rewind, overlap or gaps.
    start = lo
    complete = not partial
    for iv in whole:
        first, last = span(iv)
        complete &= first == start
        start = last + 1
    return whole, partial, complete and start == hi + 1


def header(run, prefix):
    return next((line.removeprefix(prefix) for line in run["header"] if line.startswith(prefix)), "")


def number(pattern, line):
    match = re.search(pattern, line)
    return int(match[1]) if match else 0


def open_clock(run):
    machine = header(run, "H machine: ")
    speed = header(run, "H cpu speed: ")
    real_timer = (bool(re.search(r"\bCX II\b.*\btimer mode [12]\b", machine))
                  and number(r"; clock (\d+) Hz", machine) > 0)
    measured = number(r"\bmeasured (\d+) MHz", speed)
    realtime = number(r"\breal-time clock (\d+) MHz", speed)
    if measured and realtime and measured != realtime:
        return 0, "conflicting game-open readings", real_timer
    if measured or realtime:
        return measured or realtime, "game-open reading", real_timer
    startup = number(r"; cpu (\d+) MHz", machine)
    if startup and (not speed or ", not raised," in speed):
        return startup, "startup reading (game-open measurement unavailable)", real_timer
    return 0, "unknown at game open", real_timer


def report_pauses(run, ivs, lo, hi):
    pauses = []
    menus = [m for m in run["menus"] if lo <= m["frame"] <= hi]
    if menus:
        pauses.append("menu boundary in requested window")
        for m in menus:
            print(f"  menu after frame {m['frame']}: {m['ms']} ms outside interval wall")
    states = [s for s in run["states"] if s["frame"] is None or lo <= s["frame"] <= hi]
    if states:
        pauses.append("state operation in window or without frame anchor")
        proflog.print_states(states, None, None)
    if run["tests"]:
        pauses.append("speed-test records in run; inspect with proflog")
    if ivs:
        peak = max(ivs, key=lambda i: i["ms"]["input"])
        input_ms = peak["ms"]["input"]
        print(f"  peak interval input {input_ms:.2f} ms/frame at {extent(peak)}")
        if input_ms > 1000 / TARGET_FPS:
            pauses.append("input exceeded the frame budget; see state records for any attribution")
        if any(i["ms"]["menu"] > 0 for i in ivs):
            pauses.append("menu bucket time in sampled intervals")
    return pauses


def report_calc(run, frames, evidence):
    game = header(run, "H game ")
    speed = header(run, "H cpu speed: ")
    mixing = header(run, "H sound: ")
    mhz, clock_source, real_timer = open_clock(run)
    build_match = re.search(r"; build (\S+)$", game)
    build = build_match[1] if build_match else "unknown"
    print(f"Calculator {game}")
    print(f"  clock {str(mhz) + ' MHz' if mhz else 'unknown'}, {clock_source}; "
          f"{'CX II wall timer' if real_timer else 'real CX II wall timer unverified'}")
    if speed:
        print("  clock header " + speed)
    print("  motion evidence " + (evidence or "unverified; no position or movement samples in the log"))
    if not run["intervals"]:
        print("  no complete parsed intervals; hardware comparison unavailable")
        return build, ["no parsed intervals"], ("", 0)
    lo, hi = frames or (min(i["frame0"] for i in run["intervals"]),
                        max(span(i)[1] for i in run["intervals"]))
    ivs, partial, complete = window(run["intervals"], lo, hi)
    print(f"  requested frames {lo}-{hi}; sampled {len(ivs)} whole intervals"
          + (f" from {span(ivs[0])[0]} through {span(ivs[-1])[1]} in log order" if ivs else ""))
    if partial:
        print("  excluded boundary intervals " + ", ".join(map(extent, partial)))

    issues = []
    if not complete:
        issues.append("requested window lacks exact contiguous coverage")
    if proflog.check([dict(run, intervals=ivs)]):
        issues.append("log failed proflog validation")
    pauses = report_pauses(run, ivs, lo, hi)
    issues.extend(pauses)
    modes = {i["sound"] for i in ivs}
    sounds = ", ".join(f"snd={v} ({SOUND_GATE.get(v, 'unknown')})" for v in sorted(modes)) or "no samples"
    print(f"  audio at open {mixing or 'unknown'}; interval-end playback gate {sounds}")
    if ivs:
        count = sum(i["frames"] for i in ivs)
        drawn = sum(i["drawn"] for i in ivs)
        wall = sum(i["wall"] for i in ivs)
        skips = sorted({i["skip"] for i in ivs})
        print(f"  {drawn}/{count} drawn, n={skips}, {wall} ms interval wall")
        if wall:
            print(f"  observed {wall/count:.2f} ms/game frame, {1000*count/wall:.2f} game FPS, "
                  f"{1000*drawn/wall:.2f} drawn FPS")
        timing_errors = []
        if not real_timer or not all(i["wall"] for i in ivs):
            timing_errors.append("CX II interval wall timing unverified")
        if drawn != count:
            timing_errors.append("skipped or undelivered draws")
        if not issues and not timing_errors:
            print(f"  requested sample fully drawn at {1000*drawn/wall:.2f} FPS "
                  "(logged presentations, including repeated game pixels)")
        issues.extend(timing_errors)
        walk.report_calc_io(ivs)
        costs, _ = walk.reference(ivs)
        print(f"  hardware ROM file={costs['romf']:.2f} ms/frame, inflate={costs['ndz']:.2f} ms/frame")
        if any(i["n"][k] for i in ivs for k in STORAGE):
            issues.append("ROM miss/decode/USB work in sampled hardware wall; physical USB wait unmodeled")
    if not game.startswith("CPUE "):
        issues.append("game differs from the Platinum walking replay")
    if mhz != walk.MHZ:
        issues.append(f"hardware clock differs or is unknown for {walk.MHZ} MHz comparison")
    if mixing != "mixing" or modes != {1}:
        issues.append("hardware did not report both mixing at open and an enabled playback gate in every sample")
    settings = header(run, "H settings: ")
    sram = header(run, "H on-chip memory: ")
    if (not all(v in settings for v in ("layout L1 swap 0,", "cpu FAST (JIT),", "3d FAST,"))
            or {i["layout"] for i in ivs} != {"L1"} or not sram.startswith("setting On 2,")):
        issues.append("hardware layout, JIT, fast 3D or On 2 differs or is unverified")
    cache = number(r"ROM cache (\d+) KB", header(run, "H memory: "))
    rom = re.search(r", file (.+), \d+ bytes;", game)
    file = rom[1] if rom else ""
    print(f"  storage {file or 'unknown'}, ROM cache {cache or 'unknown'} KiB; "
          f"SRAM {sram.split(',')[0] or 'unknown'}")
    if not evidence:
        issues.append("hardware walking is unverified")
    return build, issues, (file, cache)


def report(args):
    runs = proflog.read_runs(args.log)
    index = args.run if args.run is not None else len(runs)
    if not 1 <= index <= len(runs):
        raise ValueError(f"game run {index} outside log ({len(runs)} game runs)")
    if args.walking_evidence and args.frames is None:
        raise ValueError("--walking-evidence requires an explicit --frames window")
    print(f"Log {args.log}, game run {index}/{len(runs)}")
    build, issues, (file, cache) = report_calc(runs[index - 1], args.frames, args.walking_evidence)

    print(f"Walking model {args.model}, source build {args.model_build or 'unrecorded'}")
    elf = args.model / "game_test"
    if elf.is_file():
        with elf.open("rb") as f:
            print("  archived ELF SHA-256 " + sha256(f.read()).hexdigest())
    rows = walk.replay(args.model, walk.ANCHORS, 368, route=walk.ROUTE, opening=19091)
    legs = walk.select(rows, walk.LEGS)
    raw, inclusive, _ = walk.model_timing(legs, FRONTEND)
    print("  sampled legs " + ", ".join("%d-%d" % r for r in walk.LEGS)
          + f"; {len(legs)}/{len(legs)} drawn, {mean(r['insns'] for r in legs):.0f} instructions/frame")
    print(f"  raw {raw:.2f} ms/frame ({1000/raw:.2f} drawn FPS); inclusive {inclusive:.2f} ms/frame "
          f"({1000/inclusive:.2f} drawn FPS); 60 FPS budget {1000/TARGET_FPS:.2f} ms/frame")
    print(f"  inclusive uses the archived frontend floors {FRONTEND} ms/frame; "
          "device playback and physical USB wait are outside the model")
    model_io = walk.model_io(legs)
    walk.report_model_io(legs, model_io)
    settings = (args.model / "args.txt").read_text().splitlines()
    if "rom=stream" not in settings or not file.lower().endswith((".ndz", ".ndz.tns")) or cache != 2304:
        issues.append("model and hardware streamed NDZ/cache settings differ or are unverified")

    print("Comparison scope")
    if not args.model_build or args.model_build == "unknown" or build == "unknown":
        issues.append("build match unverified")
    elif args.model_build != build:
        issues.append(f"build mismatch (model {args.model_build}, hardware {build})")
    for issue in issues:
        print("  - " + issue)
    print("  - Replay and hardware have independent input, frame and cache histories. "
          "Clock is from headers, and playback gate and layout are interval-end snapshots.")
    print("  - Rates describe the listed samples. For the original verified archive delta, use walk.py --calibration.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path, help="existing tools/calib/run.sh LABEL walk artifacts")
    parser.add_argument("log", type=Path)
    parser.add_argument("--run", type=int, help="1-based game run as in proflog (default last)")
    parser.add_argument("--frames", type=frame_range, help="inclusive hardware frame range (default recorded run)")
    parser.add_argument("--walking-evidence", help="reference to an independent observation for --frames")
    parser.add_argument("--model-build", help="source build from model artifact provenance, if known")
    try:
        report(parser.parse_args())
    except (ValueError, OSError) as exc:
        parser.error(str(exc))
