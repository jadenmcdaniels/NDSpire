#!/usr/bin/env bash
# Runs headless jobs on a real calculator over USB, through the autotest server (src/fe/tns_autotest.c).
#
#   tools/calc_run.sh JOB [GOLDEN]     one job; with GOLDEN, the result (less its "mhz", "job_id" and "note" lines)
#                                      must equal it
#   tools/calc_run.sh --ping           exit 0 if the server answers
#   tools/calc_run.sh --quit           ask the server to quit
#   tools/calc_run.sh --update         put the program built here on the calculator and have the server start again as it
#                                      (it was started by _NDSpire_loop.tns), or say that a person has to
#   tools/calc_run.sh --cmd TEXT...    a command for the server (docs/CALC-AUTOTEST.md), its answer printed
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
# The server quits by itself after 5 minutes without a job, ping or command if the battery is low or falling (so it cannot sit on the calculator
# unseen and drain it), and refuses a job (status battery_low) when its battery reading is low:
# the script then waits with the cable in and sends the job again (BATT_WAIT).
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
# docs/CALC-CHANNEL.md), and so do pings, commands and the quit: no file is sent but the program. Only a result over
# 64 KB is cut, in the same way. When the service stops answering during a job, the script goes on with the file names.
# CALC_NN=0: everything by files (a server whose OS has no data channel).
#
# A result also fails when it is not from the program built here (its "note build" line; ANY_BUILD=1: not asked), or is
# cut ("note truncated"; ALLOW_CUT=1: the exit code alone will do). A server that runs another build is told before
# the job is sent. clock=396 in JOB: the calculator asks for the cable to be pulled, and put back for the result;
# clock=set396: the server switches to 396 MHz itself, the cable stays in.
#
# Exit: 0 passed, 1 failed (status line, exit not 0, or differs from GOLDEN), 2 usage or USB, 3 timeout or restart.
# Environment: NSPIRE_LINK (default ~/nspire/build/tools/nspire-link), CALC_DIR (default /nds), START_WAIT seconds to
# wait for the server to be started (default 600), PING_EVERY seconds between the pings meanwhile over the data channel
# (default 30, 0 none), FILE_PING_EVERY the same by a file, without the data channel (default 120), SLACK seconds past the job's timeout before giving up (default 120),
# MEM_AGAIN=0: a job that finds too little memory is not sent once more to a server just started,
# BATT_WAIT seconds to go on sending a job that the server refuses for its battery (default 14400, 0: it fails at once),
# BATT_EVERY seconds between two sendings (default 240: under the 300 after which the server quits, left alone).
set -u
LINK=${NSPIRE_LINK:-$HOME/nspire/build/tools/nspire-link}
DIR=${CALC_DIR:-/nds}
START_WAIT=${START_WAIT:-600}
PING_EVERY=${PING_EVERY:-30}
FILE_PING_EVERY=${FILE_PING_EVERY:-120}
SLACK=${SLACK:-120}
BATT_WAIT=${BATT_WAIT:-14400}
BATT_EVERY=${BATT_EVERY:-240}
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
# 0 when the server answers over the data channel. Nothing of it is a file on the calculator. NN_SAID: why not.
NN_SAID=""
nn_up() { NN_SAID=$(CALC_NN_WAIT=${CALC_NN_WAIT:-5} nn ping 2>&1 > /dev/null); }

drop_results() { local f; for f in $(listing | awk '{print $1}' | grep "^${P}_o[0-9]"); do link rm "$DIR/$f"; done; }

# The same by a file, for a server without the data channel: it deletes a ping file within a few seconds while it waits
# for jobs. (With no program running the calculator shows a message box for the file: only when there is no other way.)
ping_file() {
    : > "$OUT/ping"
    give "$OUT/ping" "$DIR/$P""_ping.tns" || return 1
    for _ in 1 2 3 4 5 6 7 8 9 10; do
        sleep 1
        gone "$P""_ping.tns" && return 0
    done
    link rm "$DIR/$P""_ping.tns"
    return 1
}

# With the data channel nothing is asked by files, and with CALC_NN=0 (or no calc_nn) everything is.
by_nn=0
if [ "${CALC_NN:-1}" != 0 ]; then
    if [ -x "$NN" ]; then by_nn=1
    elif [ "${CALC_NN:-}" = 1 ] || [ -n "${CALC_NN_BIN:-}" ]; then
        echo "note: $NN is missing (make calc-nn LIBNSPIRE=DIR): files are used" >&2
    fi
