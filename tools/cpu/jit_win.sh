#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Stage 3's quick per-step check: the three games' bench windows (a bench run's boot.state, its arguments) with the
# slice-mode interpreter and with the JIT under qemu-arm (no plugin): every frame hash, the PCM hash and the state
# file at the window's end compared (tools/cpu/jit_ident.sh), or, with LOCK=1, the JIT in lockstep (jitlock=1)
# against the slice interpreter ("N comparisons, 0 diverged"). Not the gate (that is jit_ident_all.sh from boot and
# jit_lockstep_all.sh); a minute or two per game.
#   tools/cpu/jit_win.sh BENCH_LABEL OUT [BIN] [SCENE ...]      (BIN default or "": the binary the bench run timed,
#   its RUN/game_test)
cd "$(dirname "$0")/../.." || exit 2
L=$1; O=$2; BIN=${3:-}; shift $(($# < 3 ? $# : 3))
SC=${*:-mkds nsmb platinum}
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm}
mkdir -p build/jit/win/$O
rc=0
for s in $SC; do
    R=build/speed-arm/runs/$L/$s
    bin=$BIN
    if [ -z "$bin" ]; then
        [ -x "$R/game_test" ] || { echo "$s: no $R/game_test (bench it first: ENGINE=core tools/speed/bench.sh $L $s)" >&2; rc=1; continue; }
        bin=build/jit/win/$O/$s.elf   # (jit_ident.sh runs a *.elf under qemu)
        cp "$R/game_test" "$bin" || exit 2
    fi
    frames=$(awk -v s=$s '$1 == s {print $3}' tools/speed/games.txt)
    common=$(grep -v '^\(out=\|dump=\|measure=\|jit=\|quiet=\)' $R/args.txt | tr '\n' ' ')
    if [ "${LOCK:-0}" = 1 ]; then
        printf '%s\n' quiet=1 $common jit=1 jitlock=1 > build/jit/win/$O/$s.lock.args
        ( "$QEMU" -cpu arm926 "$bin" $R/rom.nds $frames args=build/jit/win/$O/$s.lock.args > build/jit/win/$O/$s.lock.out 2> build/jit/win/$O/$s.lock.err
          echo "$s: exit $? $(grep -o 'lockstep [0-9]* compared [0-9]* diverged' build/jit/win/$O/$s.lock.err | tr '\n' ' ') $(grep -h 'DIVERGENCE' build/jit/win/$O/$s.lock.err | head -1)" ) &
    else
        tools/cpu/jit_ident.sh "$bin" "win-$O-$s" $R/rom.nds $frames "$common audio=1" "jit=0" "jit=1" $((frames - 1)) &
    fi
done
wait
exit $rc
