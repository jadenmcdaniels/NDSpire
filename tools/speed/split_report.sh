#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The per-function report of a run's heavy and light frames, apart (dec05):
#   tools/speed/split_report.sh RUN [FUNCS]
# RUN is a run directory of tools/speed/calc_speed.sh made with fsplit=N among the plugin's TIMINGS
# (TIMINGS="$(cat tools/speed/present_timings.txt),fsplit=6000000"): the plugin then also writes model.out.light
# (frames of at most N host instructions) and model.out.heavy (the others) in model.out's format. This script
# makes RUN/light and RUN/heavy (model.out = that file, the rest linked) and prints speed_report.py's table of
# each into RUN/light/report.txt and RUN/heavy/report.txt.
set -euo pipefail
RUN=$(realpath "$1"); FUNCS=${2:-60}
cd "$(dirname "$0")/../.."
for c in light heavy; do
    [ -s "$RUN/model.out.$c" ] || { echo "no $RUN/model.out.$c: run with fsplit=N in TIMINGS" >&2; exit 1; }
    mkdir -p "$RUN/$c"
    ln -sfn "$RUN/model.out.$c" "$RUN/$c/model.out"
    for f in symbols.txt engine run.txt; do [ -e "$RUN/$f" ] && ln -sfn "$RUN/$f" "$RUN/$c/$f"; done
    # (the class's per-instruction misses, when the plugin wrote them: tools/cpu/jit_map.py and friends read RUN/$c)
    [ -e "$RUN/model.out.$c.misses" ] && ln -sfn "$RUN/model.out.$c.misses" "$RUN/$c/model.out.misses"
    [ -e "$RUN/jit.map" ] && ln -sfn "$RUN/jit.map" "$RUN/$c/jit.map"
    # (a class with no frames, e.g. NSMB's window has no heavy frame at fsplit=6000000: no table, not an error)
    python3 tools/speed/speed_report.py "$RUN/$c" "$FUNCS" > "$RUN/$c/report.txt" 2>/dev/null ||
        { echo "== $c frames: none"; continue; }
    echo "== $c frames: $RUN/$c/report.txt"; head -4 "$RUN/$c/report.txt"
done
