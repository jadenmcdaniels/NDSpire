#!/usr/bin/env python3
"""Report Twinleaf walking and still model samples beside historical calculator context."""
import argparse
from hashlib import sha256
import re
from pathlib import Path
from statistics import median

import buckets

MHZ = 396

# Inclusive, even lengths to balance alternating graphics work. No turns or warm-up.
LEGS = [(19092, 19155), (19172, 19235), (19268, 19331)]
IDLE = [(19376, 19459)]
ROUTE = "tools/speed/games/plat-walk.keys"
PLAT_ROUTE = "tools/speed/games/platinum.keys"
ARCHIVE_WALK = (18344, 18447)
# Original store-stream calibration artifacts (FINDINGS, 76.36 vs 77.95 ms).
# Combined hashes of model.out and run.txt identify the archived runs.
CALIBRATION_TRACES = {
    ROUTE: "264f6f44891e52e51b009a438740d68b0dc5dd68973e2da2f095e8d98d3718be",
    PLAT_ROUTE: "2dd1d403dd971a52264efb355a743c1e71d9dd6962c00421144adbd1997f4edc",
}
# RGB565 anchors from the untimed PC replay of tools/speed/games/plat-walk.keys.
IO_KEYS = ("romrd", "rommis", "romkb", "ndzpg", "usbrd", "packed_bytes")
ANCHORS = {19092: "6de8aadf", 19155: "523f8a02", 19172: "31220546", 19235: "85deb0c3",
           19268: "19f57ac7", 19331: "7b2b1655", 19376: "b9b5757b", 19459: "7d3ab809"}


def select(rows, ranges):
    frames = [i for lo, hi in ranges for i in range(lo, hi + 1)]
    wanted = set(frames)
    result = [r for r in rows if r["frame"] in wanted]
    if [r["frame"] for r in result] != frames or any(r["drawn"] != 1 for r in result):
        raise ValueError("missing, duplicate, out-of-order or skipped model frame")
    return result


def intervals(run, lo, hi):
    rows = [i for i in run["intervals"] if lo <= i["frame0"] <= hi]
    start = lo
    for i in rows:
        if i["frame0"] != start or i["frames"] != i["drawn"]:
            raise ValueError("incomplete calculator window or skipped pictures")
        start += i["frames"]
    if start != hi + 1:
        raise ValueError("use whole calculator intervals")
    return rows


def reference(ivs):
    n = sum(i["frames"] for i in ivs)
    return ({b: sum(i["ms"][b] * i["frames"] for i in ivs) / n for b in buckets.B},
            sum(i["wall"] for i in ivs) / n)


def model_io(rows):
    if any(len(r["n"]) != 3 + len(IO_KEYS) for r in rows):
        return None
    return dict(zip(IO_KEYS, (sum(r["n"][k + 3] for r in rows) for k in range(len(IO_KEYS)))))


def report_calc_io(ivs):
    calc = {key: sum(i["n"][key] for i in ivs) for key in (*IO_KEYS[:-1], "usbms")}
    print(f"  calc I/O n={sum(i['frames'] for i in ivs)} reads={calc['romrd']} misses={calc['rommis']} "
          f"page_KiB={calc['romkb']} inflates={calc['ndzpg']} USB_reads={calc['usbrd']} USB_ms={calc['usbms']}")


def report_model_io(rows, io):
    if io is None:
        print("  model I/O counters unavailable")
        return
    file_ms, decode_ms = (buckets.mean(rows, MHZ, buckets.B.index(b)) * len(rows) for b in ("romf", "ndz"))
    print(f"  model I/O n={len(rows)} reads={io['romrd']} misses={io['rommis']} "
          f"page_KiB={io['romkb']} inflates={io['ndzpg']} fixture_reads={io['usbrd']} "
          f"packed_bytes={io['packed_bytes']} file_model_ms={file_ms:.2f} decode_model_ms={decode_ms:.2f}; "
          "physical USB time unmodeled")


