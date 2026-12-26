#!/bin/bash
# tools/sram_probe/calc_sram3.sh [cable]: the on-chip SRAM's level 3 probe (sram3_probe.c, EXP-0116) on the calculator with
# no hand on it, as a job of the autotest's server. First: make tns-autotest SRAM_PROBE=1 PGO=1, and the server up as that
# build (_NDSpire_loop started by a person, then tools/calc_run.sh --update). "cable": the probe asks for the cable to be
# pulled and put back by hand.
#
# The probe puts the calculator on the USB bus for some 20 s, four times. Each time this lists the folder, sends a 64 KB
# file and deletes it: the OS's USB and file code run while the 13 pages are watched or hold a pattern. It never downloads
# and never resets the port (docs/CALC-AUTOTEST.md). The log comes over the data channel: build/calc_run/sram3_probe.txt.
# Exit: 0 pages passed, 1 none, 2 no server or another build, 3 no result (the log is still on the calculator: the job
# "sram3probe 0" says it).
set -u
cd "$(dirname "$0")/../.." || exit 2
LINK=${NSPIRE_LINK:-$HOME/nspire/build/tools/nspire-link} DIR=${CALC_DIR:-/nds} NN=${CALC_NN_BIN:-build/pc/calc_nn}
OUT=build/calc_run RES=build/calc_run/sram3_probe.txt TMP_NAME=ndsram3_usb.tmp.tns
TIMEOUT=${TIMEOUT:-400}
mkdir -p "$OUT"
place() { lsusb -d "${CALC_USB_ID:-0451:e022}" 2> /dev/null | sed -n '1s/: ID.*//p'; }
nn() { timeout 20 "$NN" "$@"; }
seq_now() { local s; s=$(nn status 2> /dev/null) || return 1; s=${s#* seq }; echo "${s%% *}"; }
say() { echo "$(date +%T) $*"; }

[ -n "$(place)" ] || { echo "no calculator on USB" >&2; exit 2; }
want=$(cat build/tns/_NDSpire_autotest.build)
said=$(nn cmd build 2>&1)
case $said in *_build_"$want") ;; *) echo "the server is not up as the build here, $want (${said:-no answer})" >&2; exit 2 ;; esac
seq0=$(seq_now) || { echo "the server does not say its state" >&2; exit 2; }
words="sram3probe 1 timeout=$TIMEOUT"
[ "${1:-}" != cable ] || words="$words cable=1"
printf 'job_id=sram3x%s\n%s\njob_end\n' "$(date +%s)" "$words" > "$OUT/sram3_job.txt"
head -c 65536 /dev/urandom > "$OUT/$TMP_NAME"
at=$(place)
nn job "$OUT/sram3_job.txt" > /dev/null || { echo "the job did not go" >&2; exit 2; }
say "job sent: $words"
end=$(( $(date +%s) + TIMEOUT + 120 )) came=0
while [ "$(date +%s)" -lt "$end" ]; do
    now=$(place)
    if [ -z "$now" ]; then [ -z "$at" ] || say "off the bus"; at=""; sleep 0.5; continue; fi
    if [ "$now" != "$at" ]; then
        at=$now came=$(date +%s)
        say "on the bus"
        sleep 2
        if timeout 12 "$LINK" ls "$DIR" > "$OUT/sram3_ls.txt" 2>&1; then say "  folder listed: $(wc -l < "$OUT/sram3_ls.txt") lines"; else say "  listing failed"; fi
        if timeout 12 "$LINK" put -f "$OUT/$TMP_NAME" "$DIR/$TMP_NAME" > /dev/null 2>&1; then say "  64 KB sent"; else say "  sending failed"; fi
        if timeout 12 "$LINK" rm "$DIR/$TMP_NAME" > /dev/null 2>&1; then say "  and deleted"; else say "  deleting failed"; fi
        continue
    fi
    # still there after the probe's 20 s: the job is over (or a hand is asked for the cable)
    if [ $(( $(date +%s) - came )) -ge 26 ]; then
        seq=$(seq_now)
        if [ -n "$seq" ] && [ "$seq" != 0 ] && [ "$seq" != "$seq0" ]; then
            timeout 60 "$NN" result "$RES" "$seq" || { sleep 2; continue; }
            say "the log: $RES"
            cat "$RES"
            grep -q '^exit 0$' "$RES"; exit
        fi
        sleep 3
    fi
    sleep 1
done
echo "no result in time: the last line of the log on the calculator names the step (the job \"sram3probe 0\")" >&2
exit 3
