#!/usr/bin/env bash
# Runs headless jobs on a real calculator over USB, through the autotest server (src/fe/tns_autotest.c).
#
#   tools/calc_run.sh JOB [GOLDEN]     one job; with GOLDEN, the result (less its "mhz", "job_id" and "note" lines)
#                                      must equal it
#   tools/calc_run.sh --ping           exit 0 if the server answers
#   tools/calc_run.sh --quit           ask the server to quit
#
# JOB: a text file with the headless runner's arguments (ROM FRAMES key=value ..., as with
#      build/pc/nds4nspire-headless; relative paths are taken in the calculator folder), and optionally timeout=SECONDS
#      (the watchdog's time, 1 or more; default 600). The ROM must already be in the calculator folder (as
#      GAME.nds.tns) and JOB names it so, with .tns (docs/CALC-AUTOTEST.md). timeout= goes in JOB itself, not in an args= file on the calculator (the server refuses it
#      there: the script waits by the same number). The script sends the job with a first line job_id=NAME, which
#      the server says again in the result (a result that is not this job's is dropped), and a last line "job_end",
#      which tells the server it has all of it; with them the job must stay under 2047 bytes.
#
# If the server is not running, the script sends build/tns/_NDSpire_autotest.tns (make tns-autotest) and asks you to
# start it once on the calculator; after that jobs need no one. While a job runs the calculator does not answer USB;
# the script waits. A job that hangs restarts the calculator (the watchdog): the script then says to start the server
# again, and the server's first result names the job that hung.
# The server quits by itself after 5 minutes without a job, ping or command (so it cannot sit on the calculator
# unseen and drain it), and refuses a job (status battery_low) when its battery reading is low.
#
# While the server runs the OS lists folders and takes files but never finishes sending one (a download hangs, and
# every upload after it, until the server quits): so nothing here downloads. The server gives the result as the names
# of empty files (ndspire_autotest_oSEQ_NNN_HEX.tns ... _end_COUNT), read from a listing and deleted. Of a result
# over 1536 bytes only the first and last lines come this way (a "note truncated" line between them): enough to pass
# or fail the job, not to compare with GOLDEN (that fails, saying so; keep such a job's output short). The runner's
# standard error stays on the calculator (ndspire_autotest_err.txt.tns: fetch it after --quit). One nspire-link at a
# time: a second one running finds no device.
#
# With build/pc/calc_nn (make calc-nn; CALC_NN_BIN names another) none of that applies: the job goes to the server, and
# its result comes back whole, over the server's own service in the calculator's link (the data channel,
# docs/CALC-CHANNEL.md). Only a result over 64 KB is cut, in the same way. Whenever the service does not answer, the
# script goes on with the job file and the file names. CALC_NN=0: not tried.
#
# Exit: 0 passed, 1 failed (status line, exit not 0, or differs from GOLDEN), 2 usage or USB, 3 timeout or restart.
# Environment: NSPIRE_LINK (default ~/nspire/build/tools/nspire-link), CALC_DIR (default /nds), START_WAIT seconds to
# wait for the server to be started (default 600), SLACK seconds past the job's timeout before giving up (default 120).
set -u
LINK=${NSPIRE_LINK:-$HOME/nspire/build/tools/nspire-link}
DIR=${CALC_DIR:-/nds}
START_WAIT=${START_WAIT:-600}
SLACK=${SLACK:-120}
PROG=build/tns/_NDSpire_autotest.tns
OUT=build/calc_run
P=ndspire_autotest