fi
# An older server (another protocol) is there all the same: files, for this run.
server_up() {
    if [ "$by_nn" = 1 ]; then
        nn_up && return 0
        case $NN_SAID in *"speaks version"*) echo "note: $NN_SAID (build both again, --quit, run again): files are used" >&2; by_nn=0; return 0 ;; esac
        return 1
    fi
    ping_file
}
# The calculator came back to the bus and the data channel does not answer: the server may be up without it (an OS it
# does not know, or a service an earlier server left behind). Asked once by a file; if the server takes it, and the
# channel is still silent, the run goes on with files.
up_by_file() {
    [ "$by_nn" = 1 ] || return 1
    ping_file || return 1
    nn_up && return 0   # (only slow)
    by_nn=0
    echo "note: the server is up but its data channel does not answer ($(printf '%s' "$NN_SAID" | tail -1)): files are used" >&2
}
# The calculator's place on the bus: a new number each time it comes back; nothing while it is away. The server goes
# off the bus for 2 s when it starts, so waiting for it is waiting for a new number: until then the calculator is only
# asked over the data channel, which makes no file, and seldom (asked again and again it could not even install Ndless).
# That ping finds a server that was up all along (its first answer late), or whose pings after the start went unanswered.
bus_place() { lsusb -d "${CALC_USB_ID:-0451:e022}" 2>/dev/null | sed -n '1s/: ID.*//p'; }

# What commands and keys set in the server ("i300 l15 b-1 n0 d1": idle, lowbat, bright, names, drain), and the same set
# again in one just started: only what differs. (bright -1: the OS's own, which every start has.)
settings() { local s; s=$(nn cmd settings 2> /dev/null) || return 1; case $s in *_settings_i*) s=${s#*_settings_}; echo "${s//_/ }" ;; *) return 1 ;; esac; }
set_again() {
    local now w c
    now=$(settings) || now=""
    for w in $1; do
        case " $now " in *" $w "*) continue ;; esac
        case $w in
            i*) c="idle ${w#i}" ;;
            l*) c="lowbat ${w#l}" ;;
            b-1|n0|d1) continue ;;
            b*) c="bright ${w#b}" ;;
            n1) c=names ;;
            d0) c="drain 0" ;;
            *) continue ;;
        esac
        nn cmd "$c" > /dev/null 2>&1 && echo "set again in the new server: $c" || echo "note: could not set again in the new server: $c" >&2
    done
}

case "${1:-}" in
    --ping) server_up && { echo "server up"; exit 0; }; echo "no server"; exit 1 ;;
    --quit)
        if [ "$by_nn" = 1 ]; then nn quit && { echo "quit sent"; exit 0; }; echo "no server took it (CALC_NN=0: by a file)" >&2; exit 1; fi
        : > "$OUT/quit"; give "$OUT/quit" "$DIR/$P""_quit.tns" && echo "quit sent"; exit 0 ;;
    --cmd) [ "$by_nn" = 1 ] || { echo "--cmd needs $NN" >&2; exit 2; }; shift; nn cmd "$*"; exit ;;
    --update)
        [ "$by_nn" = 1 ] && server_up || { echo "no server answers over the data channel: start _NDSpire_loop on the calculator" >&2; exit 1; }
        for try in 1 2 3; do LINK_T=90 link put -f "$PROG" "$DIR/_NDSpire_autotest.tns" && break; try=; sleep 3; done
        [ -n "$try" ] || { echo "could not send the program" >&2; exit 2; }
        place=$(bus_place) said=$(nn cmd restart)
        # (no answer: it may have been lost as the server left the bus. Whether the new build comes up tells)
        case $said in *_restart_now|"") ;; *) echo "the server cannot start itself again (${said:-no answer}): the program is sent; start _NDSpire_loop" >&2; exit 1 ;; esac
        for _ in $(seq 30); do
            sleep 1
            now=$(bus_place); [ -n "$now" ] && [ "$now" != "$place" ] || continue
            sleep 2; said=$(nn cmd build 2>/dev/null) || continue
            case $said in *_build_"$(cat "${PROG%.tns}.build")") echo "server up again: ${said#*_}"; exit 0 ;; esac
        done
        echo "the server did not come back as the new build (${said:-no answer})" >&2; exit 3 ;;
