#!/usr/bin/env python3
"""Where a scene's frame time goes, by kind of work, for heavy and light frames apart (docs/PERF-REPORT.md).

    tools/speed/where.py OBJDIR RUN...     OBJDIR: build/arm-pgo/obj-block; RUN: build/speed-arm/runs/LABEL/SCENE

Needs runs made with fsplit=N in TIMINGS (tools/calc_speed/arm926.c) and arm-none-eabi-nm on PATH. speed_report.py
sorts functions by name (buckets.txt), which leaves the view cache, part of the translator and part of the geometry
in "other"; here the source file decides those. Work after the last frame (exit, dumps) is in neither class, so it is
not counted.
"""
import bisect
import collections
import glob
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import speed_report  # noqa: E402

KINDS = ["3D drawing", "game CPU", "translating code", "geometry", "view cache", "2D", "sound",
         "scheduler, DMA, I/O", "memory copies (libc)", "rest"]
TRANSLATE = re.compile(r"^(jit_emit|jit_compile|jit_c_|an_|interp_decode|interp_scan|thumb_|emit_|classify|scan_join|"
                       r"interp_link|interp_find_slow|track$|dp$|blk_dl_mark|jit_block_at)")
VIEW = re.compile(r"v35|live35|^ovl_|evalTrans|probeQuad|admitSource")
here = os.path.dirname(os.path.abspath(__file__))
BUCKETS = [(p[1], re.compile(p[2])) for p in (l.split(None, 2) for l in open(os.path.join(here, "buckets.txt")).read()
           .split("\n") if l.strip() and l[0] != "#")]


def sources(objdir):
    out = collections.defaultdict(str)
    for o in glob.glob(objdir + "/**/*.o", recursive=True):
        text = subprocess.run(["arm-none-eabi-nm", "-C", o], capture_output=True, text=True).stdout
        for line in text.split("\n"):
            w = line.split(None, 2)
            if len(w) == 3 and w[1] in "tTwW":
                out[w[2]] += " " + os.path.relpath(o, objdir)
    return out


def kind(name, src):
    b = next((n for n, r in BUCKETS if r.search(name)), "other")
    if VIEW.search(name) or "v35" in src or ("r3df_raster" in src and b == "other"):
        return "view cache"
    if b == "geom" or name.startswith(("intersectionPlane", "GeomDiv32")):
        return "geometry"
    if b in ("3draster", "3dpost"):
        return "3D drawing"
    if TRANSLATE.search(name) or "jit_emit" in src or "analyze" in src:
        return "translating code"
    if b in ("jit9", "jit7", "stubs", "interp", "jitc"):
        return "game CPU"
    if "SndDrv" in name or b == "spu":
        return "sound"
    if b == "2d":
        return "2D"
    if b in ("sched", "dma", "io"):
        return "scheduler, DMA, I/O"
    if re.search(r"/(jit|cpu)/", src):
        return "game CPU"
    if "geom" in src or "gpu_3d." in src:
        return "geometry"
    return "memory copies (libc)" if b == "libc" else "rest"


def split(run, cls, src):
    rows, per_pc = speed_report.read_model(f"{run}/model.out.{cls}")
    syms = sorted((int(w[0], 16), w[2].strip()) for w in (l.split(None, 2) for l in open(f"{run}/symbols.txt"))
                  if len(w) == 3 and re.fullmatch("[0-9a-fA-F]+", w[0]))
    at = [a for a, _ in syms]
    ms = collections.Counter()
    for pc, _, cycles in per_pc:
        name = syms[bisect.bisect_right(at, pc) - 1][1]
        ms[kind(name, src.get(name, ""))] += cycles / (speed_report.MHZ * 1000)
    return len(rows["frames"]), ms


def main(argv):
    if len(argv) < 3:
        print(__doc__)
        return 2
    src = sources(argv[1])
    for run in argv[2:]:
        hn, h = split(run, "heavy", src)
        ln, l = split(run, "light", src)
        print(f"\n{os.path.basename(run)}: {hn} heavy frames, {ln} light; ms a frame\n{'':22}{'all':>8}{'heavy':>8}{'light':>8}")
        for k in KINDS + ["total"]:
            a, b = (sum(h.values()), sum(l.values())) if k == "total" else (h[k], l[k])
            print(f"{k:22}{(a + b) / (hn + ln):8.2f}{a / hn:8.2f}{b / ln:8.2f}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
