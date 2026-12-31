#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Unit-test runner: make test [SUITE=a,b] / make test-games (--games).
# Discovers tests/suites/*/*.mk through the Makefile, builds host suites with gcc and arm suites with
# arm-none-eabi-gcc, runs arm suites under qemu-arm -cpu arm926 (never the default CPU), prints one line
# per suite "<name> N checks, F failed" and a total, exits 1 on any failure or build error.
cd "$(dirname "$0")/.." || exit 2
# qemu-arm: $QEMU, else the one on PATH, else the toolchain folder's own build
QEMU=${QEMU:-$(command -v qemu-arm || echo "$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm")}
TARGETS_NORM=""
if [ -n "$TARGETS" ]; then
    TARGETS_NORM="${TARGETS//,/ }"
    for t in $TARGETS_NORM; do
        case "$t" in
            host|arm) ;;
            *) echo "Invalid TARGETS entry '$t' (expected host and/or arm)" >&2; exit 2 ;;
        esac
    done
    if [ -z "${TARGETS_NORM// /}" ]; then
        echo "Invalid empty TARGETS='$TARGETS'" >&2; exit 2
    fi
fi
MAKE_ARGS=()
# Only override BUILD on make's command line when explicitly requested; otherwise let Makefile pick
# (e.g. V2D=check -> build/v2dcheck, VIEWCACHE=0 -> build/nocache).
[ -n "$BUILD" ] && MAKE_ARGS+=(BUILD="$BUILD")
[ -n "$SAN" ] && MAKE_ARGS+=(SAN="$SAN")
[ -n "$TARGETS_NORM" ] && MAKE_ARGS+=(TARGETS="$TARGETS_NORM")
BUILD=$(make -s "${MAKE_ARGS[@]}" print-build) || exit 1

run_suite() {
    local s=$1 targets=$2 probes=$3 report=$4 split=$5
    local t rc p arg want c f line
    local checks=0 failed=0 detail=""
    local summary=' ([0-9]+) checks, ([0-9]+) failed$'
    local -a cmd
    local t0
    t0=$(date +%s%N)
    # Each target's exit status goes to REPORT.TARGET.rc. With SUITE_<name>_SPLIT the targets write different files
    # (the ARM run's carry an "arm-" prefix) and run at the same time; otherwise one after the other, as before.
    if [ -n "$TARGETS_NORM" ]; then
        local filtered=""
        for t in $targets; do
            case " $TARGETS_NORM " in *" $t "*) filtered+="$t ";; esac
        done
        targets=$filtered
        probes=$(case " $TARGETS_NORM " in *" arm "*) printf '%s' "$probes";; esac)
    fi
    for t in $targets; do
        if [ "$t" = host ]; then cmd=("$BUILD"/tests/host/"$s"/"$s"); else cmd=(qemu_slot "$QEMU" -cpu arm926 "$BUILD"/tests/arm/"$s"/"$s".elf); fi
        : > "$report.$t.rc"
        if [ -n "$split" ]; then
            { "${cmd[@]}" > "$report.$t.log" 2>&1; echo $? > "$report.$t.rc"; } &
        else
            "${cmd[@]}" > "$report.$t.log" 2>&1; echo $? > "$report.$t.rc"
        fi
    done
    wait
    for t in $targets; do
        rc=$(<"$report.$t.rc"); rc=${rc:-none}
        line=$(grep -E "$summary" "$report.$t.log" | tail -1)
        if [[ ! $line =~ $summary ]]; then
            failed=$((failed+1)); checks=$((checks+1))
            detail+="  [$t] no summary line (exit $rc)"$'\n'"$(head -5 "$report.$t.log")"$'\n'
            continue
        fi
        c=${BASH_REMATCH[1]}; f=${BASH_REMATCH[2]}
        [ "$rc" != 0 ] && [ "$f" = 0 ] && { f=1; detail+="  [$t] exit status $rc with 0 failed"$'\n'; }
        [ "$f" != 0 ] && detail+="  [$t] $line"$'\n'"$(grep FAIL "$report.$t.log" | head -8)"$'\n'
        checks=$((checks+c)); failed=$((failed+f))
    done
    # Extra ARM runs must exit with the specified status. Each is one check.
    for p in $probes; do
        arg=${p%%:*}; want=${p##*:}
        ( ulimit -c 0; qemu_slot "$QEMU" -cpu arm926 "$BUILD"/tests/arm/"$s"/"$s".elf "$arg" >/dev/null 2>&1 ) 2>/dev/null; rc=$?
        checks=$((checks+1))
        if [ "$rc" != "$want" ]; then failed=$((failed+1)); detail+="  probe $arg: exit $rc, wanted $want"$'\n'; fi
    done
    printf '%-14s %d checks, %d failed\n%s' "$s" "$checks" "$failed" "$detail"
    # The suite's wall time (ms) orders the next run's dispatch (longest first); never printed in the summary.
    printf '%s %d\n' "$s" $(( ($(date +%s%N) - t0) / 1000000 )) > "$report.ms"
    printf '%d %d\n' "$checks" "$failed" > "$report.counts"
}

