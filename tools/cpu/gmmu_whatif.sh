#!/bin/bash
# What guest RAM through the calculator's MMU would save (step 4; docs/GUEST-MMU-PLAN.md stage 1), in the speed model:
#   tools/cpu/gmmu_whatif.sh LABEL "VARIANT..." [SCENE...]
# For each scene of tools/speed/games.txt, in the shipped configuration with the calculator's measured timings: a plain
# run (LABEL-base/SCENE; kept when it is there), whose symbols.txt names the JIT's stubs, then one run a variant.
# VARIANT: NAME:PLUGIN-ARGS, e.g. all:gmmu=7 (tools/calc_speed/arm926.c, gmmu=). JOBS=N runs at a time (default 8).
# Build first: make pc arm-pgo plugin PGO=1. The program is the same in every run: the frames' hashes must be too.
set -uo pipefail
cd "$(dirname "$0")/../.."
LABEL=$1 VARIANTS=$2; shift 2
[ $# -gt 0 ] || set -- platinum plat-walk-long plat-door plat-bag nsmb mkds
B=build/speed-arm/runs JOBS=${JOBS:-8}
ROMS=${ROMS:-$(tools/romdir.sh)}
export ENGINE=core NDS_BENCH_PREBUILT=1 CORE_ARMBIN=${CORE_ARMBIN:-build/arm-pgo/nds4nspire.elf}
T="$(<tools/calib/measured_timings.txt),fsplit=6000000"
shipped=$(grep -v '^#' tools/speed/shipped.txt)
off() { sed -n "s/^#define $1 //p" build/gen/jit_offsets.h; }
O="gmmutlb=$(off JO_TLB),gmmudtcm=$(off JO_DTCM_BASE)"
run() {   # NAME SCENE TIMINGS
    local rom frames measure args
    read -r _ rom frames measure args < <(awk -v s="$2" '$1 == s' tools/speed/games.txt)
    mkdir -p "$B/$1"
    # shellcheck disable=SC2086
    TIMINGS=$3 tools/speed/calc_speed.sh "$1/$2" "$ROMS/$rom" "$frames" "$measure" $shipped $args > "$B/$1/$2.log" 2>&1 ||
        echo "FAILED: $1/$2 (see $B/$1/$2.log)"
}
slot() { while (( $(jobs -rp | wc -l) >= JOBS )); do wait -n; done; }
for s in "$@"; do [ -s "$B/$LABEL-base/$s/report.txt" ] || { slot; run "$LABEL-base" "$s" "$T" & }; done
wait
for s in "$@"; do for v in $VARIANTS; do
    slot; run "$LABEL-${v%%:*}" "$s" "$T,$O,gmmusyms=$B/$LABEL-base/$s/symbols.txt,${v#*:}" &
done; done
wait
python3 -I tools/cpu/gmmu_report.py "$B/$LABEL" "$*" base $(for v in $VARIANTS; do echo "${v%%:*}"; done)
