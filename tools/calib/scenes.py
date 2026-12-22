#!/usr/bin/env python3
"""scenes.py TAG...: the scenes on the calculator (build/calib/results) beside the speed model's runs of them
(tools/calib/model_scenes.sh TAG), ms a frame at 396 MHz. Buckets as tools/calib/step2.py: the switches taken off."""
import glob, os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import step2

NAMES = ["cpu", "evt", "vline", "2d", "3d", "geom", "spu", "dma"]
ms = lambda c: c / 396e3
tags = sys.argv[1:] or ["new"]
for tag in tags:
    errs, tot = [], {b: [0, 0] for b in NAMES}
    print("%-16s %7s %7s %6s |" % (tag, "calc", "model", "err") + "".join("%14s" % b for b in NAMES) + "   (calc/model)  reads")
    for f in sorted(glob.glob("build/calib/results/*.txt")):
        n = os.path.basename(f)[:-4]
        try:
            calc = {r["profclock"]: r for r in step2.read(f)[0]}
            mod = {p: step2.read("build/speed-arm/runs/cal-%s-%s-p%d" % (tag, n, p))[0][0] for p in (0, 1)}
        except (SystemExit, OSError) as e:
            print("%-16s %s" % (n, e)); continue
        assert calc[0]["first"] == mod[0]["first"] and calc[0]["frames"] == mod[0]["frames"], n
        cb, mb = calc[1]["buckets"], mod[1]["buckets"]
        reads = ms(cb["romf"] + cb["ndz"]) - ms(mb["romf"] + mb["ndz"])   # the model reads a file of the PC
        c, m = ms(calc[0]["mean"]) - reads, ms(mod[0]["mean"])
        errs.append(100 * (m / c - 1))
        for b in NAMES:
            tot[b][0] += ms(cb[b]); tot[b][1] += ms(mb[b])
        print("%-16s %7.2f %7.2f %+5.1f%% |" % (n, c, m, errs[-1]) + "".join("%7.2f/%-6.2f" % (ms(cb[b]), ms(mb[b])) for b in NAMES) + " %6.2f" % reads)
    if errs:
        print("%-16s mean %+.1f%%, mean size %.1f%%, worst %+.1f%% |" % ("", sum(errs) / len(errs), sum(map(abs, errs)) / len(errs), max(errs, key=abs))
              + "".join(" %s %+.0f%%" % (b, 100 * (m / c - 1)) for b, (c, m) in tot.items() if c))