esac
[ $# -ge 1 ] && [ -f "$1" ] || { echo "usage: $0 JOB [GOLDEN] | --ping | --quit | --update | --cmd TEXT..." >&2; exit 2; }
JOB=$1 GOLDEN=${2:-}
on_bus || { echo "no calculator on USB" >&2; exit 2; }

started=0
place=$(bus_place)   # (before the first ping: a server that starts during it, or during the upload, is seen below)
if ! server_up; then
    if [ "${NO_SEND:-0}" != 1 ]; then
        [ -f "$PROG" ] || { echo "$PROG missing: make tns-autotest" >&2; exit 2; }
        link put -f "$PROG" "$DIR/_NDSpire_autotest.tns" || { echo "could not send the program ($DIR exists?)" >&2; exit 2; }
    fi
    echo "Start _NDSpire_autotest on the calculator (in $DIR), once; it then waits for jobs (Esc quits it)."
    [ "$by_nn" = 0 ] || echo "(no file is sent to the calculator until it starts)"
    start=$(date +%s) asked=$(date +%s)
    while :; do
        now=$(bus_place)
        if [ -n "$now" ] && [ "$now" != "$place" ]; then
            place=$now
            sleep "${SETTLE:-2}"   # (just back: the calculator's link needs a moment)
            server_up && break
            sleep 2
            [ "$(bus_place)" = "$place" ] && { server_up || up_by_file; } && break
            asked=$(date +%s)
        elif [ -n "$now" ] && [ "$by_nn" = 1 ] && [ "$PING_EVERY" != 0 ] && [ $(( $(date +%s) - asked )) -ge "$PING_EVERY" ]; then
            server_up && break
            asked=$(date +%s)
        elif [ -n "$now" ] && [ "$by_nn" = 0 ] && [ "$FILE_PING_EVERY" != 0 ] && [ $(( $(date +%s) - asked )) -ge "$FILE_PING_EVERY" ]; then
            # (seldom: with no server the calculator shows a box for the file. For a server that never left the bus)
            server_up && break
            asked=$(date +%s)
        fi
        [ $(( $(date +%s) - start )) -ge "$START_WAIT" ] && { echo "the server did not start in ${START_WAIT}s (one that is up and has no data channel: CALC_NN=0)" >&2; exit 3; }
        sleep 1
    done
    started=1
    echo "server up"
fi

# The server that is up must be the program built here, or its times and hashes are another commit's
WANT=$(cat "${PROG%.tns}.build" 2>/dev/null)
[ "${ANY_BUILD:-0}" != 1 ] || WANT=""
if [ -n "$WANT" ] && [ "$by_nn" = 1 ]; then
    said=$(nn cmd build 2>/dev/null)
    case $said in
        *_build_"$WANT") ;;
        '') echo "note: the server did not say its build: the result's own line is checked" >&2 ;;
        *) echo "the server on the calculator is another build (${said#*_}), not $WANT: $0 --quit, then run this again (ANY_BUILD=1: take it)" >&2; exit 2 ;;
    esac
fi

# (comment lines as the server takes them: a # after any white space)
timeout_s=$(grep -v '^[[:space:]]*#' "$JOB" | tr -s ' \t\r' '\n\n\n' | sed -n 's/^timeout=//p' | tail -1)
timeout_s=${timeout_s:-600}
case $timeout_s in
    ''|*[!0-9]*) echo "bad timeout=$timeout_s in $JOB (whole seconds, 1 or more)" >&2; exit 2 ;;
