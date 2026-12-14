#!/usr/bin/env python3
"""dec12-calib: a model run's time buckets (the logger's, src/prof) beside the calculator's, per bucket.

  tools/calib/buckets.py RUN MHZ [--calc LOG RUNNO A-B] [--fixed input=0.39,aud=0.02,pace=0.09]

RUN: build/speed-arm/runs/LABEL of tools/calib/run.sh (its run.txt holds "pbucket FRAME DRAWN t0..t15 | swch tasks
gxin" lines in model cycles, with six following ROM counters in the fixture runner). MHZ converts cycles to ms. Prints the ms per game frame of every bucket over all the
measured frames, over the drawn ones and over the others (and the extra cost of a drawn frame), the bucket switches
a frame, and with --calc the calculator's run RUNNO of LOG (tools/proflog.py's parsing, intervals in frames A-B)
beside the model's all-frames column with the ratio calculator / model. --fixed adds calculator-only costs the model
does not run (the frontend's input, audio and pace buckets: ms a frame, by bucket name) to the model's columns.
"""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import proflog  # noqa: E402  (tools/proflog.py)

B = proflog.BUCKETS


def read_model(run):
    rows = []
    with open(os.path.join(run, "run.txt")) as f:
        for line in f:
            if not line.startswith("pbucket "):
                continue
            head, _, tail = line.partition("|")
            w = head.split()
            rows.append({"frame": int(w[1]), "drawn": int(w[2]), "t": list(map(int, w[3:3 + len(B)])),
                         "n": list(map(int, tail.split()))})
    return rows


def mean(rows, mhz, k):
    if not rows:
        return 0.0
    return sum(r["t"][k] for r in rows) / len(rows) / (mhz * 1000.0)


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    run, mhz = argv[1], float(argv[2])
    calc, fixed = None, {}
    i = 3
    while i < len(argv):
        if argv[i] == "--calc":
            calc = (argv[i + 1], int(argv[i + 2]), argv[i + 3])
            i += 4
        elif argv[i] == "--fixed":
            for kv in argv[i + 1].split(","):
                k, v = kv.split("=")
                fixed[k] = float(v)
            i += 2
        else:
            print("unknown argument " + argv[i])
            return 2
    rows = read_model(run)
    if not rows:
        print("no pbucket lines in " + run + "/run.txt (profclock=1 or 2 and the plugin's profclock= hook?)")
        return 1
    dr = [r for r in rows if r["drawn"]]
    un = [r for r in rows if not r["drawn"]]
    cm = None
    if calc:
        runs = proflog.read_runs(calc[0])
        lo, hi = (int(x) for x in calc[2].split("-"))
        ivs = [iv for iv in runs[calc[1] - 1]["intervals"] if proflog.inside(iv, lo, hi)]
        fr = sum(iv["frames"] for iv in ivs)
        cm = {b: sum(iv["ms"][b] * iv["frames"] for iv in ivs) / fr for b in B}
        cdrawn = sum(iv["drawn"] for iv in ivs)
        csw = sum(iv["n"]["swch"] for iv in ivs) / fr
        print(f"calculator: {calc[0]} run {calc[1]}, {len(ivs)} intervals, {fr} frames, {cdrawn} drawn "
              f"({100.0 * cdrawn / fr:.1f}%), {csw:.0f} bucket switches a frame")
    print(f"model: {run} at {mhz:g} MHz: {len(rows)} frames, {len(dr)} drawn ({100.0 * len(dr) / len(rows):.1f}%), "
          f"{sum(r['n'][0] for r in rows) / len(rows):.0f} bucket switches a frame, "
          f"{sum(r['n'][1] for r in rows) / len(rows):.0f} tasks, {sum(r['n'][2] for r in rows) / len(rows):.0f} gxin")
    hdr = f"  {'bucket':6} {'all':>7} {'drawn':>7} {'other':>7} {'d-o':>7}"
    if cm:
        hdr += f" {'calc':>7} {'calc/m':>7}"
    print(hdr)
    tot = [0.0] * 5
    for k, b in enumerate(B):
        a, d, o = mean(rows, mhz, k) + fixed.get(b, 0), mean(dr, mhz, k) + fixed.get(b, 0), mean(un, mhz, k) + fixed.get(b, 0)
        c = cm[b] if cm else 0.0
        if max(a, d, c) < 0.005:
            continue
        line = f"  {b:6} {a:7.2f} {d:7.2f} {o:7.2f} {d - o:7.2f}"
        if cm:
            line += f" {c:7.2f} {c / a if a > 0.005 else 0:7.2f}"
        print(line)
        for j, v in enumerate((a, d, o, d - o, c)):
            tot[j] += v
    line = f"  {'sum':6} {tot[0]:7.2f} {tot[1]:7.2f} {tot[2]:7.2f} {tot[3]:7.2f}"
    if cm:
        line += f" {tot[4]:7.2f} {tot[4] / tot[0]:7.2f}"
    print(line)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
