#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Lockstep gate of the CPU track (TESTING.md 13): the three games from boot to their bench windows' ends with the
# noods_games key scripts, and the eight homebrew ROMs of tools/speed/scenes.txt for max(1000, scene frames) with
# their key scripts, each on the PC build with lockstep=1 (block interpreter against NooDS's interpreter after every
# guest instruction). Logs in build/lockstep/LABEL/NAME.log; one summary line per run; exit 1 on any divergence.
#   tools/cpu/lockstep_all.sh LABEL [NAME ...]     (JOBS=N parallel runs, default 4; EXTRA='args' appended)
# LOCK=0: the same runs without lockstep (the block core under its real driver, interp_drive); each run's hashes must
# equal those of build/lockstep/REF/NAME.log (REF=label of an earlier lockstep run): checks the driver, which lockstep's
# one-instruction stepper does not use
set -u
cd "$(dirname "$0")/../.."
LABEL=${1:?label}; shift
JOBS=${JOBS:-4}
ROMS=${ROMS:-$(tools/romdir.sh)}
BIN=build/pc/nds4nspire-headless
OUT=build/lockstep/$LABEL
mkdir -p "$OUT"
declare -a NAMES CMDS
add() { NAMES+=("$1"); CMDS+=("$2"); }
add mkds     "$ROMS/games/mkds.nds 2460 args=tests/suites/noods_games/mkds.keys"
add nsmb     "$ROMS/games/nsmb.nds 3700 args=tests/suites/noods_games/nsmb.keys"
add platinum "$ROMS/games/platinum.nds 19360 args=tests/suites/noods_games/platinum.keys"
while read -r name rom frames measure keys; do
    case "$name" in ""|\#*) continue;; esac
    [ -f "$ROMS/$rom" ] || continue
    n=$frames; [ "$n" -lt 1000 ] && n=1000
    k=""; [ "$keys" != "-" ] && k="$keys"
    add "$name" "$ROMS/$rom $n $k"
done < <(grep -v '^#' tools/speed/scenes.txt | grep -v 'games/')
run_one() {
    local name=$1 cmd=$2
    # shellcheck disable=SC2086
    if [ "${LOCK:-1}" = 1 ]; then
        $BIN $cmd quiet=1 cpu=block lockstep=1 ${EXTRA:-} > "$OUT/$name.log" 2>&1
    else
        $BIN $cmd quiet=1 cpu=block ${EXTRA:-} > "$OUT/$name.log" 2>&1
    fi
    local rc=$? cpu
    cpu=$(grep -o 'lockstep compared [0-9]* divergences [0-9]*' "$OUT/$name.log" | tail -1)
    if [ "${LOCK:-1}" != 1 ]; then
        local want got
        want=$(grep -o 'done frames=[0-9]* .*' "build/lockstep/${REF:?REF=label}/$name.log" | tail -1)
        got=$(grep -o 'done frames=[0-9]* .*' "$OUT/$name.log" | tail -1)
        if [ -n "$got" ] && [ "$got" = "$want" ]; then cpu="hashes equal $REF divergences 0"; else cpu="HASHES DIFFER from $REF"; fi
    fi
    printf '%-15s rc=%d %s %s\n' "$name" "$rc" "${cpu:-NO SUMMARY}" "$(grep -o 'done frames=[0-9]* .*' "$OUT/$name.log" | tail -1)"
}
sel=("$@")
pids=()
for i in "${!NAMES[@]}"; do
    name=${NAMES[$i]}
    if [ ${#sel[@]} -gt 0 ] && [[ ! " ${sel[*]} " == *" $name "* ]]; then continue; fi
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
    run_one "$name" "${CMDS[$i]}" &
done
wait
fail=0
for f in "$OUT"/*.log; do
    if [ "${LOCK:-1}" = 1 ]; then grep -q 'divergences 0' "$f" || fail=1
    else   # LOCK=0: the run's hashes against the lockstep run REF's (the logs hold no lockstep summary)
        n=$(basename "$f")
        [ "$(grep -o 'done frames=[0-9]* .*' "$f" | tail -1)" = "$(grep -o 'done frames=[0-9]* .*' "build/lockstep/$REF/$n" | tail -1)" ] || fail=1
    fi
done
exit $fail