esac
[ "$((10#$timeout_s))" -ge 1 ] || { echo "bad timeout=$timeout_s in $JOB (whole seconds, 1 or more)" >&2; exit 2; }
timeout_s=$((10#$timeout_s))
# (clock=: the wait for the cable to be pulled, 300 s at most, and for it to be put back)
if grep -v '^[[:space:]]*#' "$JOB" | grep -qE '(^|[[:space:]])clock=[0-9]'; then
    SLACK=$(( SLACK + 1200 ))
    echo "This job needs a clock of its own: do what the calculator's screen says about the cable, and plug it back in when it is done."
fi
seq0=0
if [ "$by_nn" = 1 ]; then
    for _ in 1 2 3; do   # (one lost answer does not send a long result to the file names, which cut it)
        if seq0=$(nn_seq); then use_nn=1; break; fi
        seq0=0
        sleep 1
    done
    if [ "$use_nn" = 1 ]; then echo "data channel up (the result held is $seq0)"
    else echo "note: the data channel answered a ping but not a status: files are used (a result over 1536 bytes is cut)" >&2; fi
fi
# a result left by the start (a job that hung before a restart) is shown, not taken for this job's
if [ "$started" = 1 ]; then
    rm -f -- "$OUT/previous.txt"
    if [ "$use_nn" = 1 ]; then [ "$seq0" = 0 ] || nn result "$OUT/previous.txt" "$seq0" 2> /dev/null; else take_result "$OUT/previous.txt"; fi
    if grep -qs '^status previous_run_did_not_end' "$OUT/previous.txt"; then
        echo "note: the last job before the restart did not end:"; cat "$OUT/previous.txt"
    fi
fi
drop_results
# From the data channel to the file names, in the middle of a job: the server makes none of a job that came over the
# channel, so it is asked to: again at each look until the request is delivered (names_owed). The wait does not end
# before names_until, NAMES_T seconds after the last request: the server looks at its files every 4 s, then makes them.
NAMES_T=${NAMES_T:-20}
names_owed=0 names_until=0
ask_names() {
    printf 'names\n' > "$OUT/cmd.txt"
    give "$OUT/cmd.txt" "$DIR/$P""_cmd.txt.tns" || return 1
    names_owed=0
    names_until=$(( $(date +%s) + NAMES_T ))
}
to_names() {
    use_nn=0 names_owed=1
    ask_names && return
    echo "note: could not ask for the file names yet: asked again" >&2
    names_until=$(( $(date +%s) + NAMES_T ))
}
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
            to_names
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
        [ "$names_owed" = 0 ] || ask_names
        sleep 3
    fi
    if [ $(( $(date +%s) - start - nn_reading )) -ge $(( timeout_s + SLACK )) ] && [ "$(date +%s)" -ge "$names_until" ]; then
        # never given up on without a look at the file names: the result may be there
        if [ "$use_nn" = 1 ] && on_bus; then
            to_names
            echo "note: no result over the data channel in time: the file names are read" >&2
            continue
        fi
        # (asked by a file: the data channel may be what died)
        if on_bus && connected; then
            if ping_file; then
                echo "no result after $(( timeout_s + SLACK ))s, but the server is up: no result of this job reached the PC (--quit, then look at ndspire_autotest_result.txt.tns)" >&2
            else
                echo "the calculator answers but the server is gone: the job hung and the watchdog restarted it" >&2
                echo "(start _NDSpire_autotest again; it will report the job)" >&2
            fi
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
built=$(sed -n 's/^note build //p' "$RES" | head -1)
if [ -n "$WANT" ] && grep -q '^mhz ' "$RES" && [ "$built" != "$WANT" ]; then
    echo "FAIL: the result is from build ${built:-unknown}, not $WANT"; exit 1
fi
# Refused for the battery: the job did not run. The cable stays in and it is sent again, by this script from its start.
if grep -q '^status battery_low' "$RES" && [ "$BATT_WAIT" -gt 0 ]; then
    now=$(date +%s)
    export BATT_UNTIL=${BATT_UNTIL:-$(( now + BATT_WAIT ))}
    if [ $(( now + BATT_EVERY )) -le "$BATT_UNTIL" ]; then
        echo "the battery is low: the job waits for it to charge, sent again in ${BATT_EVERY}s (for $(( (BATT_UNTIL - now) / 60 )) more minutes at most)"
        sleep "$BATT_EVERY"
        exec bash "$0" "$@"
    fi
    echo "the battery did not recover in ${BATT_WAIT}s: is the calculator charging?" >&2
fi
# The calculator's memory in pieces: no room for a block, or one in a place the on-chip memory cannot take. A server just
# started has it whole, so once more in one (not without _NDSpire_loop, which starts it: then the failure stands).
if [ "${MEM_AGAIN:-1}" = 1 ] && [ "$by_nn" = 1 ] && grep -qE '^status (no_memory|core_open_failed|sram_level[23])' "$RES"; then
    place=$(bus_place)
    kept=$(settings) || { kept=""; echo "note: the server did not say its settings: after a restart idle, lowbat, bright, names and drain are as at any start" >&2; }
    case $(nn cmd restart 2> /dev/null) in *_restart_now)
        echo "$(grep '^status ' "$RES"): the server starts again for its memory, and the job once more"
        for _ in $(seq 30); do
            sleep 1
            now=$(bus_place); [ -n "$now" ] && [ "$now" != "$place" ] || continue
            sleep 2; nn cmd build > /dev/null 2>&1 || continue
            set_again "$kept"
            MEM_AGAIN=0 exec bash "$0" "$@"
        done
        echo "the server did not come back: start _NDSpire_loop" >&2; exit 3 ;;
    esac
fi
grep -q '^status ' "$RES" && { echo "FAIL: $(grep '^status ' "$RES")"; exit 1; }
grep -q '^exit 0$' "$RES" || { echo "FAIL: the runner did not exit 0"; exit 1; }
if [ -n "$GOLDEN" ] && grep -q '^note truncated ' "$RES"; then
    echo "FAIL: the result is too long to come whole ($(grep '^note truncated ' "$RES")): it cannot be compared with $GOLDEN"
    exit 1
elif [ "${ALLOW_CUT:-0}" != 1 ] && grep -q '^note truncated ' "$RES"; then
    echo "FAIL: the result is not whole ($(grep '^note truncated ' "$RES")); ALLOW_CUT=1 takes its exit code alone"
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
