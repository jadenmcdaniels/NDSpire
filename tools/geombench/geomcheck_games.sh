#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/geombench/geomcheck_games.sh [NAME...]: the dual run (make pc GEOM=check) over the game scenes from boot
# through their bench windows (tools/speed/games.txt frame counts, tests/suites/noods_games key scripts for the
# three games, tools/speed/games/*.keys for the extra scenes) and the 3D homebrew ROMs (1,200+ frames, the key
# scripts of tools/speed/scenes.txt). Prints each run's geomcheck line; exit 1 on any difference. At most 3 at once.
# EXTRA="ARGS": more headless arguments for every run (geom2: e.g. EXTRA="r3d=fast slices=1 jit=1 render=3 shown=top
# geomskip=2", the geometry skip with a wrong plan under the oracle; its "geom" counters are printed too); OUT=DIR.
set -u
cd "$(dirname "$0")/../.."
make -s -j4 pc GEOM=check >/dev/null || exit 1
H=build/geomcheck/pc/nds4nspire-headless
G=${ROMS:-$(tools/romdir.sh)}
out=${OUT:-build/geomcheck/runs}; mkdir -p $out
run() { # name rom frames args...
    local n=$1 r=$2 f=$3; shift 3
    # shellcheck disable=SC2086
    GEOM_CHECK_REPORTS=3 $H "$r" "$f" quiet=1 "$@" ${EXTRA:-} > $out/$n.txt 2> $out/$n.err
    echo "$n ($f frames): $(grep -h '^geomcheck: [0-9]' $out/$n.txt $out/$n.err | head -n 1 || echo 'NO SUMMARY (crash?)') $(grep -h '^geom ' $out/$n.txt)"
}
sel=" $* "
jobs_=0
go() { if [ "$sel" != "  " ] && [[ "$sel" != *" $1 "* ]]; then return; fi
       run "$@" & jobs_=$((jobs_ + 1)); if [ $jobs_ -ge 3 ]; then wait -n; jobs_=$((jobs_ - 1)); fi; }
go mkds $G/games/mkds.nds 2460 args=tests/suites/noods_games/mkds.keys
go nsmb $G/games/nsmb.nds 3700 args=tests/suites/noods_games/nsmb.keys
go platinum $G/games/platinum.nds 19360 args=tests/suites/noods_games/platinum.keys
go nsmb-map $G/games/nsmb.nds 5100 args=tools/speed/games/nsmb-map.keys
go mkds-menu-L3 $G/games/mkds.nds 1700 args=tools/speed/games/mkds-menu-L3.keys
go plat-bag $G/games/platinum.nds 19500 args=tools/speed/games/plat-bag.keys
go plat-door $G/games/platinum.nds 20050 args=tools/speed/games/plat-door.keys
while read -r name rom frames measure args; do
    case "$name" in jamclown|delve|nmap|minecraftds|traffic_escape|spirits_ds) ;; *) continue;; esac
    a=(); [ "$args" != "-" ] && a=("$args")
    f=$frames; [ $f -lt 1200 ] && f=1200
    go $name $G/$rom $f "${a[@]}"
done < <(grep -v '^#' tools/speed/scenes.txt)
wait
cat $out/*.txt $out/*.err | grep -h '^geomcheck: [0-9]' | grep -qv ' 0 differences' && { echo "DIFFERENCES"; exit 1; }
echo "all runs: 0 differences"
