#!/usr/bin/env python3
"""A timed job on the calculator beside the same job on the speed model, bucket by bucket.

  tools/calib/step2.py CALC_RESULT MODEL_RUN [--limit PCT]

CALC_RESULT: tools/calc_run.sh's result (build/calc_run/result.txt) of a job with profruns=0,1,0 (or 1).
MODEL_RUN: the run.txt of tools/speed/calc_speed.sh with make arm-autotest's binary and profclock=1, or its folder.
Both print the same "note timing" / "note bucket" lines (src/fe/headless_main.c), in CPU cycles.

Refused (exit 1) when the two did not time the same frames or a side has a "status" line. Each side's bucket switches
are taken off by its own measured cost. ROM file reads and inflating (romf, ndz) are listed but not judged: the model
reads a file of the PC. Exit 2 when a judged bucket, or their sum, is off by more than --limit (default 10) percent
and by more than 0.1 ms."""
import argparse
import os
import re
import sys

UNJUDGED = {"romf", "ndz", "pres", "input", "pace", "menu"}
FLOOR_MS = 0.1


def read(path):
    """The runs in a result: [{profclock, first, frames, mean, p95, buckets {name: cycles less the switches}}]"""
    if os.path.isdir(path):
        path = os.path.join(path, "run.txt")
    runs, mhz, build = [], None, None
    with open(path, errors="replace") as f:
        for line in f:
            w = line.split()
            if line.startswith("status "):
                raise SystemExit(f"{path}: {line.strip()}")
            if line.startswith("mhz "):
                mhz = int(w[1])
            elif line.startswith("note build "):
                build = w[2]
            elif line.startswith("note timing "):
                d = dict(zip(w[2::2], map(int, w[3::2])))
                runs.append(dict(d, raw={}, ends={}, switch=0))
            elif line.startswith("note bucket "):
                runs[-1]["raw"][w[2]] = int(w[3])
                runs[-1]["ends"][w[2]] = int(w[5])
            elif line.startswith("note switch "):
                runs[-1]["switch"] = int(w[2])
    if not runs:
        raise SystemExit(f"{path}: no \"note timing\" line")
    for r in runs:
        # an end is half a switch: ends are x 1000 a frame, the switch's cycles x 1000
        r["buckets"] = {b: max(0.0, c - r["ends"][b] * r["switch"] / 2e6) for b, c in r["raw"].items()}
    return runs, mhz, build


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("calc")
    ap.add_argument("model")
    ap.add_argument("--limit", type=float, default=10.0)
    a = ap.parse_args()
    calc, mhz, build = read(a.calc)
    model, _, _ = read(a.model)
    c = next((r for r in calc if r["profclock"] == 1), None)
    m = next((r for r in model if r["profclock"] == 1), None)
    if not c or not m:
        raise SystemExit("both sides need a profclock 1 run")
    for r in calc:
        if (r["first"], r["frames"]) != (m["first"], m["frames"]):
            raise SystemExit(f"not the same frames: calculator {r['first']} + {r['frames']}, model {m['first']} + {m['frames']}")
    ms = 396000.0   # (cycles a ms at 396 MHz)
    print(f"calculator: build {build}, {mhz} MHz; {c['frames']} frames from {c['first']}")
    if mhz and mhz != 396:
        print(f"  (its times are cycles at {mhz} MHz put at 396: what does not follow the CPU's clock is off in them)")
    for r in calc:
        print(f"  run profclock {r['profclock']}: mean {r['mean'] / ms:.2f} ms ({1000 * ms / r['mean']:.1f} fps), 95% {r['p95'] / ms:.2f} ms")
    plain = [r["mean"] for r in calc if r["profclock"] == 0]
    if len(plain) > 1:
        print(f"  between its profclock 0 runs: {100.0 * (max(plain) / min(plain) - 1):.2f}%")
    if plain:
        print(f"  the profiler's own cost: {(c['mean'] - sum(plain) / len(plain)) / ms:.2f} ms")
    print(f"\n{'bucket':8}{'calc ms':>9}{'model ms':>9}{'diff':>8}{'off':>8}")
    off, cs, cm = [], 0.0, 0.0

    def row(name, x, y, judged):
        pct = 100.0 * (x / y - 1) if y else 0.0
        bad = judged and abs(x - y) / ms > FLOOR_MS and (not y or abs(pct) > a.limit)
        if bad:
            off.append(name)
        shown = f"{pct:+7.1f}%" if y else "       -"
        print(f"{name:8}{x / ms:9.2f}{y / ms:9.2f}{(x - y) / ms:+8.2f}{shown}{'  <-- over the limit' if bad else '' if judged else '  (not judged)'}")

    for b, x in c["buckets"].items():
        y = m["buckets"].get(b, 0.0)
        if x < 400 and y < 400:
            continue
        row(b, x, y, b not in UNJUDGED)
        if b not in UNJUDGED:
            cs, cm = cs + x, cm + y
    row("sum", cs, cm, True)
    print(f"\n{'over ' + str(a.limit) + '%: ' + ', '.join(off) if off else 'every judged bucket is within ' + str(a.limit) + '%'}")
    return 2 if off else 0


if __name__ == "__main__":
    sys.exit(main())
