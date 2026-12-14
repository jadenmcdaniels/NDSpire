#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# ev1 class S switches (DEVNOTES "The event diet"): every game scene of tools/speed/games.txt (with its key script)
# in slice mode with the JIT and the fast rasteriser, once without and once with the switch; frames dumped at the
# timing window's start, middle and end with the mean absolute error per screen and the PNGs side by side
# (tools/gx/ppm_mae.py: g0 = without, g1 = with), the whole run's frame hashes (all=) and PCM (audio=, pcm_diff.py on
# the WAVs: differing frames and the first one). Results under build/ev/cmp/LABEL/NAME.
#   tools/ev/switch_cmp.sh LABEL "SWITCH ARGS" [NAME...]    (PC build: make pc; 2 scenes at a time, 2 runs each)
cd "$(dirname "$0")/../.." || exit 2
LABEL=${1:?label}; SW=${2:?switch args}; shift 2
H=${H:-build/pc/nds4nspire-headless}
G=${ROMS:-$(tools/romdir.sh)}
O=build/ev/cmp/$LABEL; mkdir -p $O
sel=" $* "
one() { # name rom frames measure args...
    local n=$1 rom=$2 f=$3 m=$4; shift 4
    local d1=$m d2=$(( (m + f) / 2 )) d3=$(( f - 1 ))
    mkdir -p $O/$n
    local g
    for g in 0 1; do
        local extra=; [ $g = 1 ] && extra=$SW
        # shellcheck disable=SC2086
        $H "$rom" $f quiet=1 r3d=fast slices=1 jit=1 $extra wav=$O/$n/g$g.wav dump=$d1+$d2+$d3 out=$O/$n/g$g "$@" > $O/$n/g$g.out 2>&1 &
    done
    wait
    local a0 a1
    a0=$(grep -o 'all=[0-9a-f]* audio=[0-9a-f]*' $O/$n/g0.out); a1=$(grep -o 'all=[0-9a-f]* audio=[0-9a-f]*' $O/$n/g1.out)
    echo "$n: without: $a0; with $SW: $a1"
    python3 -I tools/gx/ppm_mae.py $O/$n $d1 $d2 $d3 | sed "s/^/$n: /"
    python3 -I tools/audio/pcm_diff.py $O/$n/g0.wav $O/$n/g1.wav | sed "s/^/$n: pcm: /"
}
jobs_=0
go() { if [ "$sel" != "  " ] && [[ "$sel" != *" $1 "* ]]; then return; fi
       one "$@" & jobs_=$((jobs_ + 1)); if [ $jobs_ -ge 2 ]; then wait -n; jobs_=$((jobs_ - 1)); fi; }
while read -r name rom frames measure args; do
    case "$name" in ''|'#'*) continue;; esac
    a=${args%% state=*}
    go $name $G/games/$(basename $rom) $frames $measure $a
done < tools/speed/games.txt
wait
