#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# dec06-geomcuts: one switch on against off in one binary over the lane's gate (tools/geom/skimident.sh per window):
#   SWITCH=geomNAME [ON=n] tools/geom/identall.sh [pc|arm|all]
# pc: the PC build from power-on, Twinleaf fast and default (19,360 frames), the house route (20,050), MKDS default
# and fast (2,460), NSMB default and fast (3,700); arm: the ARM build under qemu-arm from the bench states in
# build/states/{plat-fast,plat-def,door-def,nsmb-def,mkds-def}.state (a model run's boot.state: copy them there),
# three at a time. Every frame's picture hashes, the final line and the state saved after the last frame. Prints one
# line a window; exit 1 on any difference.
set -u
cd "$(dirname "$0")/../.." || exit 2
: "${SWITCH:?SWITCH=geomNAME}"
WHAT=${1:-all}
G=${ROMS:-$(tools/romdir.sh)}/games
K=tools/speed/games
T="r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 out565=1 sram=2"
FAST="gxfast=2 spusilent=2"; DEF="gxfast=0 spusilent=1"
D=build/skimident; mkdir -p "$D"
s=${SWITCH#geom}
run() { # LABEL ROM FRAMES args...
    local l=$1; shift
    tools/geom/skimident.sh "$l" "$@" > "$D/$l-$s.line" 2>&1 || echo "$l" >> "$D/identall-$s.failed"
}
: > "$D/identall-$s.failed"
if [ "$WHAT" != arm ]; then
    # shellcheck disable=SC2086
    {
    run id-pc-tw-fast "$G/platinum.nds" 19360 args=$K/platinum.keys $T $FAST &
    run id-pc-tw-def "$G/platinum.nds" 19360 args=$K/platinum.keys $T $DEF &
    run id-pc-door-def "$G/platinum.nds" 20050 args=$K/plat-door.keys $T $DEF &
    run id-pc-mkds-def "$G/mkds.nds" 2460 args=$K/mkds.keys $T $DEF &
    run id-pc-mkds-fast "$G/mkds.nds" 2460 args=$K/mkds.keys $T $FAST &
    run id-pc-nsmb-def "$G/nsmb.nds" 3700 args=$K/nsmb.keys $T $DEF &
    run id-pc-nsmb-fast "$G/nsmb.nds" 3700 args=$K/nsmb.keys $T $FAST &
    wait
    }
fi
if [ "$WHAT" != pc ]; then
    export ARM=1
    # shellcheck disable=SC2086
    {
    run id-arm-tw-fast "$G/platinum.nds" 19360 args=$K/platinum.keys $T $FAST loadstate=build/states/plat-fast.state &
    run id-arm-tw-def "$G/platinum.nds" 19360 args=$K/platinum.keys $T $DEF loadstate=build/states/plat-def.state &
    run id-arm-door-def "$G/platinum.nds" 20050 args=$K/plat-door.keys $T $DEF loadstate=build/states/door-def.state &
    wait
    run id-arm-nsmb-def "$G/nsmb.nds" 3700 args=$K/nsmb.keys $T $DEF loadstate=build/states/nsmb-def.state &
    run id-arm-mkds-def "$G/mkds.nds" 2460 args=$K/mkds.keys $T $DEF loadstate=build/states/mkds-def.state &
    wait
    }
fi
pcs="id-pc-tw-fast id-pc-tw-def id-pc-door-def id-pc-mkds-def id-pc-mkds-fast id-pc-nsmb-def id-pc-nsmb-fast"
arms="id-arm-tw-fast id-arm-tw-def id-arm-door-def id-arm-nsmb-def id-arm-mkds-def"
case $WHAT in pc) ls=$pcs;; arm) ls=$arms;; *) ls="$pcs $arms";; esac
for l in $ls; do cut -c1-220 "$D/$l-$s.line"; done
[ ! -s "$D/identall-$s.failed" ]
