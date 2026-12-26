#!/bin/bash
# tools/sram_probe/calc_sram3.sh [cable]: the on-chip SRAM's level 3 probe (sram3_probe.c, EXP-0116) on the calculator with
# no hand on it, as a job of the autotest's server. First: make tns-autotest SRAM_PROBE=1 PGO=1, and the server up as that
# build (_NDSpire_loop started by a person, then tools/calc_run.sh --update). "cable": the probe asks for the cable to be
# pulled and put back by hand.
#
# The probe puts the calculator on the USB bus for some 20 s, four times. Each time this lists the folder, sends a 64 KB
# file and deletes it: the OS's USB and file code run while the 13 pages are watched or hold a pattern. It never downloads
# and never resets the port (docs/CALC-AUTOTEST.md). The log comes over the data channel: build/calc_run/sram3_probe.txt.
# When the channel does not answer (or CALC_NN=0) everything goes by files, and of the log only its first lines and its last
# (the verdict and the mask) come: all of it is on the calculator, nds4nspire_sram3_probe.txt.tns.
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
P=ndspire_autotest
link() { timeout "$1" "$LINK" "${@:2}"; }
names() { link 20 ls "$DIR" 2> /dev/null | awk '{print $1}'; }
# a file for the server, which may take it before nspire-link has looked at its size there: that is a delivery
give() { local o; o=$(link 30 put -f "$1" "$DIR/$2" 2>&1) || case $o in *"size on the calculator doesn't match"*) ;; *) return 1 ;; esac; }
cmd_file() {   # the answer of a command sent as a file: the newest say_ name with the command in it
    printf '%s\n' "$1" > "$OUT/cmd.txt"
    give "$OUT/cmd.txt" "${P}_cmd.txt.tns" || return 1
    for _ in 1 2 3 4; do sleep 3; names | grep "^${P}_say_[0-9]*_$1" && return 0; done
    return 1
}
# the result from the file names (docs/CALC-AUTOTEST.md), its pieces then deleted; 1: none that is whole
result_files() {
    local all end seq i f hex=""
    all=$(names | grep "^${P}_o[0-9]") || return 1
    end=$(grep "_end_[0-9]*\.tns$" <<< "$all" | sort | tail -1); [ -n "$end" ] || return 1
    seq=${end#"${P}_o"}; seq=${seq%%_*}; end=${end##*_end_}
    for (( i = 0; i < ${end%.tns}; i++ )); do
        f=$(grep "^${P}_o${seq}_$(printf %03d "$i")_" <<< "$all") || return 1
        f=${f##*_}; hex+=${f%.tns}
    done
    xxd -r -p <<< "$hex" > "$RES"
    for f in $all; do link 20 rm "$DIR/$f" > /dev/null 2>&1; done
}
result_nn() {
    local seq; seq=$(seq_now) || return 1
    [ "$seq" != 0 ] && [ "$seq" != "$seq0" ] && timeout 60 "$NN" result "$RES" "$seq"
}
say() { echo "$(date +%T) $*"; }

[ -n "$(place)" ] || { echo "no calculator on USB" >&2; exit 2; }
want=$(cat build/tns/_NDSpire_autotest.build)
by=nn
[ "${CALC_NN:-1}" != 0 ] && said=$(nn cmd build 2> /dev/null) || { by=files; said=$(cmd_file build); said=${said%.tns}; }
case $said in *_build_"$want") ;; *) echo "the server is not up as the build here, $want (${said:-no answer})" >&2; exit 2 ;; esac
seq0=0
if [ $by = nn ]; then seq0=$(seq_now) || { echo "the server does not say its state" >&2; exit 2; }
else say "the data channel does not answer: by files"; result_files && say "an older result dropped"; fi
words="sram3probe 1 timeout=$TIMEOUT"
[ "${1:-}" != cable ] || words="$words cable=1"
printf 'job_id=sram3x%s\n%s\njob_end\n' "$(date +%s)" "$words" > "$OUT/sram3_job.txt"
head -c 65536 /dev/urandom > "$OUT/$TMP_NAME"
at=$(place)
if [ $by = nn ]; then nn job "$OUT/sram3_job.txt" > /dev/null; else give "$OUT/sram3_job.txt" "${P}_job.txt.tns"; fi || { echo "the job did not go" >&2; exit 2; }
say "job sent: $words"
came=$(date +%s); end=$(( came + TIMEOUT + 120 ))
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
        if result_$by; then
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
