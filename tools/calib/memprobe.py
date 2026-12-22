#!/usr/bin/env python3
"""memprobe.py CALCULATOR MODEL...: memprobe's cycles per access on the calculator beside the speed model's
(tools/calib/memprobe.sh's output), and the model's error."""
import sys


def read(path):
    return {w[1]: int(w[5]) / 100 for w in (l.split() for l in open(path)) if w[:1] == ["probe"]}


calc, models = read(sys.argv[1]), [read(p) for p in sys.argv[2:]]
for name, c in calc.items():
    print("%-26s %7.2f" % (name, c) + "".join("  %7.2f %+5.0f%%" % (m[name], 100 * (m[name] / c - 1)) if name in m else "" for m in models))
