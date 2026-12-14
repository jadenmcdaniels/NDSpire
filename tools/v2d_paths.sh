#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# g2d's path table (DEVNOTES "v2d2"): which compose path drew each line of a scene's timed frames and the register
# state that chose it, from the V2D=check PC build (both renderers, so the differing pixels are counted too).
#   tools/v2d_paths.sh SCENEFILE [NAME ...]
# SCENEFILE: bench.sh's format (e.g. build/bench/v2d2-calc.txt: the calculator's configuration); each scene runs
# from boot to MEASURE-1 (state saved), then MEASURE..FRAMES-1 from that state with G2D_STATS=1. One log per
# scene in build/v2d_paths/NAME.log (the table is at its end). JOBS (default 2, at most 4).
# VARIANT=defer (v2d3): the V2D=defer build instead: the late draws checked against the moment's and the flushes by
# cause over the timed frames (build/v2d_paths_defer/NAME.log).
set -u
cd "$(dirname "$0")/.."
ROMS=${ROMS:-$(tools/romdir.sh)}
JOBS=${JOBS:-2}
LIST=${1:?usage: v2d_paths.sh SCENEFILE [NAME ...]}; shift
VARIANT=${VARIANT:-check}
BIN=build/v2d$VARIANT/pc/nds4nspire-headless
OUT=build/v2d_paths; [ "$VARIANT" = check ] || OUT=build/v2d_paths_$VARIANT
mkdir -p "$OUT"
make -s -j4 pc V2D=$VARIANT >/dev/null 2>&1 || { echo "build failed"; exit 1; }
want=("$@")
run_one() {
    local name=$1 rom=$2 frames=$3 measure=$4; shift 4
    local a=() x
    for x in "$@"; do case "$x" in state=*) ;; *) a+=("$x");; esac; done
    printf '%s\n' quiet=1 "${a[@]}" savestate=$((measure - 1)):"$OUT/$name.state" > "$OUT/$name.args0"
    $BIN "$rom" "$measure" args="$OUT/$name.args0" > "$OUT/$name.out0" 2>&1 || { echo "$name: state run failed"; return; }
    printf '%s\n' quiet=1 "${a[@]}" loadstate="$OUT/$name.state" > "$OUT/$name.args1"
    G2D_STATS=1 $BIN "$rom" "$frames" args="$OUT/$name.args1" > "$OUT/$name.out" 2> "$OUT/$name.log"
    echo "$name: $(grep '^g2d check:\|^g2d defer check:\|^g2d flushes:' "$OUT/$name.log" | tr '\n' ' ')"
}
active=0
while read -r name rom frames measure rest; do
    case "$name" in ''|'#'*) continue;; esac
    if [ ${#want[@]} -gt 0 ] && ! printf '%s\n' "${want[@]}" | grep -qx "$name"; then continue; fi
    # shellcheck disable=SC2086
    run_one "$name" "$ROMS/$rom" "$frames" "$measure" $rest &
    active=$((active + 1))
    if [ $active -ge "$JOBS" ]; then wait -n; active=$((active - 1)); fi
done < "$LIST"
wait
