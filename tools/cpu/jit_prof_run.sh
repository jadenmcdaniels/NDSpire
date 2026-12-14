#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The JIT's profiling counters over a bench window (make arm-qemu JITPROF=1 first): runs build/jitprof's program under
# plain qemu-arm (no plugin) from a bench run's boot.state with the run's own arguments, for its frame count, and keeps
# the "jitprof:" lines. JITPROF_SKIP frames (default: MEASURE - state frame) are skipped, as the bench skips them.
#   tools/cpu/jit_prof_run.sh BENCH_LABEL OUT_LABEL [SCENE ...]      (default scenes mkds nsmb platinum; 3 at a time)
set -u
cd "$(dirname "$0")/../.."
L=$1; O=$2; shift 2
SC=${*:-mkds nsmb platinum}
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm}
mkdir -p build/jit/prof/$O
for s in $SC; do
    R=build/speed-arm/runs/$L/$s
    frames=$(awk -v s=$s '$1 == s {print $3}' tools/speed/games.txt)
    meas=$(grep '^measure=' $R/args.txt | cut -d= -f2)
    st=$(grep -o 'state=[0-9]*' <(awk -v s=$s '$1 == s' tools/speed/games.txt) | cut -d= -f2)
    grep -v '^\(out=\|dump=\|measure=\)' $R/args.txt > build/jit/prof/$O/$s.args
    ( JITPROF_SKIP=$((meas - st - 1)) "$QEMU" -cpu arm926 build/jitprof/arm-qemu/nds4nspire.elf $R/rom.nds $frames \
        args=build/jit/prof/$O/$s.args > build/jit/prof/$O/$s.out 2> build/jit/prof/$O/$s.err; echo "$s exit $?" ) &
done
wait
