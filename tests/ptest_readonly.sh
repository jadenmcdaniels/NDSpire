#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")/.." && pwd); exec "$d/tools/capmem.sh" "$0" "$@"; fi
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/tmp
export TMPDIR="$PWD/build/tmp"
fixture=$(mktemp -d "$TMPDIR/ptest-readonly.XXXXXX")
mkdir -p "$fixture"/{bin,tests,tools}
cp tools/ptest-readonly.sh tools/gate_jobs.sh "$fixture/tools/"
cp tests/run_all.sh "$fixture/tests/run_all-real.sh"

cat > "$fixture/bin/make" <<'FAKE'
#!/bin/bash
set -eu
[[ ! -v MAKEFLAGS && ! -v MFLAGS && ! -v GNUMAKEFLAGS && ! -v MAKEOVERRIDES && ! -v MAKEFILES ]]
case "$*" in
    "-s MODE=games SUITE=$EXPECTED_FILTER suite-run-plan")
        echo game-plan >> trace
        [[ ${FAIL_PLAN:-0} = 0 ]]
        printf '%s\n' "$GAME_PLAN"
        ;;
    "-s MODE=unit SUITE= suite-run-plan")
        echo unit-plan >> trace
        printf '%s\n' "$UNIT_PLAN"
        ;;
    "-s -j$EXPECT_JOBS pc"|"-s -j$EXPECT_JOBS arm-qemu"|"-s -j$EXPECT_JOBS tns")
        echo "build $3" >> trace
        [[ $3 != ${FAIL_BUILD:-} ]]
        ;;
    *) echo "unexpected make $*" >> trace; exit 90 ;;
esac
FAKE
cat > "$fixture/tests/run_all.sh" <<'FAKE'
#!/bin/bash
set -eu
if [[ $1 = --games ]]; then
    echo game-runner >> trace
    shift
    [[ $SUITE = "$EXPECTED_FILTER" && $2 = "$GAME_PLAN" ]]
else
    echo unit-runner >> trace
    [[ -v SUITE && -z $SUITE && $2 = "$UNIT_PLAN" ]]
    [[ ${FAIL_UNIT:-0} = 0 ]]
