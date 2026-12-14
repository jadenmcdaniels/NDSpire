#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# draw5: what a switch of the headless runner changes in the pictures (made for out565=1: the RGB565 hand-over).
#   tools/mode_cmp.sh [NAME...]        (scenes of tools/speed/games.txt and scenes.txt; all without names)
# Runs each scene twice on the PC build from boot over its key script, every frame drawn on both screens
# (r3d=fast slices=1 jit=1 hash=565: hashes over the RGB565 picture in whichever form the core hands it over; EXTRA=
# adds arguments), once with out565=0 and once with out565=1, and prints per scene the frames whose top or bottom
# hash differs. MODES="A B" compares two other argument sets, "+" for a blank: MODES="out565=0 out565=1+strips=1" is
# the strip sink (a frame whose screens the game swapped in mid-frame differs there: DEVNOTES "The picture as
# RGB565"). JOBS=N scenes at a time (default 3, two runs each). Results: build/draw5/cmp/NAME.{b0,b1}.txt.
set -u
cd "$(dirname "$0")/.."
ROMS=${ROMS:-$(tools/romdir.sh)}
JOBS=${JOBS:-3}
EXTRA=${EXTRA:-}
MODES=${MODES:-out565=0 out565=1}
set -- $MODES "$@"; M0=${1//+/ }; M1=${2//+/ }; shift 2
make -s pc 2>&1 | grep -E "error" && exit 1
O=build/draw5/cmp
mkdir -p $O
one() {   # name rom frames args...
    local name=$1 rom=$2 frames=$3; shift 3
    local b m
    for b in 0 1; do
        m=$M0; [ $b = 1 ] && m=$M1
        # shellcheck disable=SC2086
        build/pc/nds4nspire-headless "$ROMS/$rom" "$frames" "$@" r3d=fast slices=1 jit=1 hash=565 $EXTRA $m \
            out=$O/$name.b$b > $O/$name.b$b.txt 2>&1 &
    done
    wait
    grep "^frame " $O/$name.b0.txt > $O/$name.h0
    grep "^frame " $O/$name.b1.txt > $O/$name.h1
    local n d
    n=$(wc -l < $O/$name.h0)
    d=$(diff $O/$name.h0 $O/$name.h1 | grep -c "^<")
    printf '%-16s frames %6d  differing %5d' "$name" "$n" "$d"
    [ "$d" -gt 0 ] && printf '  first: %s' "$(diff $O/$name.h0 $O/$name.h1 | grep "^<" | head -1 | cut -c3-60)"
    [ "$n" = "$(wc -l < $O/$name.h1)" ] || printf '  (the two runs printed different frame counts)'
    printf '\n'
}
while read -r name rom frames measure args; do
    case "$name" in ''|'#'*) continue;; esac
    if [ $# -gt 0 ] && ! printf '%s\n' "$@" | grep -qx "$name"; then continue; fi
    [ "$args" = - ] && args=
    [ -e "$ROMS/$rom" ] || rom=games/$rom
    args=$(printf '%s\n' $args | grep -v "^state=" | tr '\n' ' ')
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
    # shellcheck disable=SC2086
    one "$name" "$rom" "$frames" $args &
done < <(cat tools/speed/games.txt tools/speed/scenes.txt)
wait