# At most QEMU_SLOTS qemu-arm processes of this checkout at a time (at most 4, the machine may be shared), whatever
# JOBS is: host suites fill the other workers. A slot is a lock file held for the program's lifetime.
QEMU_SLOTS=${QEMU_SLOTS:-4}
if ! [[ $QEMU_SLOTS =~ ^[1-9][0-9]*$ ]] || (( QEMU_SLOTS > 4 )); then echo "QEMU_SLOTS must be 1..4" >&2; exit 2; fi
qemu_slot() {
    local i fd rc
    while :; do
        for ((i = 0; i < QEMU_SLOTS; i++)); do
            exec {fd}>"$slot_dir/qemu.$i.lock" || return 125
            if flock -n "$fd"; then
                "$@"; rc=$?
                exec {fd}>&-
                return $rc
            fi
            exec {fd}>&-
        done
        sleep 0.2
    done
}

MODE=unit
if [ "$1" = "--games" ]; then MODE=games; shift; fi
# GNU make exports an explicit -jN in MAKEFLAGS. A caller can override it with JOBS.
if [ -z "$JOBS" ] && [[ " ${MAKEFLAGS%% -- *} " =~ [[:space:]]-j([1-9][0-9]*)[[:space:]] ]]; then
    JOBS=${BASH_REMATCH[1]}
fi
# Unset: tools/gate_jobs.sh sizes the workers to the idle CPUs and free memory now (2..8 on the shared machine).
# (Under the sanitizers a suite takes one to two GB: three at a time, or tools/capmem.sh's 8 GB run out.)
JOBS=${JOBS:-$(GATE_JOBS_MAX=${GATE_JOBS_MAX:-${SAN:+3}} tools/gate_jobs.sh)}
if ! [[ $JOBS =~ ^[1-9][0-9]*$ ]]; then echo "JOBS must be a positive integer" >&2; exit 2; fi
(( JOBS > 8 )) && JOBS=8
cpus=$(nproc) || exit 1
(( JOBS > cpus )) && JOBS=$cpus
t0=$(date +%s)

# The toolchain: arm-none-eabi-gcc on PATH, else the script NSPIRE_TOOLS names (default ~/nspire/build/env.sh)
if ! command -v arm-none-eabi-gcc >/dev/null; then
    NSPIRE_TOOLS=${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}
    [ -r "$NSPIRE_TOOLS" ] && . "$NSPIRE_TOOLS"
fi
# Separate invocations in the same checkout (including BUILD=build/san vs BUILD=build) share scratch fixtures
# under build/tests/, so always create build/tests and take the checkout-wide lock there.
mkdir -p build/tests || exit 1
exec 8>build/tests/runner.lock || exit 1
flock 8 || exit 1
reports=$BUILD/tests/reports/$MODE
mkdir -p "$reports" || exit 1
slot_dir=$BUILD/tests/reports
mkdir -p "$slot_dir" || exit 1
plan=$(make -s "${MAKE_ARGS[@]}" MODE=$MODE SUITE="$SUITE" suite-run-plan) || exit 1
# Suites whose ROM folders are not set (Makefile SUITE_<name>_ROMS): one line each, not counted
skipped=$(make -s "${MAKE_ARGS[@]}" MODE=$MODE SUITE="$SUITE" suite-skip-list) || exit 1
while IFS='|' read -r s need; do
    [ -n "$s" ] || continue
    why=""
    for n in $need; do
        case $n in
            testroms) why+=" NDSPIRE_TESTROMS (the homebrew test ROMs)";;
            games) why+=" NDSPIRE_GAMES (your own game dumps)";;
            ref) why+=" REF_REPO or NDSPIRE_REF (the NooDS reference tree)";;
            plugin) why+=" PT_QEMU and QEMU_INC (qemu-arm 10.2.1 built with plugins: make plugin)";;
            melonds) why+=" NDSPIRE_MELONDS (the melonDS ARM interpreter oracle)";;
            geom_ref) why+=" NDSPIRE_GEOM_REF (the NooDS geometry oracle)";;
        esac
    done
    printf '%-14s skipped: needs%s\n' "$s" "$why"
done <<< "$skipped"
# The read-only entry point supplies the plan it checked before starting any tests.
if [ "$1" = "--expect-plan" ] && [[ -z $2 || $plan != "$2" ]]; then
    echo "Suite plan changed after preflight (MODE=$MODE)" >&2
    exit 2
fi
if [ -z "$plan" ]; then
    echo "no suites selected (MODE=$MODE SUITE=$SUITE)"; [ "$MODE" = games ] || [ -n "$skipped" ] && exit 0; exit 1