fi
[[ $# = 2 && $1 = --expect-plan && $JOBS = "$EXPECT_JOBS" && ! -v GATE_JOBS && $TMPDIR = "$PWD/build/tmp" ]]
FAKE
# The planning test needs only the toolchain's presence check.
cp /usr/bin/true "$fixture/bin/arm-none-eabi-gcc"
chmod +x "$fixture/bin/make" "$fixture/tests/run_all.sh"

cd "$fixture"
export PATH="$PWD/bin:$PATH"
export EXPECTED_FILTER=arm7_fast_games,fe_games,noods_audio_games,noods_games,noods_video_games,r3df_games,slice_games,snd_shadow_games,spu_pcm_games
export UNIT_PLAN='selftest|host||'
# GATE_JOBS picks the workers and the build's -j; unset, tools/gate_jobs.sh sizes them (checked below)
export GATE_JOBS=2 EXPECT_JOBS=2
export GAME_PLAN=$'arm7_fast_games|host||arm7_fast_games\nfe_games|host||\nnoods_audio_games|host||\nnoods_games|host||\nnoods_video_games|host||\nr3df_games|host||\nslice_games|host||\nsnd_shadow_games|host||snd_shadow_games\nspu_pcm_games|host||'
good_plan=$GAME_PLAN
preflight=$'game-plan\nunit-plan'
builds=$'build pc\nbuild arm-qemu\nbuild tns'
checks=0

check_result() {
    local expected_status=$1 expected_trace=$2 status=0
    shift 2
    : > trace
    "$@" > output.log 2>&1 || status=$?
    if [[ $status != "$expected_status" || $(<trace) != "$expected_trace" ]]; then
        printf 'Expected status %s and trace:\n%s\nGot status %s and trace:\n' "$expected_status" "$expected_trace" "$status" >&2
        cat trace output.log >&2
        exit 1
    fi
    checks=$((checks+1))
}

check_result 0 "$preflight"$'\n'"$builds"$'\nunit-runner\ngame-runner' env \
    SUITE=ndz_games,fe_usb_games JOBS=99 MAKEFLAGS='-e SUITE=ndz_games' MFLAGS=-e \
    GNUMAKEFLAGS=-e MAKEOVERRIDES=SUITE=fe_usb_games MAKEFILES=extra.mk tools/ptest-readonly.sh
check_result 2 "" tools/ptest-readonly.sh ndz_games
check_result 2 "" tools/ptest-readonly.sh ''
check_result 1 game-plan env FAIL_PLAN=1 tools/ptest-readonly.sh
check_result 2 game-plan env GAME_PLAN= tools/ptest-readonly.sh
check_result 2 game-plan env GAME_PLAN="${good_plan%$'\n'*}" tools/ptest-readonly.sh
check_result 2 game-plan env GAME_PLAN="$good_plan"$'\nfuture_games|host||' tools/ptest-readonly.sh
check_result 2 game-plan env GAME_PLAN="$good_plan"$'\nfe_games|host||' tools/ptest-readonly.sh
check_result 2 game-plan env GAME_PLAN="$good_plan"$'\nndz_games|host||\nfe_usb_games|host||' tools/ptest-readonly.sh
check_result 2 game-plan env GAME_PLAN="${good_plan/fe_games|host/fe_games|arm}" tools/ptest-readonly.sh
check_result 2 "$preflight" env UNIT_PLAN= tools/ptest-readonly.sh
check_result 2 "$preflight" env UNIT_PLAN="$UNIT_PLAN"$'\nndz_games|host||' tools/ptest-readonly.sh
check_result 1 "$preflight"$'\nbuild pc' env FAIL_BUILD=pc tools/ptest-readonly.sh
check_result 1 "$preflight"$'\n'"$builds"$'\nunit-runner' env FAIL_UNIT=1 tools/ptest-readonly.sh
check_result 0 "$preflight"$'\n'"$builds"$'\nunit-runner\ngame-runner' env GATE_JOBS=5 EXPECT_JOBS=5 tools/ptest-readonly.sh
check_result 2 "" env GATE_JOBS=9 tools/ptest-readonly.sh
check_result 2 "" env GATE_JOBS=0 tools/ptest-readonly.sh
check_result 2 "" env GATE_JOBS=x tools/ptest-readonly.sh
auto=$(GATE_JOBS_MIN=2 GATE_JOBS_MAX=8 tools/gate_jobs.sh)
[[ $auto =~ ^[2-8]$ ]] || { echo "gate_jobs.sh printed '$auto'" >&2; exit 1; }
checks=$((checks+1))
check_result 0 "$preflight"$'\n'"$builds"$'\nunit-runner\ngame-runner' env -u GATE_JOBS EXPECT_JOBS="$auto" \
    GATE_JOBS_MIN="$auto" GATE_JOBS_MAX="$auto" tools/ptest-readonly.sh

# Exercise the real runner's final check with a plan that changed after preflight.
check_result 2 game-plan env SUITE="$EXPECTED_FILTER" GAME_PLAN="$good_plan"$'\nndz_games|host||' \
    tests/run_all-real.sh --games --expect-plan "$good_plan"
check_result 2 game-plan env SUITE="$EXPECTED_FILTER" GAME_PLAN= \
    tests/run_all-real.sh --games --expect-plan "$good_plan"
# fast-model: SUITE_<name>_SPLIT (the plan's fifth field "split"): the real runner runs a split suite's host and ARM
# targets at the same time and an unsplit suite's one after the other, and counts both targets' checks and exit
# statuses either way. Fake targets: each records its start, waits (up to 5 s) for its partner's start when the
# suite is split, and checks that its partner is not running when it is not.
split=$(mktemp -d "$TMPDIR/ptest-split.XXXXXX")
mkdir -p "$split"/{bin,tests,tools}
cp "$fixture/tests/run_all-real.sh" "$split/tests/run_all.sh"
cp tools/gate_jobs.sh "$split/tools/"
: > "$split/tests/suite_ms.txt"
cp /usr/bin/true "$split/bin/arm-none-eabi-gcc"
cat > "$split/bin/make" <<'FAKE'
#!/bin/bash
case "$*" in
    *suite-run-plan) printf '%s\n' "$SPLIT_PLAN" ;;
    *test-build) ;;
    *) echo "unexpected make $*" >&2; exit 90 ;;
