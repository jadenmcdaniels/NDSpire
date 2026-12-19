#!/usr/bin/env python3
"""Model against calculator (issue #10): how far the speed model's ms per DS frame are from the calculator's.

  tools/calib/drift.py LABEL SCENE=LOG [SCENE=LOG ...] [--runs DIR] [--threshold PCT] [--record FILE] [--commit SHA]

LOG is the calculator's logger file (nds4nspire_log.txt.tns) after SETTINGS > MORE > SPEED TEST was run on SCENE's bench
save state; its last speed test's way 1 (every frame drawn, both screens: what the headless bench runs) is taken.
The model figure is the sum of "ms by the cache model" in build/speed-arm/runs/LABEL/SCENE/report.txt (--runs: another
runs folder). For each scene: model ms, calculator ms, error = model/calculator - 1.

--record FILE (default docs/DRIFT.md): append one row per scene to its table, so the error is tracked across merges.
--threshold PCT (default 10): exit status 2 when any scene's error is beyond +-PCT: time to recalibrate
  (tools/calc_speed/calibrate.py). Exit 1 on a missing or unreadable input.
"""
import datetime
import os
import re
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.dirname(HERE))
import proflog  # noqa: E402

WAY1 = re.compile(r"^T way 1: (\d+) frames, \d+ ms, (\d+\.\d+) ms per game frame")
HEADER = "| date | commit | label | scene | model ms | calculator ms | error |\n|---|---|---|---|---|---|---|\n"


def calc_ms(log):
    """ms per game frame of the last speed test's way 1 in LOG, None when it has none."""
    best = None
    for run in proflog.read_runs(log):
        for line in run["tests"]:
            m = WAY1.match(line)
            if m and int(m.group(1)) > 0:
                best = float(m.group(2))
    return best


def model_ms(report):
    model, _ = proflog.read_report(report)
    return sum(model.values()) if model else None


def commit():
    try:
        return subprocess.check_output(["git", "-C", ROOT, "rev-parse", "--short", "HEAD"], text=True).strip()
    except (OSError, subprocess.CalledProcessError):
        return "?"


def main(argv):
    runs, threshold, record, sha, label, pairs = os.path.join(ROOT, "build/speed-arm/runs"), 10.0, \
        os.path.join(ROOT, "docs/DRIFT.md"), None, None, []
    i = 0
    while i < len(argv):
        a = argv[i]
        if a in ("--runs", "--threshold", "--record", "--commit") and i + 1 < len(argv):
            v = argv[i + 1]
            i += 2
            if a == "--runs":
                runs = v
            elif a == "--threshold":
                threshold = float(v)
            elif a == "--record":
                record = v
            else:
                sha = v
            continue
        if a.startswith("-"):
            sys.exit(__doc__)
        if label is None:
            label = a
        elif "=" in a:
            pairs.append(a.split("=", 1))
        else:
            sys.exit(__doc__)
        i += 1
    if label is None or not pairs:
        sys.exit(__doc__)

    rows, bad, drift = [], False, False
    print("%-16s %10s %14s %8s" % ("scene", "model ms", "calculator ms", "error"))
    for scene, log in pairs:
        report = os.path.join(runs, label, scene, "report.txt")
        m = model_ms(report) if os.path.exists(report) else None
        c = calc_ms(log) if os.path.exists(log) else None
        if m is None or c is None or c <= 0:
            print("%-16s missing %s" % (scene, "model report " + report if m is None else "speed test in " + log))
            bad = True
            continue
        err = 100.0 * (m / c - 1.0)
        flag = abs(err) > threshold
        drift |= flag
        print("%-16s %10.2f %14.2f %+7.1f%%%s" % (scene, m, c, err, "  DRIFT" if flag else ""))
        rows.append((scene, m, c, err))

    if record and rows:
        new = not os.path.exists(record) or os.path.getsize(record) == 0
        day, sha = datetime.date.today().isoformat(), sha or commit()
        with open(record, "a") as f:
            if new:
                f.write("# Model against calculator\n\nWritten by tools/calib/drift.py (issue #10).\n\n" + HEADER)
            for scene, m, c, err in rows:
                f.write("| %s | %s | %s | %s | %.2f | %.2f | %+.1f%% |\n" % (day, sha, label, scene, m, c, err))
    if drift:
        print("error beyond +-%g%%: recalibrate (tools/calc_speed/calibrate.py)" % threshold)
        return 2
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
