#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# gx1 phase 2: every game scene of tools/speed/games.txt (with its key script) and the 3D homebrew scenes of
# tools/speed/scenes.txt, in slice mode with the JIT and the fast rasteriser, once with gxfast=0 and once with
# gxfast=1; frames dumped at the timing window's start, middle and end; per dumped frame the mean absolute error per
# screen (0-255 per channel) and the PNGs side by side under build/gx/gxfast/NAME/.
#   tools/gx/gxfast_cmp.sh [NAME...]    (PC build: make pc; at most 3 scenes at a time)
cd "$(dirname "$0")/../.." || exit 2
H=${H:-build/pc/nds4nspire-headless}
G=${ROMS:-$(tools/romdir.sh)}
O=build/gx/gxfast; mkdir -p $O
sel=" $* "
one() { # name rom frames measure args...
    local n=$1 rom=$2 f=$3 m=$4; shift 4
    local d1=$m d2=$(( (m + f) / 2 )) d3=$(( f - 1 ))
    mkdir -p $O/$n
    for g in 0 1; do
        $H "$rom" $f quiet=1 r3d=fast slices=1 jit=1 gxfast=$g dump=$d1+$d2+$d3 out=$O/$n/g$g "$@" > $O/$n/g$g.out 2>&1
    done
    python3 -I tools/gx/ppm_mae.py $O/$n $d1 $d2 $d3 | sed "s/^/$n: /"
}
jobs_=0
go() { if [ "$sel" != "  " ] && [[ "$sel" != *" $1 "* ]]; then return; fi
       one "$@" & jobs_=$((jobs_ + 1)); if [ $jobs_ -ge 3 ]; then wait -n; jobs_=$((jobs_ - 1)); fi; }
while read -r name rom frames measure args; do
    case "$name" in ''|'#'*) continue;; esac
    a=${args%% state=*}
    go $name $G/games/$(basename $rom) $frames $measure $a
done < tools/speed/games.txt
while read -r name rom frames measure args; do
    case "$name" in jamclown|delve|nmap|minecraftds|traffic_escape) ;; *) continue;; esac
    a=(); [ "$args" != "-" ] && a=("$args")
    go $name $G/$rom $frames $measure "${a[@]}"
done < <(grep -v '^#' tools/speed/scenes.txt)
wait