esac
FAKE
cat > "$split/target" <<'FAKE'
#!/bin/bash
# target NAME SIDE (host / arm): "NAME 2 checks, F failed"; exit status from EXIT_<NAME>_<SIDE> (default 0)
s=$1 me=$2 other=host; [ "$me" = host ] && other=arm
d=$MARKS
touch "$d/$s.$me.start"
failed=0
if [[ $s == split* ]]; then
    for _ in $(seq 50); do [ -e "$d/$s.$other.start" ] && break; sleep 0.1; done
    [ -e "$d/$s.$other.start" ] || failed=1
else
    [ -e "$d/$s.$other.start" ] && [ ! -e "$d/$s.$other.end" ] && failed=1
    sleep 0.3
fi
touch "$d/$s.$me.end"
echo "$s 2 checks, $failed failed"
v=EXIT_${s}_$me; exit "${!v:-0}"
FAKE
cat > "$split/bin/qemu" <<'FAKE'
#!/bin/bash
[[ $1 = -cpu && $2 = arm926 ]] || exit 91
elf=$3; s=${elf##*/}; s=${s%.elf}
exec ./target "$s" arm
FAKE
chmod +x "$split/bin/make" "$split/target" "$split/bin/qemu" "$split/tests/run_all.sh"
for s in split1 split2 serial1; do
    mkdir -p "$split/build/tests/host/$s" "$split/build/tests/arm/$s"
    printf '#!/bin/bash\nexec ./target %s host\n' "$s" > "$split/build/tests/host/$s/$s"
    chmod +x "$split/build/tests/host/$s/$s"
done
split_run() {   # expected status, expected summary line, env assignments...
    local want=$1 line=$2 status=0
    shift 2
    ( cd "$split" && env MARKS="$(mktemp -d "$split/marks.XXXXXX")" PATH="$split/bin:$PATH" QEMU=qemu JOBS=3 SUITE= \
        SPLIT_PLAN=$'split1|host arm|||split\nsplit2|host arm|||split\nserial1|host arm||' "$@" tests/run_all.sh ) \
        > "$split/out.log" 2>&1 || status=$?
    if [[ $status != "$want" ]] || ! grep -q "^nds4nspire tests: $line (" "$split/out.log"; then
        echo "split runner: expected status $want and '$line'; got status $status:" >&2
        cat "$split/out.log" >&2
        exit 1
    fi
    checks=$((checks+1))
}
split_run 0 "3 suites, 12 checks, 0 failed"
split_run 1 "3 suites, 12 checks, 1 failed" EXIT_split1_arm=3      # an ARM target's exit status, split
split_run 1 "3 suites, 12 checks, 1 failed" EXIT_split2_host=1     # a host target's exit status, split
split_run 1 "3 suites, 12 checks, 1 failed" EXIT_serial1_arm=2     # unsplit as before
# a split suite run one target after the other (no "split" in the plan): its host target waits for the ARM one in
# vain, so the fakes have teeth
split_run 1 "3 suites, 12 checks, 1 failed" SPLIT_PLAN=$'split1|host arm||\nsplit2|host arm|||split\nserial1|host arm||'
# an unsplit suite run at the same time fails: likewise
split_run 1 "3 suites, 12 checks, 1 failed" SPLIT_PLAN=$'split1|host arm|||split\nsplit2|host arm|||split\nserial1|host arm|||split'
printf 'ptest-readonly: %d checks passed\n' "$checks"
