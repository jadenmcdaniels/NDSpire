#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# State loads under the JIT (DESIGN section 7's "state loads at frames 500/1000/2000"): the PC build's slice
# interpreter saves each game's state at those frames; BIN then loads each and runs AFTER more frames with the slice
# interpreter and with the JIT: every frame hash, the PCM hash and a state file at the end must be identical.
#   tools/cpu/jit_ident_states.sh BIN LABEL [AFTER=300] ["EXTRA JIT ARGS"]
cd "$(dirname "$0")/../.." || exit 2
BIN=$1; LABEL=$2; AFTER=${3:-300}; EXTRA=${4:-}
ROMS=${ROMS:-$(tools/romdir.sh)}
D=build/jit/ident/$LABEL-states; mkdir -p "$D"
rc=0
for g in mkds nsmb platinum; do
    build/pc/nds4nspire-headless "$ROMS/games/$g.nds" 2001 quiet=1 slices=1 audio=1 args=tests/suites/noods_games/$g.keys \
        savestate=500:$D/$g.500.state savestate=1000:$D/$g.1000.state savestate=2000:$D/$g.2000.state > "$D/$g.make.txt" 2>&1 || rc=1
done
for g in mkds nsmb platinum; do
    for f in 500 1000 2000; do
        tools/cpu/jit_ident.sh "$BIN" "$LABEL-st-$g-$f" "$ROMS/games/$g.nds" $((f + AFTER)) \
            "slices=1 audio=1 args=tests/suites/noods_games/$g.keys loadstate=$D/$g.$f.state" "jit=0" "jit=1 $EXTRA" $((f + AFTER - 5)) || rc=1
    done
done
exit $rc
