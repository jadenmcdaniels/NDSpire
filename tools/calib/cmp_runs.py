#!/usr/bin/env python3
"""usage: cmp.py RUNS_DIR base:cand [base:cand ...]   (base/cand: run names in RUNS_DIR or absolute run dirs)
Raw model ms per DS frame (l* runs: frames 19124-20179 only), host insns/frame, timestamp-free picture hash.
When the candidate run's directory is named after a bench scene (build/speed-arm/runs/LABEL/SCENE), the ms change is
judged against that scene's noise band (tools/speed/noise.txt, issue #11): FASTER / SLOWER beyond it, else noise.
The bands hold for the engine they were measured with: a pair with a run of another engine (RUN/engine) is not judged."""
import os, sys, hashlib
from pathlib import Path
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'speed'))
from speed_report import bands_for, run_engine, verdict
WIN = {"l": (19124, 20179)}
def run_dir(root, name): return Path(name) if "/" in name else Path(root) / name
def read_run(root, name):
    p = run_dir(root, name)
    if not (p / "model.out").exists(): return None
    lines = {}
    for l in (p / "model.out").read_text().splitlines():
        parts = l.split()
        if parts and parts[0] in ("frames", "frame_insns"):
            lines[parts[0]] = list(map(int, parts[1:]))
    if "frames" not in lines: return None
    f = [int(s.split()[1]) for s in (p / "run.txt").read_text().splitlines() if s.startswith("pbucket ")]
    pairs = list(zip(f, [c/396000.0 for c in lines["frames"]], lines["frame_insns"]))
    scene = Path(name).name.rstrip("0123456789")[-1]
    if scene in WIN:
        lo, hi = WIN[scene]; pairs = [x for x in pairs if lo <= x[0] <= hi]
    if not pairs: return None
    ms = sum(x[1] for x in pairs)/len(pairs); ins = sum(x[2] for x in pairs)/len(pairs)
    pf = p / "model.out.pictures"
    ph = hashlib.sha256("\n".join(" ".join(x.split()[:2]+x.split()[3:]) for x in pf.read_text().splitlines()).encode()).hexdigest()[:10] if pf.exists() else "-"
    return ms, ins, ph, len(pairs)
root = sys.argv[1]
for pair in sys.argv[2:]:
    bn, cn = pair.split(":")
    b, c = read_run(root, bn), read_run(root, cn)
    if not b or not c: print(f"{bn:>10} {cn:>10}  missing", b is None, c is None); continue
    bands, why = bands_for([run_engine(run_dir(root, bn)), run_engine(run_dir(root, cn))])
    band = bands.get(Path(cn).name, (None, None))[1]
    v = verdict(100.0 * (c[0] - b[0]) / b[0], band) if b[0] else 'no band'
    noise = "" if band is None else f" | band {band:.2f}%: {v.upper() if v != 'noise' else v}"
    if why: noise = " | no band: not both noise.txt's engine" if "ENGINE=" in why else " | no band: noise.txt states no engine"
    print(f"{bn:>10} {b[0]:8.4f} ms -> {cn:>10} {c[0]:8.4f} ms  d {c[0]-b[0]:+7.4f} ms | insns {b[1]:>11,.0f} -> {c[1]:>11,.0f} ({c[1]-b[1]:+,.0f}) | n={c[3]} | pic {'SAME' if b[2]==c[2] else 'DIFF '+b[2]+'/'+c[2]}{noise}")
