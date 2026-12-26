#!/bin/bash
# tools/calib/slices_on_calc.sh [NAME...]: the scenes of tools/calib/slice.py on the calculator, one after the other: its
# files sent, the job run (JOB_WORDS, default "clock=set396 profruns=0,1": the cable stays in), the files deleted again.
# The server must be up (tools/calc_run.sh --ping). The results: build/calib/results/NAME.txt; a scene that has one is
# not run again (AGAIN=1: it is). Only files whose names start with ndcut_ are ever written or deleted.
set -u
cd "$(dirname "$0")/../.."
LINK=${NSPIRE_LINK:-$HOME/nspire/build/tools/nspire-link} DIR=${CALC_DIR:-/nds} S=${SLICES:-build/calib/slices} R=${RESULTS:-build/calib/results}
JOB_WORDS=${JOB_WORDS:-clock=set396 profruns=0,1}
mkdir -p "$R"
[ $# -gt 0 ] || set -- $(cd "$S" && ls)
clean() { local f; for f in $(timeout 40 "$LINK" ls "$DIR" 2> /dev/null | awk '{print $1}' | grep '^ndcut_'); do timeout 40 "$LINK" rm "$DIR/$f" > /dev/null 2>&1; done; }
bad=0
fresh() {   # the server again, with its memory in one piece (_NDSpire_loop starts it); nothing without the loop
    case $(timeout 20 build/pc/calc_nn cmd restart 2> /dev/null) in *_restart_now) ;; *) return 1 ;; esac
    sleep 6
    for _ in $(seq 20); do timeout 10 build/pc/calc_nn cmd "idle 7200" > /dev/null 2>&1 && return 0; sleep 1; done
    return 1
}
for n; do
    [ -f "$S/$n/job.txt" ] || { echo "$n: no slice"; bad=1; continue; }
    [ "${AGAIN:-0}" = 1 ] || [ ! -f "$R/$n.txt" ] || { echo "$n: has a result"; continue; }
    clean
    sent=1
    for f in "$S/$n"/ndcut_*; do
        for try in 1 2 3; do
            said=$(timeout 60 "$LINK" put -f "$f" "$DIR/${f##*/}" 2>&1) && break
            # (the file can be there whole and only the last answer lost)
            timeout 20 "$LINK" ls "$DIR" 2> /dev/null | grep -q "^ *${f##*/}  *$(stat -c %s "$f")\$" && break
            [ "$try" -lt 3 ] || { echo "$n: ${f##*/} not sent: $said"; sent=0; }
            sleep 2
        done
    done
    [ "$sent" = 1 ] || { bad=1; clean; continue; }
    { cat "$S/$n/job.txt"; echo "$JOB_WORDS timeout=300"; } > "$R/$n.job"
    for try in 1 2; do
        NO_SEND=1 START_WAIT=45 tools/calc_run.sh "$R/$n.job" > "$R/$n.log" 2>&1; rc=$?
        # no room for a cache, the arena in a bad megabyte, or the switch to 396 MHz not made: once more in a server just started
        [ "$rc" = 1 ] && [ "$try" = 1 ] && grep -qE '^status (no_memory|clock_set|sram_level[23])' build/calc_run/result.txt && fresh || break
    done
    [ "$rc" = 2 ] || [ "$rc" = 3 ] || cp build/calc_run/result.txt "$R/$n.got"
    if [ "$rc" = 0 ] && [ "$(grep -c '^done ' "$R/$n.got")" = "$(grep -cxF -f "$S/$n/want.txt" "$R/$n.got")" ]; then
        mv "$R/$n.got" "$R/$n.txt"; echo "$n: ok $(grep '^note timing' "$R/$n.txt" | awk '{ printf "%s %.2f ms  ", $4, $10 / 396000 }')"
    else
        bad=1; echo "$n: FAILED (exit $rc): $(tail -1 "$R/$n.log" | cut -c1-200)"
        [ "$rc" != 3 ] || { echo "the server is gone: stopped"; exit 3; }   # (its files stay: a person starts it again)
    fi
done
clean
exit $bad
