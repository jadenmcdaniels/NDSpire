#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# gx1: tools/gx/bin_ident.sh over the three bench games, from boot through their bench windows, in the exact
# interpreter (r3d=fast) and in slice mode with the JIT (r3d=fast slices=1 jit=1); PC builds.
#   tools/gx/ident_games.sh BIN_A BIN_B [TAG]
cd "$(dirname "$0")/../.." || exit 2
A=$1; B=$2; TAG=${3:-x}; R=${ROMS:-$(tools/romdir.sh)}/games
rc=0
for cfg in "r3d=fast" "r3d=fast slices=1 jit=1"; do
    c=$(echo "$cfg" | tr -d ' =')
    tools/gx/bin_ident.sh "$A" "$B" $TAG-mkds-$c $R/mkds.nds 2460 "args=tools/speed/games/mkds.keys $cfg" 1200 2300 || rc=1 &
    tools/gx/bin_ident.sh "$A" "$B" $TAG-nsmb-$c $R/nsmb.nds 3700 "args=tools/speed/games/nsmb.keys $cfg" 2000 3500 || rc=1 &
    tools/gx/bin_ident.sh "$A" "$B" $TAG-plat-$c $R/platinum.nds 19360 "args=tools/speed/games/platinum.keys $cfg" 19100 19300 || rc=1 &
    wait
done
exit $rc
