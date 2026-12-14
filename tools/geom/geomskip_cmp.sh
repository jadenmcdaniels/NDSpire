#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# geom2 step 1: the geometry skip (headless geomskip=1, devices.h nds_core_set_render_ahead) against the same runs
# without it. Every game scene of tools/speed/games.txt (from boot with its key script) and the 3D homebrew scenes of
# tools/speed/scenes.txt, slice mode + JIT + r3d=fast, in four configurations:
#   r3: render=3 shown=top     r2: render=2 (both screens)     bot: shown=bottom (the 3D screen hidden)
#   rnd: render=3 shown=top with geomskip=2 (a random plan: the core builds what it skipped whenever it is read)
# Each pair is compared frame by frame (hash=all: every drawn screen), and the skip run's "geom" counters printed.
# Then, for the four bench scenes (nsmb-intro, mkds, nsmb, platinum), a state saved by the r3 skip run at a drawn
# frame in the timing window is loaded and run to the end with and without the skip: both must give the frames of
# the r3 run without it.
#   tools/geom/geomskip_cmp.sh [NAME...]    (PC build: make pc; H= another build; at most 3 scenes at a time)
# Results: build/geom/cmp/NAME/{CONF}{0,1}.out; one line per comparison; exit 1 on any difference.
cd "$(dirname "$0")/../.." || exit 2
H=${H:-build/pc/nds4nspire-headless}
G=${ROMS:-$(tools/romdir.sh)}
O=build/geom/cmp; mkdir -p $O
CONFS=${CONFS:-r3 r2 bot rnd}
: > $O/summary.txt
sel=" $* "
cargs() { case $1 in r3) echo "render=3 shown=top";; r2) echo "render=2";; bot) echo "shown=bottom";; rnd) echo "render=3 shown=top";; esac; }
frames_of() { grep '^frame ' "$1"; }
one() { # name rom frames measure args...
    local n=$1 rom=$2 f=$3 m=$4; shift 4
    mkdir -p $O/$n
    for c in $CONFS; do
        local gs=1; [ $c = rnd ] && gs=2
        # shellcheck disable=SC2046
        $H "$rom" $f hash=all r3d=fast slices=1 jit=1 $(cargs $c) "$@" > $O/$n/${c}0.out 2> $O/$n/${c}0.err
        # shellcheck disable=SC2046
        $H "$rom" $f hash=all r3d=fast slices=1 jit=1 $(cargs $c) geomskip=$gs "$@" > $O/$n/${c}1.out 2> $O/$n/${c}1.err
        local a b
        a=$(frames_of $O/$n/${c}0.out | md5sum); b=$(frames_of $O/$n/${c}1.out | md5sum)
        local drawn; drawn=$(frames_of $O/$n/${c}0.out | grep -vc 'top=- bottom=-')
        if [ "$a" = "$b" ] && [ "$(frames_of $O/$n/${c}0.out | wc -l)" -eq "$f" ]; then
            echo "$n $c: $f frames ($drawn drawn) identical; $(grep -h '^geom ' $O/$n/${c}1.out)"
        else
            echo "$n $c: DIFFERS: first $(diff <(frames_of $O/$n/${c}0.out) <(frames_of $O/$n/${c}1.out) | grep '^[<>]' | head -n 2 | tr '\n' ' ')"
        fi
    done
    case $n in nsmb-intro|mkds|nsmb|platinum) ;; *) return;; esac
    # a state saved by the skip run at a drawn frame (render=3: a multiple of 3) in the window
    local s=$(( ( (m + f) / 2 ) / 3 * 3 ))
    $H "$rom" $((s + 1)) quiet=1 r3d=fast slices=1 jit=1 render=3 shown=top geomskip=1 savestate=$s:$O/$n/s.state "$@" > $O/$n/ss.out 2> $O/$n/ss.err
    for gs in 0 1; do
        $H "$rom" $f hash=all r3d=fast slices=1 jit=1 render=3 shown=top geomskip=$gs loadstate=$O/$n/s.state "$@" > $O/$n/ls$gs.out 2> $O/$n/ls$gs.err
        local a b
        a=$(frames_of $O/$n/r30.out | awk -v s=$s '$2 > s' | md5sum); b=$(frames_of $O/$n/ls$gs.out | md5sum)
        if [ "$a" = "$b" ] && [ "$(frames_of $O/$n/ls$gs.out | wc -l)" -eq $((f - s - 1)) ]; then
            echo "$n state at $s (skip run) loaded, geomskip=$gs: frames $((s + 1))-$((f - 1)) identical to the run without the skip"
        else
            echo "$n state at $s loaded, geomskip=$gs: DIFFERS"
        fi
    done
}
jobs_=0
go() { if [ "$sel" != "  " ] && [[ "$sel" != *" $1 "* ]]; then return; fi
       one "$@" | tee -a $O/summary.txt & jobs_=$((jobs_ + 1)); if [ $jobs_ -ge 3 ]; then wait -n; jobs_=$((jobs_ - 1)); fi; }
while read -r name rom frames measure args; do
    case "$name" in ''|'#'*) continue;; esac
    a=${args%% state=*}; [ "$a" = "${a#state=}" ] || a=
    go $name $G/games/$(basename $rom) $frames $measure $a
done < tools/speed/games.txt
while read -r name rom frames measure args; do
    case "$name" in jamclown|delve|nmap|minecraftds|traffic_escape) ;; *) continue;; esac
    a=(); [ "$args" != "-" ] && a=("$args")
    go $name $G/$rom $frames $measure "${a[@]}"
done < <(grep -v '^#' tools/speed/scenes.txt)
wait
if grep -q DIFFERS $O/summary.txt; then echo "DIFFERENCES"; exit 1; fi
echo "all comparisons identical"
