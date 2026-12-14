#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/gx/annotate.sh RUN SYMBOL...: calc_speed.sh's ANNOTATE output from a finished run's model.out (no new run).
# RUN = build/speed-arm/runs/LABEL/NAME; SYMBOL mangled, as arm-none-eabi-nm prints it.
RUN=$1; shift
for s in "$@"; do
    arm-none-eabi-objdump -d --no-show-raw-insn --disassemble="$s" "$RUN/game_test" |
    python3 -c '
import sys, re
lines = open(sys.argv[1]).read().split("\n")
start = lines.index("pcs")
nframes = len([l for l in lines[:start] if l.startswith("frame_insns ")][0].split()) - 1
counts = {}
for l in lines[start + 1:]:
    if l.strip():
        pc, n, c = l.split()
        counts[int(pc, 16)] = (int(n), int(c))
total = 0
for l in sys.stdin:
    m = re.match(r"\s*([0-9a-f]+):\s*(.*)", l)
    if m:
        n, c = counts.get(int(m.group(1), 16), (0, 0))
        total += n
        print("%9.0f %9.0f  %s" % (n / nframes, c / nframes, l.strip()))
    elif l.strip().endswith(">:"):
        print(l.strip())
print("%9.0f  in all (instructions, model cycles per frame)" % (total / nframes))' "$RUN/model.out"
done