[ -x "$LINK" ] || { echo "nspire-link not found: $LINK (set NSPIRE_LINK)" >&2; exit 2; }
command -v lsusb > /dev/null || { echo "lsusb not found (usbutils): the script tells by it when the calculator is on the bus" >&2; exit 2; }
mkdir -p "$OUT"
LINK_T=${LINK_T:-40}   # seconds one nspire-link call may take
link() { timeout "$LINK_T" "$LINK" "$@" >/dev/null 2>&1; }
listing() { timeout "$LINK_T" "$LINK" ls "$DIR" 2>/dev/null; }
connected() { link info; }
on_bus() { lsusb -d "${CALC_USB_ID:-0451:e022}" >/dev/null 2>&1; }
# 0 only when a listing was read and the file is not in it (a listing that fails or times out says nothing)
gone() { local l; l=$(listing) || return 1; ! grep -q "^$1  " <<< "$l"; }
# A file for the server: it may take (and delete) the file before nspire-link has checked its size there, which
# nspire-link reports as a failure ("size on the calculator doesn't match"): that is a delivery.
give() {
    local out
    out=$(timeout "$LINK_T" "$LINK" put -f "$1" "$2" 2>&1) && return 0
    case $out in *"size on the calculator doesn't match"*) return 0 ;; esac
    return 1
}
# After a job's put failed: 0 if the job arrived all the same. The server takes the calculator off the bus as soon
# as it has the job, which can be before nspire-link's check after the upload: that check then fails with a device
# error or runs out of time. Arrived: the calculator is off the bus, or a listing shows the job file (the server will
# take it), the server's marker of a running job, or a result. (Off the bus counts only because the calculator was
# seen on it just before the put: a cable that is out is "could not send".)
job_arrived() {
    local l
    for _ in 1 2 3; do
        on_bus || return 0
        if l=$(listing); then
            grep -q -e "^${P}_job\.txt\.tns  " -e "^${P}_running\.tns  " -e "^${P}_o[0-9]*_end_" <<< "$l" && return 0
        fi
        sleep 1
    done
    return 1
}
# 0 if the result in $1 is this job's: the server says the job's job_id again, or, in a result it made before it
# read the arguments (a status), the job's text
mine() { grep -qx "job_id $ID" "$1" || grep -q "^job .*job_id=$ID\( \|\$\)" "$1"; }
# The result from the file names, into $1: 0 when a whole one is there (its pieces then deleted), 1 not yet.
take_result() {
    local names end seq count n i f hex=""
    names=$(listing | awk '{print $1}' | grep "^${P}_o[0-9]") || return 1
    end=$(printf '%s\n' "$names" | grep "^${P}_o[0-9]*_end_[0-9]*\.tns$" | sort -t o -k 3 -n | tail -1)
    [ -n "$end" ] || return 1
    seq=${end#"${P}_o"}; seq=${seq%%_*}
    count=${end##*_end_}; count=${count%.tns}
    for (( i = 0; i < count; i++ )); do
        f=$(printf '%s\n' "$names" | grep "^${P}_o${seq}_$(printf '%03d' "$i")_[0-9a-f]*\.tns$" | head -1)
        [ -n "$f" ] || return 1
        n=${f##*_}; hex+=${n%.tns}
    done
    printf '%s' "$hex" | xxd -r -p > "$1"
    for f in $names; do link rm "$DIR/$f"; done
    return 0
}
# The data channel. nn: one call of the PC tool, its time capped (it is never run at the same time as
# nspire-link: one connection to the calculator at a time).
NN=${CALC_NN_BIN:-build/pc/calc_nn}
NN_T=${NN_T:-20}        # seconds one short call may take (ping, status, job)
NN_RT=${NN_RT:-180}     # seconds a result's read may take (64 KB in 240-byte answers is some 270 of them)
NN_FAILS=${NN_FAILS:-2} # calls in a row the service may leave unanswered before the file names are read instead
use_nn=0
nn() { timeout "$NN_T" "$NN" "$@"; }
# The seq of the result the server holds (0 none), from "calc_nn status". Fails with calc_nn's exit: 2 when there is
# no calculator to connect to (just back on the bus: not the service's fault), else the service did not answer.
nn_seq() {
    local st rc
    st=$(nn status 2>/dev/null); rc=$?
    [ "$rc" = 0 ] || return "$rc"
    st=${st#* seq }; st=${st%% *}
    case $st in ''|*[!0-9]*) return 1 ;; esac
    printf '%s\n' "$st"
}
# 0 when the service is up. The server starts it with itself, so it is just tried; when it does not answer the server is
# asked why (the command "nn", which tries again; its answer is a file's name, N_nn_start_rc1_on1 when the OS started it).
nn_up() {
    local l say="" err
    err=$(CALC_NN_WAIT=${CALC_NN_WAIT:-5} nn ping 2>&1 > /dev/null) && return 0
    case $err in *"speaks version"*) echo "note: $err (build both again, --quit, run again): the file names are used" >&2; return 1 ;; esac
    # (an answer left by an earlier run of the server would be taken for this one's: gone first)
    l=$(listing) || return 1
    for say in $(awk '{print $1}' <<< "$l" | grep "^${P}_say_"); do link rm "$DIR/$say"; done
    say=""
    printf 'nn\n' > "$OUT/cmd.txt"
    give "$OUT/cmd.txt" "$DIR/$P""_cmd.txt.tns" || { echo "note: could not send the command nn: the file names are used" >&2; return 1; }
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        sleep 1
        l=$(listing) || continue
        say=$(awk '{print $1}' <<< "$l" | grep "^${P}_say_[0-9]*_nn_" | head -1)
        [ -n "$say" ] && break
    done
    case $say in
        *_nn_start_rc*_on1.tns) ;;
        '') echo "note: the server did not answer the command nn (an older build?): the file names are used" >&2; return 1 ;;
        *) echo "note: the server could not start the service ($say): the file names are used" >&2; return 1 ;;
    esac
    nn ping > /dev/null 2>&1 || { echo "note: the service is started but does not answer a ping: the file names are used" >&2; return 1; }
    return 0
}

