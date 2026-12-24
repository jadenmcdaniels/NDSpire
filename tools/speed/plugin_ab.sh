#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The ARM926 plugin against the per-instruction plugin it replaced (fast-model, 2026-12-12): same programs, same
# environment, every output file compared byte for byte.
#   tools/speed/plugin_ab.sh [progs] [scene]      (make plugin-check: both; default both)
#     progs  the known programs (tools/calc_speed/plugin_progs.S) with 7 option sets (TLB, JIT stale tracking and
#            invalidate, fastmark, pages/dlines/causes, fsplit, wi=, what-if cache shapes, replacement policies,
#            scatter, data fast region), each under the reference plugin and the new one in its default (per-TB, bulk),
#            bulk=0 and pertb=0 modes: 77 cases x 3, about 1 minute
#     scene  rockwrestler (homebrew), 160 frames timed from 100, this repo's core (build/arm-qemu) under
#            tools/speed/calc_speed.sh with FUNCS=25 and ANNOTATE: model.out, .misses, run.txt, report.txt and the
#            printed report (with the annotation) compared; about 2 minutes, 2 qemu-arm
# The reference is build/speed/arm926-ref.so (make plugin-ref: tools/calc_speed/arm926.c at PLUGIN_REF, default fb6963b,
# the v1.0 plugin before EXP-0100/0101). Both plugins are copied to paths of the same length so the guest's environment
# (calc_speed.sh exports CORE_PLUGIN) has the same size: qemu-arm puts it on the guest's stack (DEVNOTES fast-gates).
# Exit status 0 when everything is identical.
set -uo pipefail
cd "$(dirname "$0")/../.."
. "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
export TMPDIR=$PWD/build/tmp
mkdir -p "$TMPDIR" build/speed/ab
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
make -s plugin plugin-ref build/plugin_tests/progs.elf || exit 1
cp build/speed/arm926-ref.so build/speed/ab/ref.so && cp build/speed/arm926.so build/speed/ab/new.so || exit 1
parts=${*:-progs scene}
bad=0

if [[ " $parts " == *" progs "* ]]; then
    E=build/plugin_tests/progs.elf
    sym() { arm-none-eabi-nm "$E" | awk -v s="$1" '$3 == s {print $1}'; }
    M=$(sym mark) J=$(sym jitbuf) I=$(sym inval) F=$(sym fastmark) C=$(sym coldbuf)
    JH=$(printf %x $((0x$J + 128)))
    T=$(cat tools/calib/stream_timings.txt)
    JX=",jitlo=$J,jithi=$JH,inval=$I"
    sets=("" ",$T" "$JX,fastmark=$F,pages=1,dlines=1,causes=1,mcr=3" ",$T$JX,fastmark=$F,pages=1,dlines=1,causes=1,fsplit=500"
          "$JX,wir=$J-$JH,wi=7"
          ",repl=counter,isize=1024,iways=32,dsize=4800,dways=3,dfastlo=$C,dfasthi=$(printf %x $((0x$C + 4096)))"
          ",repl=random,fast=$C-$(printf %x $((0x$C + 8192))),scatter=28,tlb=1,tlbsdram=0-fff$JX")
    n=0 nf=0 nd=0
    for mode in "" ",bulk=0" ",pertb=0"; do
        for p in 0 1 2 3 4 5 6 7 8 9 ':'; do
            for x in "${sets[@]}"; do
                D=$(mktemp -d build/speed/ab/p.XXXXXX)
                tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/ab/ref.so,mark=$M,out=$D/a.out$x" -- "$E" "$p" > /dev/null 2>&1 || { echo "progs: reference failed: $p $x"; nd=$((nd + 1)); }
                tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/ab/new.so,mark=$M,out=$D/b.out$x$mode" -- "$E" "$p" > /dev/null 2>&1 || { echo "progs: new failed: $p $x$mode"; nd=$((nd + 1)); }
                n=$((n + 1))
                for f in $(cd "$D" && ls a.out* | sed 's/^a//'); do
                    nf=$((nf + 1))
                    cmp -s "$D/a$f" "$D/b$f" || { echo "progs: differ: program $p, options '$x$mode', file $f ($D)"; nd=$((nd + 1)); }
                done
            done
        done
    done
    # the measured timings (first=, utlb=, ...), which the reference does not have: the new plugin's modes against its own
    # per-instruction one
    T=$(cat tools/calib/measured_timings.txt)
    for p in 0 1 2 3 4 5 6 7 8 9 ':'; do
        for x in ",$T" ",$T$JX,fastmark=$F,pages=1,dlines=1,causes=1"; do
            D=$(mktemp -d build/speed/ab/p.XXXXXX)
            for mode in ",pertb=0" "" ",bulk=0"; do
                tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/ab/new.so,mark=$M,out=$D/${mode//[,=]/}.out$x$mode" -- "$E" "$p" > /dev/null 2>&1 || { echo "progs: new failed: $p $x$mode"; nd=$((nd + 1)); }
                [ "$mode" != ",pertb=0" ] || continue
                n=$((n + 1))
                for f in $(cd "$D" && ls pertb0.out* | sed 's/^pertb0//'); do
                    nf=$((nf + 1))
                    cmp -s "$D/pertb0$f" "$D/${mode//[,=]/}$f" || { echo "progs: differ: program $p, options '$x$mode' against pertb=0, file $f ($D)"; nd=$((nd + 1)); }
                done
            done
        done
    done
    echo "progs: $n cases, $nf output files compared, $nd differing or failed"
    bad=$((bad + nd))
fi

if [[ " $parts " == *" scene "* ]]; then
    make -s pc arm-qemu || exit 1
    ROM=$(tools/romdir.sh)/rockwrestler.nds
    export ENGINE=core NDS_BENCH_PREBUILT=1 FUNCS=25 ANNOTATE="jit_write_code interp_calloc"
    TIMINGS=$(cat tools/calib/stream_timings.txt)
    export TIMINGS
    for v in ref new; do
        CORE_PLUGIN=build/speed/ab/$v.so tools/speed/calc_speed.sh "pab-$v" "$ROM" 160 100 > "build/speed/ab/scene-$v.txt" 2>&1 &
    done
    wait
    R=build/speed-arm/runs
    for f in model.out model.out.misses run.txt report.txt; do
        cmp -s "$R/pab-ref/$f" "$R/pab-new/$f" || { echo "scene: differ: $f"; bad=$((bad + 1)); }
    done
    if ! diff <(sed 's/pab-ref/pab-RUN/g' build/speed/ab/scene-ref.txt) <(sed 's/pab-new/pab-RUN/g' build/speed/ab/scene-new.txt) > /dev/null; then
        echo "scene: the printed reports differ (build/speed/ab/scene-{ref,new}.txt)"; bad=$((bad + 1))
    fi
    grep -q "^pcs" "$R/pab-new/model.out" || { echo "scene: no model output"; bad=$((bad + 1)); }
    echo "scene: rockwrestler 160 frames: $(awk '$1 == "cycles" {print $4, "instructions,", $2, "cycles"}' "$R/pab-new/model.out")"
fi
if (( bad )); then echo "plugin A/B: $bad differences"; exit 1; fi
echo "plugin A/B: identical"
