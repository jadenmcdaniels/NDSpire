#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# spu3 (DEVNOTES "No sound device: no mixing"): every game scene of tools/speed/games.txt from boot through its key
# script's end (FRAMES), once without and once with the switch (no audio=: a sound ring switches silent mode off),
# slice mode + JIT + the fast rasteriser (ARGS= other arguments); every frame's hash (hash=all) and the state after
# the last frame compared: the first differing frame and how many differ, and the state's differing bytes, the main
# RAM's as address ranges (tools/spu/state_diff.py; NSMB's and MKDS's capture buffers and their effect's carries are
# named; the last frame's pictures side by side with their mean absolute error when frames differ, tools/gx/ppm_mae.py).
# Results under build/spu/cmp/LABEL/NAME.
#   tools/spu/silent_cmp.sh LABEL "SWITCH ARGS" [NAME...]    (PC build: make pc; 2 scenes at a time, 2 runs each)
cd "$(dirname "$0")/../.." || exit 2
LABEL=${1:?label}; SW=${2:?switch args}; shift 2
H=${H:-build/pc/nds4nspire-headless}
G=${ROMS:-$(tools/romdir.sh)}
CFG=${ARGS:-r3d=fast slices=1 jit=1}
O=build/spu/cmp/$LABEL; mkdir -p "$O"
sel=" $* "
one() { # name rom frames args...
    local n=$1 rom=$2 f=$3; shift 3
    mkdir -p "$O/$n"
    local g
    for g in 0 1; do
        local extra=; [ $g = 1 ] && extra=$SW
        # shellcheck disable=SC2086
        "$H" "$rom" "$f" quiet=1 hash=all $CFG $extra savestate=$((f - 1)):"$O/$n/g$g.state" dump=$((f - 1)) out="$O/$n/g$g" "$@" > "$O/$n/g$g.out" 2>&1 &
    done
    wait
    grep '^frame ' "$O/$n/g0.out" > "$O/$n/g0.frames"; grep '^frame ' "$O/$n/g1.out" > "$O/$n/g1.frames"
    local nf nd first
    nf=$(wc -l < "$O/$n/g0.frames")
    nd=$(diff "$O/$n/g0.frames" "$O/$n/g1.frames" | grep -c '^<')
    first=$(diff "$O/$n/g0.frames" "$O/$n/g1.frames" | grep '^<' | head -1 | awk '{print $3}')
    if [ "$nf" -gt 0 ] && [ "$nd" = 0 ]; then echo "$n: frames $nf identical"; else echo "$n: frames $nd of $nf differ, the first $first"; fi
    [ "$nd" != 0 ] && python3 -I tools/gx/ppm_mae.py "$O/$n" $((f - 1)) | sed "s/^/$n: last /"
    python3 -I tools/spu/state_diff.py "$rom" "$O/$n/g0.state" "$O/$n/g1.state" | sed "s/^/$n: state: /"
}
jobs_=0
go() { if [ "$sel" != "  " ] && [[ "$sel" != *" $1 "* ]]; then return; fi
       one "$@" & jobs_=$((jobs_ + 1)); if [ $jobs_ -ge 2 ]; then wait -n; jobs_=$((jobs_ - 1)); fi; }
while read -r name rom frames measure args; do
    case "$name" in ''|'#'*) continue;; esac
    a=${args%%state=*}
    # shellcheck disable=SC2086
    go "$name" "$G/games/$(basename "$rom")" "$frames" $a
done < tools/speed/games.txt
wait