drop_results() { local f; for f in $(listing | awk '{print $1}' | grep "^${P}_o[0-9]"); do link rm "$DIR/$f"; done; }

# The server deletes a ping file within about a second while it waits for jobs.
ping_server() {
    : > "$OUT/ping"
    give "$OUT/ping" "$DIR/$P""_ping.tns" || return 1
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        sleep 1
        gone "$P""_ping.tns" && return 0
    done
    link rm "$DIR/$P""_ping.tns"
    return 1
}

case "${1:-}" in
    --ping) ping_server && { echo "server up"; exit 0; }; echo "no server"; exit 1 ;;
    --quit) : > "$OUT/quit"; give "$OUT/quit" "$DIR/$P""_quit.tns" && echo "quit sent"; exit 0 ;;
esac
[ $# -ge 1 ] && [ -f "$1" ] || { echo "usage: $0 JOB [GOLDEN] | --ping | --quit" >&2; exit 2; }
JOB=$1 GOLDEN=${2:-}
connected || { echo "no calculator on USB" >&2; exit 2; }

if ! ping_server; then
    if [ "${NO_SEND:-0}" != 1 ]; then
        [ -f "$PROG" ] || { echo "$PROG missing: make tns-autotest" >&2; exit 2; }
        link put -f "$PROG" "$DIR/_NDSpire_autotest.tns" || { echo "could not send the program ($DIR exists?)" >&2; exit 2; }
    fi
    echo "Start _NDSpire_autotest on the calculator (in $DIR), once; it then waits for jobs (Esc quits it)."
    start=$(date +%s)
    until ping_server; do
        [ $(( $(date +%s) - start )) -ge "$START_WAIT" ] && { echo "the server did not start in ${START_WAIT}s" >&2; exit 3; }
    done
    echo "server up"
    # a result left by the start (a job that hung before a restart) is shown, not taken for this job's
    if take_result "$OUT/previous.txt" && grep -q '^status previous_run_did_not_end' "$OUT/previous.txt"; then
        echo "note: the last job before the restart did not end:"; cat "$OUT/previous.txt"
    fi
fi

# (comment lines as the server takes them: a # after any white space)
timeout_s=$(grep -v '^[[:space:]]*#' "$JOB" | tr -s ' \t\r' '\n\n\n' | sed -n 's/^timeout=//p' | tail -1)
timeout_s=${timeout_s:-600}
case $timeout_s in
    ''|*[!0-9]*) echo "bad timeout=$timeout_s in $JOB (whole seconds, 1 or more)" >&2; exit 2 ;;