fi
need_arm_cc=""
if [ -z "$TARGETS_NORM" ] || [[ " $TARGETS_NORM " == *" arm "* ]]; then
    need_arm_cc=1
else
    while IFS='|' read -r _s _rest; do
        case $_s in bounds|tns_link) need_arm_cc=1; break;; esac
    done <<< "$plan"
fi
if [ -n "$need_arm_cc" ] && ! command -v arm-none-eabi-gcc >/dev/null; then
    echo "arm-none-eabi-gcc not on PATH (set NSPIRE_TOOLS to a script that puts it there)" >&2
    exit 2
fi
if ! make -s -j"$JOBS" "${MAKE_ARGS[@]}" MODE=$MODE SUITE="$SUITE" test-build >"$BUILD/tests/build.log" 2>&1; then
    echo "BUILD FAILED, see $BUILD/tests/build.log:"; grep -E 'error|Error' "$BUILD/tests/build.log" | head -10; exit 1
fi

names=(); files=()
active=0; printed=0; total_checks=0; total_failed=0
print_results() {
    local checks failed report
    while (( printed < ${#names[@]} )); do
        report=${files[printed]}
        if ! read -r checks failed < "$report.counts"; then
            [ "$1" = final ] || break
            printf '%-14s 1 checks, 1 failed\n  test worker returned no result\n' "${names[printed]}"
            cat "$report.summary"
            checks=1; failed=1
        else
            cat "$report.summary"
        fi
        total_checks=$((total_checks+checks)); total_failed=$((total_failed+failed)); printed=$((printed+1))
    done
}
# Each worker and the processes it launches form one job, so interrupting the
# runner also stops the emulators and releases their fixture locks.
stop_workers() {
    local pid
    trap '' INT TERM HUP
    for pid in $(jobs -pr); do kill -TERM -- "-$pid" 2>/dev/null; done
    wait
    exit "$1"
}
set -m
trap 'stop_workers 130' INT
trap 'stop_workers 143' TERM
trap 'stop_workers 129' HUP
# Report order is the plan's; dispatch order is longest first (the previous run's times in this checkout, else
# tests/suite_ms.txt, else unknown suites first), so the longest suites do not start last behind short ones.
plan_lines=()
while IFS= read -r line; do
    [ -n "$line" ] || continue
    if [ -n "$TARGETS_NORM" ]; then
        IFS='|' read -r _s _targets _rest <<< "$line"
        _keep=""
        for _t in $_targets; do
            case " $TARGETS_NORM " in *" $_t "*) _keep=1; break;; esac
        done
        [ -n "$_keep" ] || continue
    fi
    plan_lines+=("$line")
done <<< "$plan"
if (( ${#plan_lines[@]} == 0 )); then
    echo "no suites selected for TARGETS='$TARGETS' (MODE=$MODE SUITE=$SUITE)" >&2
    exit 1
fi
for i in "${!plan_lines[@]}"; do
    s=${plan_lines[i]%%|*}
    names+=("$s"); files+=("$reports/$i-$s")
    : > "$reports/$i-$s.counts" && : > "$reports/$i-$s.ms" || exit 1
done
order=$(for i in "${!names[@]}"; do printf '%s %s\n' "$i" "${names[i]}"; done |
    awk '/^#/ { next } FILENAME != "/dev/stdin" { ms[$1] = $2; next } { print ($2 in ms ? ms[$2] : 999999999), $1 }' \
        tests/suite_ms.txt $(ls "$reports"/durations.txt 2>/dev/null) /dev/stdin | sort -k1,1nr -k2,2n | cut -d' ' -f2)
for i in $order; do
    IFS='|' read -r s targets probes resource split <<< "${plan_lines[i]}"
    report=${files[i]}
    (
        set +m
        # Host, ARM and probes of one suite share fixtures. Suites with the same
        # resource also share a state file, screenshots or generated helper.
        exec 9>"$reports/${resource:-$s}.lock" && flock 9 || exit 1
        run_suite "$s" "$targets" "$probes" "$report" "$split"
    ) > "$report.summary" 2>&1 &
    active=$((active+1))
    if (( active >= JOBS )); then
        # A killed worker leaves an empty count file, reported after the final wait.
        wait -n 2>/dev/null
        active=$((active-1))
        print_results ready
    fi
done
wait 2>/dev/null
print_results final
# (merged: a filtered run updates only its own suites' times)
touch "$reports/durations.txt"
awk 'NF == 2 { ms[$1] = $2 } END { for (s in ms) print s, ms[s] }' "$reports/durations.txt" "${files[@]/%/.ms}" \
    > "$reports/durations.txt.new" 2>/dev/null && mv -f "$reports/durations.txt.new" "$reports/durations.txt"
el=$(( $(date +%s) - t0 ))
printf 'nds4nspire tests: %d suites, %d checks, %d failed (%dm%02ds)\n' "$printed" "$total_checks" "$total_failed" $((el/60)) $((el%60))
[ "$total_failed" = 0 ]
