#!/bin/bash
# tools/calib/model_scenes.sh TAG TIMINGS_FILE [NAME...]: the speed model on the scenes that have a calculator result
# (tools/calib/slices_on_calc.sh), as the jobs ran: profclock 0 and 1. 4 at a time (JOBS). Into build/calib/model/TAG/;
# then tools/calib/scenes.py TAG... STATES: a bench.sh run folder with NAME/boot.state.
set -u
cd "$(dirname "$0")/../.."
tag=$1 tf=$2; shift 2
[ $# -gt 0 ] || set -- $(cd build/calib/results && ls *.txt | sed 's/\.txt$//')
export TIMINGS="$(cat "$tf")${XT:-}" ENGINE=core NDS_BENCH_PREBUILT=1 CORE_ARMBIN=build/arm-autotest/nds4nspire.elf STATES
out=build/calib/model/$tag; mkdir -p "$out"
one() {
    local n=$1 p=$2 rom frames measure keys
    read -r _ rom frames measure keys < <(grep -hE "^$n " tools/speed/games.txt tools/speed/heldout.txt)
    keys=$(grep -oE 'args=[^ ]+' <<< "$keys")
    tools/speed/calc_speed.sh "cal-$3-$n-p$p" "build/roms/$rom" "$frames" "$measure" $(grep -v '^#' tools/speed/shipped.txt) cache=2M \
        $keys profclock=$p loadstate="$STATES/$n/boot.state" > "$4/$n-p$p.log" 2>&1 || echo "$n p$p: exit $?"
}
export -f one
for n; do for p in ${PROF:-0 1}; do echo "$n $p"; done; done | xargs -P "${JOBS:-4}" -L 1 bash -c 'one "$2" "$3" "$0" "$1"' "$tag" "$out"