esac
[ "$((10#$timeout_s))" -ge 1 ] || { echo "bad timeout=$timeout_s in $JOB (whole seconds, 1 or more)" >&2; exit 2; }
timeout_s=$((10#$timeout_s))
drop_results
seq0=0
if [ "${CALC_NN:-1}" != 0 ]; then
    if [ -x "$NN" ]; then
        if nn_up && seq0=$(nn_seq); then use_nn=1; echo "data channel up (the result held is $seq0)"; fi
    elif [ "${CALC_NN:-}" = 1 ] || [ -n "${CALC_NN_BIN:-}" ]; then
        echo "note: $NN is missing (make calc-nn LIBNSPIRE=DIR): the file names are used" >&2
    fi
fi
# the job as sent: its name for this run first (in a half-arrived file too), and the last line the server waits for
# before it takes the file (so never half of it)
ID=$(date +%s)x$$
{ printf 'job_id=%s\n' "$ID"; cat "$JOB"; printf '\njob_end\n'; } > "$OUT/job.txt"
[ "$(wc -c < "$OUT/job.txt")" -le 2046 ] || { echo "$JOB is too long (2046 bytes at most with the script's two lines)" >&2; exit 2; }
on_bus || { echo "could not send the job: the calculator is not on USB" >&2; exit 2; }
sent=0
if [ "$use_nn" = 1 ]; then
    # (a job the service did not say it took goes as a file. It may have taken it all the same, the answer lost:
    # the server runs a job_id once, and drops the same one coming again.)
    if nn job "$OUT/job.txt" 2> "$OUT/nn_job.txt"; then sent=1; else echo "note: the job did not go over the data channel ($(tail -1 "$OUT/nn_job.txt")): sent as a file" >&2; fi
fi
[ "$sent" = 1 ] || give "$OUT/job.txt" "$DIR/$P""_job.txt.tns" || job_arrived || { echo "could not send the job (if the server is up, the calculator's link has stopped answering: the known fault, see docs/CALC-AUTOTEST.md; Esc on the calculator, then start the server again)" >&2; exit 2; }
echo "job sent ($(tr -s '\n' ' ' < "$JOB"))"
# (the server is about to leave the bus for the job: a look at the service just then goes unanswered, and costs one
# of the link's sessions. A job it refuses never leaves the bus: 5 s, then the first look.)
if [ "$use_nn" = 1 ]; then for _ in 1 2 3 4 5; do on_bus || break; sleep 1; done; fi

RES=$OUT/result.txt
rm -f -- "$RES"
start=$(date +%s)
nn_fails=0 nn_absent=0
nn_reading=0            # seconds spent in reads of a result over the data channel: not counted against the wait
while :; do
    # The server takes the calculator off the USB bus for the job and puts it back when the result is there: while
    # it is gone nothing is sent (a transfer would hang; a port reset then loses the calculator until the cable is
    # pulled: never reset it from here). Asked once a round: it may come back between two askings, and the file names
    # would then be read, cut, with the data channel up.
    if ! on_bus; then
        nn_fails=0 nn_absent=0   # (gone for the job: what went unanswered before it says nothing of after it)
        sleep 1
    elif [ "$use_nn" = 1 ]; then
        # the result over the data channel: a new seq is a new result, read whole by that seq
        # A look is a status and, when it names a new result, that result's read. A look the service leaves
        # unanswered counts; after NN_FAILS in a row the file names are read. A look that finds no calculator to
        # connect to (just back on the bus) counts apart, and 10 of those in a row do the same.
        seq=$(nn_seq); nn_rc=$?
        if [ "$nn_rc" = 0 ] && [ "$seq" != 0 ] && [ "$seq" != "$seq0" ]; then
            t0=$(date +%s)
            timeout "$NN_RT" "$NN" result "$RES" "$seq" 2> "$OUT/nn_result.txt"; nn_rc=$?
            nn_reading=$(( nn_reading + $(date +%s) - t0 ))
            if [ "$nn_rc" = 0 ]; then
                if mine "$RES"; then echo "(the result came over the data channel: $(wc -c < "$RES") bytes)"; break; fi
                echo "note: a result that is not this job's dropped ($(sed -n 2p "$RES"))"
                seq0=$seq
            elif [ "$nn_rc" != 3 ]; then   # (3: the result changed meanwhile: asked again at the next look)
                echo "note: the result's read over the data channel failed ($(tail -1 "$OUT/nn_result.txt"))" >&2
            fi
            rm -f -- "$RES"
        fi
        case $nn_rc in
            0|3) nn_fails=0; nn_absent=0 ;;
            2) nn_absent=$(( nn_absent + 1 )) ;;
            *) nn_fails=$(( nn_fails + 1 )) ;;
        esac
        if [ "$nn_fails" -ge "$NN_FAILS" ] || [ "$nn_absent" -ge 10 ]; then
            use_nn=0
            echo "note: the data channel stopped answering: the file names are read" >&2
            continue   # (at once, whatever the time: the wait is not ended before a look at them)
        fi
        sleep 3
    else
        if take_result "$RES"; then
            if mine "$RES"; then break; fi
            echo "note: a result that is not this job's dropped ($(sed -n 2p "$RES"))"
            rm -f -- "$RES"
        fi
        sleep 3
    fi
    if [ $(( $(date +%s) - start - nn_reading )) -ge $(( timeout_s + SLACK )) ]; then
        # never given up on without a look at the file names: the result may be there
        if [ "$use_nn" = 1 ] && on_bus; then
            use_nn=0
            echo "note: no result over the data channel in time: the file names are read" >&2
            continue
        fi
        if on_bus && connected && ! ping_server; then
            echo "the calculator answers but the server is gone: the job hung and the watchdog restarted it" >&2
            echo "(start _NDSpire_autotest again; it will report the job)" >&2
        else
            echo "no result after $(( timeout_s + SLACK ))s; the calculator does not answer (hung without a restart?)" >&2
        fi
        exit 3
    fi
