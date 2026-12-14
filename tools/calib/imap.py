#!/usr/bin/env python3
"""dec12-calib: the plugin's imap= file that puts the model ELF's functions at the calculator build's addresses
(hypothesis e: instruction-cache conflicts depend on code placement modulo 4 KB, which differs between the qemu and
the .tns link outside the hot stretch).
  tools/calib/imap.py CALC_ELF MODEL_ELF > FILE     (functions in both, by name; prints stats on stderr)
The calculator's load address is not added: only its value modulo 4 KB matters, and the log's "hot stretch on: 64 KB
from 123b4000" with the ELF's nds_hot_begin at 0x1000 gives 0x123b3000 (0 modulo 4 KB)."""
import subprocess
import sys


def syms(f):
    d = {}
    out = subprocess.run(["arm-none-eabi-nm", "-S", f], capture_output=True, text=True).stdout
    for line in out.split("\n"):
        w = line.split()
        if len(w) == 4 and w[2] in "tTwW":
            d.setdefault(w[3], (int(w[0], 16) & ~1, int(w[1], 16)))
    return d


calc, model = syms(sys.argv[1]), syms(sys.argv[2])
rows, same, n = [], 0, 0
for name, (a, size) in model.items():
    if name in calc and size:
        rows.append((a, a + size, calc[name][0]))
        n += size
        same += size if calc[name][1] == size else 0
rows.sort()
keep, last = [], -1
for r in rows:          # (aliases: one row per start)
    if r[0] >= last:
        keep.append(r)
        last = r[1]
for r in keep:
    print(f"{r[0]:x} {r[1]:x} {r[2]:x}")
print(f"{len(keep)} functions, {n} bytes, {100.0 * same / n:.1f}% of them in functions of the same size", file=sys.stderr)