def model_timing(rows, frontend, bucket_rows=None):
    """bucket_rows: the same frames of a run with the buckets on (logger-off runs have none of their own)."""
    raw = sum(r["cycles"] for r in rows) / len(rows) / (MHZ * 1000)
    costs = {b: buckets.mean(bucket_rows or rows, MHZ, k) for k, b in enumerate(buckets.B)}
    # Apply only the missing portion of each frontend bucket.
    allowance = sum(max(0, cost - costs[b]) for b, cost in frontend.items())
    return raw, raw + allowance, costs


def report_hardware(name, ivs):
    _, wall = reference(ivs)
    count = sum(i["frames"] for i in ivs)
    drawn = sum(i["drawn"] for i in ivs)
    first = ivs[0]["frame0"]
    playback = {0: "muted (snd=0)", 1: "active (snd=1)"}
    modes = {i["sound"] for i in ivs}
    sound = playback.get(next(iter(modes)), "unknown") if len(modes) == 1 else "mixed states"
    print(f"  historical calculator {name} frames={first}-{first+count-1} drawn={drawn}/{count} "
          f"wall={wall:.2f} ms/frame ({1000*drawn/count/wall:.2f} drawn FPS), playback {sound}")


def verify_calibration(path, route):
    digest = sha256()
    for name in ("model.out", "run.txt"):
        digest.update((path / name).read_bytes())
    if digest.hexdigest() != CALIBRATION_TRACES[route]:
        raise ValueError("historical calibration requires the original archived stock trace")


def paired(rows, pair):
    """The pair run's rows for the same frames (logger-off: the frontend buckets of the run with them on)."""
    if pair is None:
        return None
    by_frame = {r["frame"]: r for r in pair}
    if any(r["frame"] not in by_frame for r in rows):
        raise ValueError("the pair run lacks measured frames")
    return [by_frame[r["frame"]] for r in rows]


def compare(name, rows, ivs, frontend, *, show_io=False, calibration=False, pair=None):
    raw, total, model = model_timing(rows, frontend, paired(rows, pair))
    ref, wall = reference(ivs)
    insns = sum(r["insns"] for r in rows) / len(rows)
    io = model_io(rows)
    print(f"{name:10} model drawn={len(rows)}/{len(rows)} insns/frame={insns:.0f} "
          f"raw={raw:.2f} ms/frame ({1000/raw:.2f} drawn FPS); "
          f"inclusive={total:.2f} ms/frame ({1000/total:.2f} drawn FPS)")
    report_hardware(name, ivs)
    if calibration:
        # The archived RAM replay calibrated against warm, muted hardware windows.
        storage_work = ("rommis", "romkb", "ndzpg", "usbrd", "usbms")
        if io is not None or any(i["sound"] != 0 or any(i["n"][k] for k in storage_work) for i in ivs):
            raise ValueError("historical calibration requires a legacy RAM trace and warm, muted hardware windows")
        print(f"  historical calibration delta_vs_archive={100*(total/wall-1):+.2f}% (modeled vs measured frame time)")
    if show_io:
        report_calc_io(ivs)
        report_model_io(rows, io)
    return model, ref


