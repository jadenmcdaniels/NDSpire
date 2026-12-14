#!/usr/bin/env python3
"""Report model frame rates, LCD delivery and optional per-frame deadlines over matched endpoints."""
import argparse
from pathlib import Path
import re
import subprocess
import sys


def check_model_timings(run, world=False):
    canonical = Path(__file__).with_name("present_timings.txt").read_text().strip()
    if (run / "lcd-timings.txt").read_text().strip() != canonical:
        raise ValueError("unsupported World ARM926 memory timing options" if world else "unsupported ARM926 memory timing options")
    with (run / "model.out").open() as stream:
        model, _, state, fast = [stream.readline().strip() for _ in range(4)]
    count = r"[1-9]\d*" if world else r"\d+"
    stores = "0" if world else r"\d+"
    if (model != "model fill 118 write 6 word 6 writeback 60 repl 0 ibase 0 imap 0"
        or not re.fullmatch(rf"stale 0 dfast_stores {stores} mcr 0 dfill 29 dwt 1", state)
        or not re.fullmatch(rf"fast fill 34 ifills {count} dfills {count} marks {count}", fast)):
        fixture = "World fixture" if world else "calibrated fixture"
        raise ValueError(f"effective ARM926 cache/SRAM calibration or mapping differs from the {fixture}")
    return canonical


def check_world_settings(run, divisor, mhz):
    canonical = check_model_timings(run, world=True)
    # The recorder can be opened by absolute or relative path. Use its original
    # run prefix to check that both processes refer to the same boot state.
    arm_args = (run / "args.txt").read_text().splitlines()
    outputs = [Path(line[4:]) for line in arm_args if line.startswith("out=")]
    if len(outputs) != 1 or outputs[0].name != "arm":
        raise ValueError("missing World ARM output location")
    prefix = outputs[0].parent
    core = {"args": "tools/speed/games/nsmb.keys", "r3d": "fast", "shown": "top", "render": "1",
            "slices": "1", "jit": "1", "geomskip": "1", "spusilent": "1", "out565": "1", "sram": "2"}
    options = {"args_state.txt": {**core, "quiet": "1", "savestate": f"3330:{prefix}/boot.state"},
               "args_pc.txt": {**core, "measure": "3400", "hash": "565", "quiet": "0", "out": f"{prefix}/pc"},
               "args.txt": {**core, "render": str(divisor) if divisor else "auto", "measure": "3400",
                            "loadstate": f"{prefix}/boot.state", "lcd": "device", "devicehz": str(mhz),
                            "quiet": "0", "out": f"{prefix}/arm"}}
    for name, expected in options.items():
        lines = (run / name).read_text().splitlines()
        if sorted(lines) != sorted(f"{k}={v}" for k, v in expected.items()):
            raise ValueError(f"unsupported World setup in {name}")
    return canonical


def check_exact_inputs(run, first, divisor, mhz):
    def options(filename):
        parsed = {}
        for line in (run / filename).read_text().splitlines():
            key, sep, value = line.partition("=")
            if not sep or key in parsed:
                raise ValueError(f"invalid or duplicate option in {filename}: {key}")
            parsed[key] = value
        return parsed

    arm, pc = options("args.txt"), options("args_pc.txt")
    common = {"measure": str(first), "shown": "top", "out565": "1"}
    for opts, expected in ((arm, {**common, "lcd": "device", "devicehz": str(mhz),
                                  "render": str(divisor) if divisor else "auto"}),
                           (pc, {**common, "render": "1", "hash": "565"})):
        if any(opts.get(k) != v for k, v in expected.items()):
            raise ValueError("exact-60 requires a matched window and an all-draw RGB565 PC reference")
    if {"lcd", "devicehz", "loadstate", "savestate"} & pc.keys():
        raise ValueError("the all-draw PC reference must run independently from boot")
    separate = {"lcd", "devicehz", "loadstate", "render", "hash", "out", "quiet"}
    if {k: v for k, v in pc.items() if k not in separate} != {k: v for k, v in arm.items() if k not in separate}:
        raise ValueError("ARM and PC reference replay options differ")

    check_model_timings(run)
    root = Path(__file__).resolve().parents[2]
    checker = Path("build/present-model/check-pacer")
    trace = (run / "model.out.pictures").resolve()
    for cmd in (["make", "-s", str(checker)], [str(checker), str(trace), str(divisor)]):
        proc = subprocess.run(cmd, cwd=root, capture_output=True, text=True)
        if proc.returncode:
            raise ValueError("independent draw cadence check failed: " + (proc.stderr or proc.stdout).strip())