done
echo "result after $(( $(date +%s) - start ))s:"
cat "$RES"
# (the way to all of it, said when it matters)
if [ ! -x "$NN" ] && grep -q '^note truncated ' "$RES"; then
    echo "note: results over 1536 bytes come whole with $NN: make calc-nn LIBNSPIRE=DIR (docs/CALC-AUTOTEST.md)" >&2
fi
grep -q '^status ' "$RES" && { echo "FAIL: $(grep '^status ' "$RES")"; exit 1; }
grep -q '^exit 0$' "$RES" || { echo "FAIL: the runner did not exit 0"; exit 1; }
if [ -n "$GOLDEN" ] && grep -q '^note truncated ' "$RES"; then
    echo "FAIL: the result is too long to come whole ($(grep '^note truncated ' "$RES")): it cannot be compared with $GOLDEN"
    exit 1
elif [ -n "$GOLDEN" ]; then
    if diff <(grep -v -e '^mhz ' -e '^note ' -e '^job_id ' "$RES") <(grep -v -e '^mhz ' -e '^note ' -e '^job_id ' "$GOLDEN") > "$OUT/diff.txt"; then
        echo "PASS (matches $GOLDEN)"
    else
        echo "FAIL: differs from $GOLDEN"; cat "$OUT/diff.txt"; exit 1
    fi
else
    grep -q '^note truncated ' "$RES" && echo "(the result above is not whole: $(grep '^note truncated ' "$RES"))"
    echo "PASS (no golden given)"
fi