def replay(path, anchors, delivered, *, route, opening, verified_pictures=None):
    settings_dict = dict(line.split("=", 1) for line in (path / "args.txt").read_text().splitlines())
    if settings_dict.get("args") != route or settings_dict.get("measure") != str(opening):
        raise ValueError("unexpected replay route or measurement window")
    settings = {f"{k}={v}" for k, v in settings_dict.items()}
    if not all(s in settings for s in ("audio=1", "spusilent=0", "devicehz=396", "render=1", "shown=top", "out565=1",
                                       "sram=2", "slices=1", "jit=1", "r3d=fast", "geomskip=1")):
        raise ValueError("expected the all-drawn 396 MHz active PCM replay")
    if any(s in settings for s in ("loose=0", "gxfast=1")):
        raise ValueError("expected default loose timing")
    text = (path / "run.txt").read_text()
    logger = {"0": "off", "1": "detailed", "2": "gameplay"}.get(settings_dict.get("profclock"))
    if not logger:
        raise ValueError("expected a logger-off, detailed or gameplay model clock")
    model_logger = re.search(r"^model logger=(\w+) profclock=([012])$", text, re.M)
    if model_logger and model_logger.groups() != (logger, settings_dict["profclock"]):
        raise ValueError("recorded model logger disagrees with arguments")
    fixture = re.search(r"^model ROM=(stream|ram) cache=(\d+) KiB save_db=1 save_bytes=(-?\d+) source=usb-fixture$", text, re.M)
    if fixture:
        expected_mode = "stream" if "rom=stream" in settings else "ram"
        if not model_logger or fixture[1] != expected_mode or fixture[2] != "2304" or int(fixture[3]) != 512 * 1024:
            raise ValueError("expected the 2304 KiB fixture and Platinum save DB entry")
    elif "rom=stream" in settings:
        raise ValueError("streamed comparison requires recorded NDZ fixture settings")
    mode = f"NDZ {fixture[1]}, cache={fixture[2]} KiB, save DB" if fixture else "legacy RAM replay"
    print(f"model 396 MHz, active mixer and PCM drain, logger={logger} "
          f"(profclock={settings_dict['profclock']}), {mode}")
    if not re.search(r"hot stretch on: 64 KB .*level 2.*arena on: 76 KB .*level 2", text):
        raise ValueError("expected 64 + 76 KB level 2 SRAM")
    if not re.search(r"model audio frames=[1-9]\d*", text):
        raise ValueError("no PCM output")
    if verified_pictures is None:
        if f"delivered={delivered} " not in (path / "lcd-report.txt").read_text():
            raise ValueError("incomplete LCD verification")
        pics = {int(w[0]): w[5] for w in map(str.split, (path / "model.out.pictures").read_text().splitlines())}
    else:
        pics = verified_pictures
    if any(pics.get(k) != v for k, v in anchors.items()):
        raise ValueError("unexpected route or picture")
    print(path, (path / "lcd-timings.txt").read_text().strip())
    rows = buckets.read_model(path)
    expected_counters = 3 + len(IO_KEYS) if fixture else 3
    if len(rows) != delivered or any(len(r["t"]) != len(buckets.B) or len(r["n"]) != expected_counters for r in rows):
        raise ValueError("incomplete pbucket trace")
    if fixture and fixture[1] == "ram" and any(any(r["n"][3:]) for r in rows):
        raise ValueError("RAM control accessed the streamed backend in measured frames")
    select(rows, [(opening + 1, opening + delivered)])
    samples = {}
    with (path / "model.out").open() as f:
        for line in f:
            key, _, values = line.partition(" ")
            if key in ("frames", "frame_insns"):
                samples[key] = list(map(int, values.split()))
                if len(samples) == 2:
                    break
    if any(len(samples.get(key, ())) != len(rows) or min(samples[key]) <= 0 for key in ("frames", "frame_insns")):
        raise ValueError("cycle or instruction samples do not cover the measured intervals")
    for r, cycles, insns in zip(rows, samples["frames"], samples["frame_insns"]):
        r.update(cycles=cycles, insns=insns, logger=logger)
    return rows


def frontend_allowance(run):
    earlier = [i for i in run["intervals"] if 16500 <= i["frame0"] < 18000 and
               i["frames"] == i["drawn"] and i["sound"] == 0]
    if not earlier:
        raise ValueError("missing earlier frontend intervals")
    return {b: median(i["ms"][b] for i in earlier) for b in ("input", "aud", "pace")}


def calculator_run(log):
    runs = buckets.proflog.read_runs(log)
    if len(runs) < 8 or not all(s in "\n".join(runs[7]["header"]) for s in
                               ("CPUE", "build a5d6423", "not raised", "cpu 396 MHz", "sound: mixing", "setting On 2")):
        raise ValueError("expected the Dec 12 a5d6423 run 8")
    run = runs[7]
    header = "\n".join(run["header"])
    if not all(s in header for s in ("file platinum.ndz", "ROM cache 2304 KB")):
        raise ValueError("expected the calculator NDZ and 2304 KiB cache")
    return run


def report_reference(frontend):
    print("Historical calculator baseline: a5d6423 run 8, 396 MHz, detailed logger, NDZ, "
          "cache=2304 KiB, mixing on")
    print("Inclusive model timing adds earlier muted frontend medians where costs are missing (ms/frame)", frontend)
    print("Physical USB transfers, device playback and resampling are outside the model.")