def max_gap(events, times):
    # Include the opening and closing boundaries so a leading/trailing run of
    # holds, or a fully static window, has a measurable gap within this trace.
    endpoints = [0, *events, len(times) - 1]
    pairs = list(zip(endpoints, endpoints[1:]))
    return max(b - a for a, b in pairs), max(times[b] - times[a] for a, b in pairs)


def lcd_clock(frames, stamps, hz):
    ticks = [stamps[f][0] for f in frames]
    raw = [stamps[f][1] for f in frames]
    precise = raw[0] is not None
    if any(t >= 2**32 for t in ticks) or any((r is not None) != precise for r in raw):
        raise ValueError("inconsistent LCD timestamp format")
    times = [0]
    for i, (a, b) in enumerate(zip(ticks, ticks[1:])):
        ticks_elapsed = (b - a) % 2**32
        if ticks_elapsed >= 2**31:
            raise ValueError("LCD timestamps out of order")
        if precise:
            if raw[i + 1] <= raw[i] or (raw[i + 1] * 32768 // hz) % 2**32 != b:
                raise ValueError("invalid LCD cycle timestamp")
            times.append(raw[i + 1] - raw[0])
        else:
            times.append(times[-1] + ticks_elapsed)
    if precise and (raw[0] * 32768 // hz) % 2**32 != ticks[0]:
        raise ValueError("invalid opening LCD cycle timestamp")

    return times, precise


# One DS frame is 6 * 355 * 263 = 560,190 periods of the 33,513,982 Hz system clock: 59.8261 frames a second. "60 FPS"
# for a DS game means that rate, full speed (2026-12-05); a literal 60.000 would run the game 0.29% fast.
DS_FRAME_NUM, DS_FRAME_DEN = 6 * 355 * 263, 33_513_982


def full_speed_budgets(hz, intervals):
    """(per interval, whole window) in cycles. The pacer's clock is 32,768 Hz and one frame is 547.72 ticks, so paced
    frames are released 547 or 548 ticks apart: an interval is on time up to 548 ticks plus one tick of clock
    granularity; the window as a whole may not run behind the DS's own clock by more than two ticks."""
    period_ticks = -(-32768 * DS_FRAME_NUM // DS_FRAME_DEN)
    window = -(-intervals * hz * DS_FRAME_NUM // DS_FRAME_DEN) + 2 * hz // 32768
    return (period_ticks + 1) * hz // 32768, window


def exact_report(first, end, mhz, records, pc, cycles, stamps, full_speed=False):
    hz = mhz * 1_000_000
    budget, window = full_speed_budgets(hz, len(cycles)) if full_speed else (hz // 60, None)
    times, precise = lcd_clock(range(first, end), stamps, hz)

    # An archived tick is the floor of the timestamp in 1/32768 s units.
    # A delta of d ticks is strictly between d-1 and d+1 ticks in real time.
    def cycle_bounds(delta):
        if precise:
            return delta, delta
        return max(0, (delta - 1) * hz // 32768 + 1), ((delta + 1) * hz - 1) // 32768

    delivered, source_changes, displayed_changes = [], [], []
    late = uncertain = 0
    missing_changes = extra_changes = wrong_visible = 0
    native_holds_delivered = returning = 0
    seen_source = {pc[first]}
    prior = next((r for f, r in reversed(records.items()) if f <= first and r[1] != "-"), None)
    opening = records[first][1] != "-"
    worst_i = max(range(len(cycles)), key=cycles.__getitem__)
    for i, frame in enumerate(range(first + 1, end), 1):
        pixel, sha = records[frame]
        changed = sha != "-" and prior is not None and sha != prior[1]
        wanted = pc[frame] != pc[frame - 1]
        if wanted:
            source_changes.append(i)
            returning += pc[frame] in seen_source
            seen_source.add(pc[frame])
        if changed:
            displayed_changes.append(i)
        if sha != "-":
            delivered.append(i)
            prior = pixel, sha
            native_holds_delivered += not wanted and not changed
        wrong_visible += prior is None or prior[0] != pc[frame]
        missing_changes += wanted and not changed
        extra_changes += changed and not wanted
        lo, hi = cycle_bounds(times[i] - times[i - 1])
        late += lo > budget
        uncertain += lo <= budget < hi

    misses = sum(c > budget for c in cycles)
    missing = len(cycles) - len(delivered)
    failed = misses or late or missing or not opening or missing_changes or extra_changes or wrong_visible
    if full_speed:
        failed = failed or sum(cycles) > window
        print(f"full_speed_window cycles={sum(cycles)} budget_cycles={window} "
              f"fps={len(cycles) * hz / sum(cycles):.4f} native_fps={DS_FRAME_DEN / DS_FRAME_NUM:.4f}")
    verdict = "FAIL" if failed else "INCONCLUSIVE" if uncertain else "PASS"
    print(f"{'full_speed' if full_speed else 'exact_60'}={verdict} budget_cycles={budget} deadline_misses={misses}/{len(cycles)} "
          f"worst_interval={first + worst_i}->{first + worst_i + 1} worst_cycles={cycles[worst_i]} "
          f"worst_ms={1000 * cycles[worst_i] / hz:.3f}")
    print(f"opening_delivered={int(opening)} missing_deliveries={missing} source_transitions={len(source_changes)} "
          f"source_holds={len(cycles) - len(source_changes)} displayed_transitions={len(displayed_changes)} "
          f"missed_transitions={missing_changes} unexpected_transitions={extra_changes} wrong_visible_intervals={wrong_visible}")
    late_changes = sum(cycles[i - 1] > budget for i in source_changes)
    print(f"source_transition_deadline_misses={late_changes}/{len(source_changes)} "
          f"source_hold_deadline_misses={misses - late_changes}/{len(cycles) - len(source_changes)}")
    print(f"returning_source_transitions={returning} delivered_native_holds={native_holds_delivered}")
    unit = "cycles" if precise else "ticks"
    print(f"lcd_time={'exact_cycles' if precise else '32768_Hz_ticks'} lcd_interval_misses={late} "
          f"lcd_interval_uncertain={uncertain} independent_pacer=matched")
    for label, events in (("delivery", delivered), ("source_change", source_changes), ("display_change", displayed_changes)):
        gap, elapsed = max_gap(events, times)
        print(f"{label}_max_gap_frames={gap} {label}_max_gap_{unit}={elapsed} "
              f"{label}_max_gap_ms={1000 * elapsed / (hz if precise else 32768):.3f}")
    return verdict == "PASS"


def report(run, first, end, divisor, mhz, world=False, exact_60=False, full_speed=False):
    if not 0 <= first < end - 1 or not 0 <= divisor <= 10 or mhz not in (396, 432):
        raise ValueError("invalid frame window, draw divisor or CPU clock")
    if world:
        if (first, end) != (3400, 3700):
            raise ValueError("World 1-1 requires the full frames 3400..3699 window")
        with (run / "rom.nds").open("rb") as rom:
            rom.seek(12)
            if rom.read(4) != b"A2DE":
                raise ValueError("unsupported World 1-1 ROM (expected retail game code A2DE)")
        timing = check_world_settings(run, divisor, mhz)
    records = {}
    stamps = {}
    choices = {}
    divisors = {}
    with (run / "model.out.pictures").open() as stream:
        for line in stream:
            m = re.fullmatch(r"(\d+) (\d+) (\d+) ([01]) (10|[1-9]) ([0-9a-f]{8}|-) ([0-9a-f]{64}|-)(?: (\d+))?\n", line)
            if not m:
                raise ValueError("invalid LCD observation")
            frame, clock = map(int, m.group(1, 2))
            requested, current_divisor = map(int, m.group(4, 5))
            pixel, sha = m.group(6, 7)
            if requested != (pixel != "-") or (divisor and current_divisor != divisor):
                raise ValueError(f"draw request/delivery mismatch at frame {frame}")
            if exact_60 or full_speed:
                stamps[frame] = int(m[3]), int(m[8]) if m[8] else None
            choices[frame] = requested
            divisors[frame] = current_divisor
            if frame in records or clock != mhz or (pixel == "-") != (sha == "-"):
                raise ValueError(f"inconsistent LCD record at {frame}")
            records[frame] = (pixel, sha)
    if not records or list(records) != list(range(min(records), end)) or first not in records:
        raise ValueError("incomplete or unordered LCD observation window")
    pc = {}
    with (run / "pc_run.txt").open() as stream:
        for line in stream:
            m = re.fullmatch(r"frame (\d+) top=([0-9a-f]{8}|-) bottom=-\n", line)
            if m and first <= int(m[1]) < end:
                if int(m[1]) in pc:
                    raise ValueError(f"duplicate PC frame {m[1]}")
                pc[int(m[1])] = m[2]
    if len(pc) != end - first:
        raise ValueError("incomplete top-only PC reference")
    for frame, pixel in pc.items():
        actual = records[frame][0]
        if pixel == "-":
            raise ValueError(f"missing frame {frame} in all-draw PC reference")
        if choices[frame] and actual != pixel:
            raise ValueError(f"missing or different delivered pixels at frame {frame}")
        if divisor and choices[frame] != (frame % divisor == 0):
            raise ValueError(f"unexpected fixed draw cadence at frame {frame}")
    if world and (pc[3400], pc[3699]) != ("9e02ab79", "31ced953"):
        raise ValueError("unsupported or mismatched World 1-1 replay: PC anchors 3400/3699 differ")
    with (run / "model.out").open() as stream:
        cycles = next((list(map(int, line.split()[1:])) for line in stream if line.startswith("frames ")), [])
    intervals = end - first - 1
    if len(cycles) != intervals or min(cycles) <= 0:
        raise ValueError("cycle marks do not cover exactly the requested intervals")

    # The first endpoint is the picture already on the LCD at the beginning.
    # When it is a skip, use the last earlier delivery. An undelivered repeated
    # screen or HUD redraw never contributes. Non-consecutive repeats also drop.
    previous = next((sha for f, (_, sha) in reversed(records.items()) if f <= first and sha != "-"), None)
    seen = {previous} if previous else set()
    delivered = changed = distinct = 0
    for frame in range(first + 1, end):
        sha = records[frame][1]
        if sha == "-":
            continue
        delivered += 1
        changed += sha != previous
        distinct += sha not in seen
        seen.add(sha)
        previous = sha
    seconds = sum(cycles) / (mhz * 1_000_000)
    passed = min(intervals, distinct) * mhz * 1_000_000 >= 30 * sum(cycles)
    if world:
        print(f"ARM926 timings {timing}")
    print(f"frames={first}..{end-1} intervals={intervals} clock_mhz={mhz} "
          f"cycles={sum(cycles)} seconds={seconds:.6f}")
    histogram = {d: sum(divisors[f] == d for f in range(first + 1, end)) for d in set(divisors.values())}
    print("draw_divisor_intervals=" + ",".join(f"1/{d}:{histogram[d]}" for d in sorted(histogram) if histogram[d]))
    print(f"delivered={delivered} changed={changed} distinct={distinct} "
          f"emulated_fps={intervals/seconds:.3f} distinct_presented_fps={distinct/seconds:.3f} "
          f"gate={('PASS' if passed else 'BELOW_30') if world else 'CUSTOM_SAMPLE'}")
    if exact_60 or full_speed:
        check_exact_inputs(run, first, divisor, mhz)
        ok = [exact_report(first, end, mhz, records, pc, cycles, stamps, full_speed=full) for full in (False, True)
              if (full_speed if full else exact_60)]
        if not all(ok):
            return 3
    return 3 if world and not passed else 0


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("run", type=Path)
    for name in ("first", "end", "divisor", "mhz"):
        p.add_argument(name, type=int)
    p.add_argument("--world", action="store_true", help="require the verified retail World 1-1 fixture and both 30 FPS rates")
    p.add_argument("--exact-60", action="store_true", help="require every frame and its LCD delivery at a literal 60.000 FPS")
    p.add_argument("--full-speed", action="store_true",
                   help="require every frame and its LCD delivery at the DS's own rate (59.8261 FPS): the 60 FPS target")
    args = p.parse_args()
    try:
        sys.exit(report(**vars(args)))
    except (OSError, ValueError) as error:
        sys.exit(str(error))
