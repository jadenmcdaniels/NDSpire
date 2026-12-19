#!/usr/bin/env bash
# Runs one headless job on a real calculator over USB (src/fe/tns_autotest.c says what the program does).
#
#   tools/calc_run.sh JOB [GOLDEN]
#
# JOB: a text file with the headless runner's arguments (ROM FRAMES key=value ..., as tests use with
#      build/pc/nds4nspire-headless; relative paths are taken in the calculator folder). The ROM must already be on
#      the calculator in that folder (as GAME.nds.tns): it is not sent, games are too big to send every run.
# GOLDEN: optional; the result without its "mhz" line is compared with it, exit 1 on a difference.
#
# It sends build/tns/_NDSpire_autotest.tns (make tns-autotest) and the job, waits while you start the program on the
# calculator (one keypress; or reboot with it in Ndless's startup folder), then fetches the result into
# build/calc_run/. While a program runs the OS answers no USB, so the script retries until the result says
# "autotest_end".
#
# Environment: NSPIRE_LINK (default ~/nspire/build/tools/nspire-link), CALC_DIR (calculator folder, default /ndspire),
# TIMEOUT seconds (default 1800), NO_SEND=1 (do not send the program again).
set -u
LINK=${NSPIRE_LINK:-$HOME/nspire/build/tools/nspire-link}
DIR=${CALC_DIR:-/ndspire}
TIMEOUT=${TIMEOUT:-1800}
PROG=build/tns/_NDSpire_autotest.tns
OUT=build/calc_run

[ $# -ge 1 ] && [ -f "$1" ] || { echo "usage: $0 JOB [GOLDEN]" >&2; exit 2; }
JOB=$1 GOLDEN=${2:-}
[ -x "$LINK" ] || { echo "nspire-link not found: $LINK (set NSPIRE_LINK)" >&2; exit 2; }
mkdir -p "$OUT"
link() { "$LINK" "$@" >/dev/null 2>&1; }

if [ "${NO_SEND:-0}" != 1 ]; then
    [ -f "$PROG" ] || { echo "$PROG missing: make tns-autotest" >&2; exit 2; }
    link put -f "$PROG" "$DIR/_NDSpire_autotest.tns" || { echo "could not send the program (calculator connected? $DIR exists?)" >&2; exit 2; }
fi
link rm "$DIR/ndspire_autotest_result.txt.tns"
link rm "$DIR/ndspire_autotest_err.txt.tns"
link put -f "$JOB" "$DIR/ndspire_autotest_job.txt.tns" || { echo "could not send the job" >&2; exit 2; }

echo "Sent. Start _NDSpire_autotest on the calculator (in $DIR). For speed runs unplug USB first, then plug it back."
RES=$OUT/result.txt
rm -f "$RES"
start=$(date +%s)
while :; do
    if link get "$DIR/ndspire_autotest_result.txt.tns" "$RES.part" && grep -q '^autotest_end' "$RES.part"; then
        mv "$RES.part" "$RES"
        break
    fi
    if [ $(( $(date +%s) - start )) -ge "$TIMEOUT" ]; then
        echo "no finished result after ${TIMEOUT}s" >&2
        [ -f "$RES.part" ] && { echo "partial result:"; cat "$RES.part"; }
        exit 3
    fi
    sleep 3
done
link get "$DIR/ndspire_autotest_err.txt.tns" "$OUT/err.txt" || : > "$OUT/err.txt"

cat "$RES"
[ -s "$OUT/err.txt" ] && { echo "--- stderr"; cat "$OUT/err.txt"; }
grep -q '^status ' "$RES" && { echo "FAIL: $(grep '^status ' "$RES")"; exit 1; }
grep -q '^exit 0$' "$RES" || { echo "FAIL: the runner did not exit 0"; exit 1; }
if [ -n "$GOLDEN" ]; then
    if diff <(grep -v '^mhz ' "$RES") <(grep -v '^mhz ' "$GOLDEN") > "$OUT/diff.txt"; then
        echo "PASS (matches $GOLDEN)"
    else
        echo "FAIL: differs from $GOLDEN"; cat "$OUT/diff.txt"; exit 1
    fi
else
    echo "PASS (no golden given)"
fi
