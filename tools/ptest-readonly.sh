#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); exec "$d/capmem.sh" "$0" "$@"; fi
# Stock unit tests and the game suites that read your own game dumps in place.
set -eu
cd "$(dirname "$0")/.."

if (( $# != 0 )); then
    echo "Usage: tools/ptest-readonly.sh (fixed suite selection)" >&2
    exit 2
fi

# Do not let a caller's make options or filter alter either pass.
# Workers: GATE_JOBS=N (1..8), else tools/gate_jobs.sh (the idle CPUs and free memory now, 2..8). A caller's JOBS is
# ignored. qemu-arm stays at most 4 processes (tests/run_all.sh QEMU_SLOTS) whatever the worker count.
gate_jobs=${GATE_JOBS:-$(tools/gate_jobs.sh)}
if ! [[ $gate_jobs =~ ^[1-8]$ ]]; then
    echo "GATE_JOBS must be 1..8" >&2
    exit 2
fi
unset SUITE MAKEFLAGS MFLAGS GNUMAKEFLAGS MAKEOVERRIDES MAKEFILES GATE_JOBS
export JOBS=$gate_jobs TMPDIR="$PWD/build/tmp"
mkdir -p "$TMPDIR"
if ! command -v arm-none-eabi-gcc >/dev/null; then . "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"; fi

readonly game_filter=arm7_fast_games,fe_games,noods_audio_games,noods_games,noods_video_games,r3df_games,slice_games,snd_shadow_games,spu_pcm_games
game_plan=$(make -s MODE=games SUITE="$game_filter" suite-run-plan)
if [[ $(cut -d '|' -f1 <<< "$game_plan") != "${game_filter//,/$'\n'}" ]]; then
    echo "Read-only game suite selection changed (expected $game_filter)" >&2
    exit 2
fi
game_row='^[a-z0-9_]+\|host\|\|[a-z0-9_]*$'
while IFS= read -r row; do
    if [[ ! $row =~ $game_row ]]; then
        echo "Unexpected read-only game suite plan entry: $row" >&2
        exit 2
    fi
done <<< "$game_plan"

unit_plan=$(make -s MODE=unit SUITE= suite-run-plan)
unit_names=$(cut -d '|' -f1 <<< "$unit_plan")
if [[ -z $unit_names ]] || grep -Exq 'ndz_games|fe_usb_games' <<< "$unit_names"; then
    echo "Expected a nonempty stock unit plan excluding ndz_games and fe_usb_games" >&2
    exit 2
fi

for target in pc arm-qemu tns; do
    log=build/ptest-"$target".log
    if ! make -s -j"$JOBS" "$target" >"$log" 2>&1; then
        echo "build $target: FAILED ($log)" >&2
        exit 1
    fi
    echo "build $target: ok"
done

SUITE= tests/run_all.sh --expect-plan "$unit_plan"
SUITE="$game_filter" tests/run_all.sh --games --expect-plan "$game_plan"
