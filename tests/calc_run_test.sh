#!/bin/bash
# tools/calc_run.sh against a calculator that is not there: a fake lsusb, nspire-link and calc_nn answer it. What it
# must take and what it must refuse. No calculator, no build needed: tests/calc_run_test.sh
set -u
SCRIPT=$(cd "$(dirname "$0")/.." && pwd)/tools/calc_run.sh
D=$(mktemp -d) || exit 1
trap 'rm -rf "$D"' EXIT
fail=0
# case NAME EXIT TEXT [VAR=VALUE...]: the script's exit and a text in what it says (the variables are the fake's)
run_case() {
    local name=$1 want=$2 text=$3 w; shift 3
    w=$(mktemp -d "$D/XXXX"); mkdir -p "$w/bin" "$w/build/tns"
    printf '#!/bin/sh\necho "Bus 001 Device 00$((5 + $(cat starts 2>/dev/null || echo 0))): ID 0451:e022 fake"\n' > "$w/bin/lsusb"
    printf '#!/bin/sh\nexit 0\n' > "$w/bin/nspire-link"
    cat > "$w/bin/calc_nn" <<'N'
#!/bin/bash
case $1 in
  ping) ;;
  cmd) [ "$2" = restart ] && [ -n "${LOOP:-}" ] && { echo 1 > starts; echo 2_restart_now; }
       [ "$2" = settings ] && [ -n "${SETS:-}" ] && { [ -f starts ] && echo 1_settings_i300_l15_b-1_n0_d1 || echo "9_settings_$SETS"; }
       [ "$2" = build ] && echo "${SAID:-1_build_${SERVER:-abc}}"
       true ;;
  status) n=$(cat jobs 2>/dev/null || echo 0); echo "state waiting seq $((10 + n)) total 9 file 9 jobs $n" ;;
  job) cp "$2" job; n=$(cat jobs 2>/dev/null || echo 0); echo $((n + 1)) > jobs; [ "$n" -ge "${LOWS:-0}" ] || touch low ;;
  result) [ ! -f low ] || { rm low; STATUS=battery_low; }
          [ -z "${PIECES:-}" ] || [ -f starts ] && [ "${PIECES:-}" != always ] || STATUS=$NOMEM
          { echo autotest_begin; sed -n 's/^job_id=/job_id /p' job; echo "mhz ${MHZ:-288}"; [ -n "${NOBUILD:-}" ] || echo "note build ${RESULT:-abc}"
            echo "done frames=300 all=1234"; [ -z "${CUT:-}" ] || echo "note truncated 50000 of 115000 bytes left out"
            [ -z "${STATUS:-}" ] || echo "status $STATUS"; echo "exit ${RC:-0}"; echo autotest_end; } > "$2" ;;
esac
N
    chmod +x "$w"/bin/*
    echo "${BUILT:-abc}" > "$w/build/tns/_NDSpire_autotest.build"
    echo "game.nds.tns 300 ${JOBW:-}" > "$w/job.txt"
    printf 'autotest_begin\ndone frames=300 all=1234\nexit 0\nautotest_end\n' > "$w/golden.txt"
    local out rc
    out=$(cd "$w" && env PATH="$w/bin:$PATH" NSPIRE_LINK="$w/bin/nspire-link" CALC_NN_BIN="$w/bin/calc_nn" "$@" \
          timeout 50 bash "$SCRIPT" job.txt ${GOLD:+golden.txt} 2>&1); rc=$?
    if [ "$rc" = "$want" ] && grep -qF -- "$text" <<< "$out"; then echo "ok   $name"
    else echo "FAIL $name: exit $rc (want $want), said:"; sed 's/^/     /' <<< "$out"; return 1; fi
}
pids=()
bg() { run_case "$@" & pids+=($!); }
bg "a good job" 0 "PASS (no golden given)"
GOLD=1 bg "a golden, the build and mhz lines not compared" 0 "PASS (matches"
bg "a server of another build" 2 "is another build" SERVER=old
bg "a server from before it said its build" 2 "is another build" SAID=1_unknown NOBUILD=1
bg "a result that does not say its build" 1 "is from build unknown" NOBUILD=1
bg "a result of another build" 1 "is from build old" RESULT=old
bg "another build, taken on purpose" 0 "PASS" SERVER=old RESULT=old ANY_BUILD=1
bg "a cut result" 1 "is not whole" CUT=1
bg "a cut result, taken on purpose" 0 "PASS" CUT=1 ALLOW_CUT=1
bg "the clock changed" 1 "status clock_changed" STATUS=clock_changed RC=4
bg "the on-chip memory refused" 1 "status sram_level2_refused" STATUS=sram_level2_refused
bg "the runner failed" 1 "did not exit 0" RC=3
JOBW="clock=396 profruns=0,1,0" bg "a battery job" 0 "about the cable"
JOBW="clock=set396" bg "a job that sets the clock: nothing asked of anyone" 0 "PASS"
bg "the battery low twice, then charged" 0 "PASS" LOWS=2 BATT_EVERY=1
bg "the battery low for good" 1 "status battery_low" LOWS=99 BATT_EVERY=1 BATT_WAIT=3
bg "the battery low, no wait wanted" 1 "status battery_low" LOWS=1 BATT_WAIT=0
bg "no memory, whole again in a new server" 0 "PASS" PIECES=1 NOMEM=no_memory_dlcache LOOP=1
bg "no memory in the new server either" 1 "FAIL: status core_open_failed" PIECES=always NOMEM=core_open_failed LOOP=1
bg "no memory, and no loop to start it" 1 "FAIL: status no_memory_dlcache" PIECES=1 NOMEM=no_memory_dlcache
bg "a restart for memory sets lowbat again" 0 "set again in the new server: lowbat 0" PIECES=1 NOMEM=no_memory_dlcache LOOP=1 SETS=i300_l0_b-1_n0_d1
bg "a restart for memory sets the brightness again" 0 "set again in the new server: bright 0" PIECES=1 NOMEM=no_memory_dlcache LOOP=1 SETS=i300_l15_b0_n0_d1
bg "a restart for memory, the settings not known" 0 "did not say its settings" PIECES=1 NOMEM=no_memory_dlcache LOOP=1
for p in "${pids[@]}"; do wait "$p" || fail=1; done
exit $fail
