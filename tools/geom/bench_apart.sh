#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/geom/bench_apart.sh LABEL [SCENES]: every scene of SCENES (default tools/geom/geom3-ref.txt) through
# tools/speed/calc_speed.sh, FUNCS=60 ENGINE=core, at most 3 at a time and each started 20 s after the one before
# (bench.sh's scenes started together race on build/pc/app/.sound and lose scenes). Run it from a snapshot of the
# tree (build/snap/LABEL: git ls-files | tar) so the tree can change meanwhile. Writes build/speed-arm/runs/LABEL/*
# and the table build/bench/LABEL.txt (its last line "done").
set -u
cd "$(dirname "$0")/../.."
LABEL=$1; SCENES=${2:-tools/geom/geom3-ref.txt}
ROMS=${ROMS:-$(tools/romdir.sh)}
mkdir -p build/speed-arm/runs/$LABEL build/bench
runs=()
while read -r name rom frames measure args; do
    case "$name" in ''|'#'*) continue;; esac
    while [ "$(jobs -rp | wc -l)" -ge 3 ]; do wait -n; done
    # shellcheck disable=SC2086
    FUNCS=60 ENGINE=core tools/speed/calc_speed.sh "$LABEL/$name" "$ROMS/$rom" "$frames" "$measure" $args \
        > "build/speed-arm/runs/$LABEL/$name.log" 2>&1 &
    runs+=("build/speed-arm/runs/$LABEL/$name")
    sleep 20
done < "$SCENES"
wait
python3 tools/speed/speed_report.py --table "${runs[@]}" > build/bench/$LABEL.txt
echo done >> build/bench/$LABEL.txt