def report(args):
    run = calculator_run(args.log)
    if args.calibration:
        verify_calibration(args.run, ROUTE)
        if args.plat:
            verify_calibration(args.plat, PLAT_ROUTE)
        print("Historical calibration of similar workloads, with different route and cache histories.")
    rows = replay(args.run, ANCHORS, 368, route=ROUTE, opening=19091)
    pair = None
    if args.pair:
        pair = replay(args.pair, ANCHORS, 368, route=ROUTE, opening=19091)
        if pair[0]["logger"] == "off" or rows[0]["logger"] != "off":
            raise ValueError("--pair: RUN with logger off (PROFCLOCK=0), PAIR with the buckets on (1 or 2)")
        print(f"logger-off frontend buckets from the pair run {args.pair} (logger={pair[0]['logger']})")
    elif rows[0]["logger"] == "off":
        print("logger off without --pair: the inclusive figure adds the whole calculator frontend medians")
    frontend = frontend_allowance(run)
    report_reference(frontend)
    walk = intervals(run, *ARCHIVE_WALK)
    print("Short model walking legs " + ", ".join(f"{lo}-{hi}" for lo, hi in LEGS))
    for name, ranges, ivs in [("left", LEGS[:1], walk[:2]), ("right", LEGS[1:2], walk[2:]),
                              ("left2", LEGS[2:], walk[2:]), ("later legs", LEGS[1:], walk[2:])]:
        compare(name, select(rows, ranges), ivs, frontend, calibration=args.calibration, pair=pair)
    motion = select(rows, LEGS)
    moving = compare("walking", motion, walk, frontend, show_io=True, calibration=args.calibration, pair=pair)
    early = intervals(run, 18120, 18145)
    early_ref, _ = reference(early)
    report_hardware("earlier walking interval", early)
    print(f"  historical file={early_ref['romf']:.2f} ms/frame, inflate={early_ref['ndz']:.2f} ms/frame")
    report_calc_io(early)
    print("Walking counters per frame (model / historical calculator)")
    for k, key in enumerate(("swch", "tasks", "gxin")):
        print(f"{key} {sum(r['n'][k] for r in motion)/len(motion):.1f} / "
              f"{sum(i['n'][key] for i in walk)/sum(i['frames'] for i in walk):.1f}")
    still = intervals(run, 18260, 18343)
    idle = compare("pond", select(rows, IDLE), still, frontend, show_io=True, calibration=args.calibration, pair=pair)
    if args.plat:
        if (args.run / "lcd-timings.txt").read_text().strip() != (args.plat / "lcd-timings.txt").read_text().strip():
            raise ValueError("use the same memory timings for both runs")
        box = replay(args.plat, {19310: "377f4c4f", 19359: "99a36bd2"}, 299, route=PLAT_ROUTE, opening=19060)
        mailbox = select(box, [(19310, 19359)])
        idle = compare("mailbox", mailbox, still, frontend, calibration=args.calibration)
        compare("mailbox2", mailbox, intervals(run, 18520, 18562), frontend, calibration=args.calibration)
    print("Still column uses", "mailbox" if args.plat else "pond")
    print("Model buckets below use raw frame timing. Attribution depends on logger mode, "
          "especially CPU, events and geometry.")
    print("ms/frame  model walk  hist. walk  model still  hist. still")
    for b in buckets.B:
        m, c, s, t = (d[b] for d in (*moving, *idle))
        print(f"{b:7} {m:12.2f} {c:11.2f} {s:12.2f} {t:12.2f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("log", type=Path)
    parser.add_argument("--plat", type=Path, help="standard plat run for the mailbox still control")
    parser.add_argument("--pair", type=Path, help="for a logger-off RUN (PROFCLOCK=0): the same route with the buckets "
                        "on, whose frontend buckets price the inclusive allowance")
    parser.add_argument("--calibration", action="store_true",
                        help="report the original calibration deltas using the archived stock traces")
    try:
        report(parser.parse_args())
    except (ValueError, OSError) as e:
        parser.error(str(e))
