#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# One command, every scene, one table:
#   tools/speed/bench.sh LABEL [NAME...]
# LABEL names the run (results: build/speed-arm/runs/LABEL/NAME/report.txt, table: build/bench/LABEL.txt, its rows as
# CSV: build/bench/LABEL.csv). The scoreboard of main (docs/bench/scoreboard.csv) is tools/speed/scoreboard.sh's.
# Scenes: the bench games (tools/speed/games.txt, your own dumps), their from-boot runs (tools/speed/boot.txt) and the
# homebrew ones (tools/speed/scenes.txt), or only
# the NAMEs given. SCENES="FILE ..." picks other lists. JOBS=N scenes at a time (default 1, each runs 3
# qemu-arm: use at most 4 on the shared machine; ENGINE=core: default 4, each scene one qemu-arm beside its PC
# referee). FUNCS=N: N busiest functions in each report. The modeled numbers do not depend on JOBS.
# The measured program is unmodified NooDS (NOODS=DIR, default nds-nspire, read in place) through the
# harness tools/speed/headless.cpp; `ENGINE=core` measures this repo's own core instead (see
# DEVNOTES "WI-3: benching the WI-2 core").
# ENGINE=core runs what the calculator runs (tools/speed/shipped.txt: its settings, before the scene line's own words,
# which win; a scene line with a jit= word names all of its settings and gets none of them), with the calibrated memory timings (tools/calib/measured_timings.txt) and the
# profile-guided binary (make arm-pgo). For another configuration: SHIPPED=0 (the scene lines alone: the interpreter
# and the exact 3D renderer), TIMINGS=..., PGO=0 (make arm-qemu's binary), CORE_ARMBIN=FILE (a binary of your own).
# The table's "engine:" line (one per configuration, with its scenes, when they differ) says which it was: core/shipped-N, or core/bare for the scene lines alone, then what else
# differs: +scene (a scene line changes a setting), +nopgo, +timings-HASH, +armbin. Tables of two names are not compared.
# Its "no-profile:" line names the modules built without their counters (tools/pgo_cc.sh): their code differs for that.
# Needs the Ndless toolchain (. "$NSPIRE_TOOLS") and the qemu-arm with plugins (QEMU=...).
set -uo pipefail
{ # (bash reads all of this before running it)
cd "$(dirname "$0")/../.."
ROMS=${ROMS:-$(tools/romdir.sh)}
if [ "${ENGINE:-noods}" = core ]; then JOBS=${JOBS:-4}; else JOBS=${JOBS:-1}; fi
LABEL=${1:?usage: bench.sh LABEL [NAME...]}; shift
SCENES=${SCENES:-tools/speed/games.txt tools/speed/boot.txt tools/speed/scenes.txt}
[[ "$JOBS" =~ ^[1-9][0-9]*$ ]] || { echo "JOBS must be a positive integer" >&2; exit 1; }
for list in $SCENES; do
    [ -r "$list" ] || { echo "Cannot read scene list: $list" >&2; exit 1; }
done
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
# Build once. Parallel scene workers share these binaries and generated headers.
SHIPPED_ARGS= BASE_CONFIG= VARIANT= NOPGO=
if [ "${ENGINE:-noods}" = core ]; then
    PGO=${PGO:-1}
    if [ "$PGO" = 1 ]; then model=arm-pgo; else model=arm-qemu; fi
    make -s -j4 pc "$model" plugin PGO="$PGO" QEMU_PLUGIN_DIR="${QEMU%/qemu-arm}" || exit 1
    if [ "${SHIPPED:-1}" = 1 ]; then
        SHIPPED_ARGS=$(grep -v '^#' tools/speed/shipped.txt) || exit 1
        BASE_CONFIG=$(sed -n 's/^# config: //p' tools/speed/shipped.txt)
        [ -n "$BASE_CONFIG" ] || { echo "tools/speed/shipped.txt has no \"# config:\" line" >&2; exit 1; }
    fi
    # what else differs from the shipped configuration goes into its name
    timings=$(<tools/calib/measured_timings.txt)
    export TIMINGS=${TIMINGS:-$timings}
    if [ -n "${CORE_ARMBIN:-}" ]; then VARIANT=+armbin
    elif [ "$PGO" != 1 ]; then VARIANT=+nopgo
    else NOPGO=$(<build/arm-pgo/nopgo.txt) || exit 1; fi
    if [ "$TIMINGS" != "$timings" ]; then VARIANT+=+timings-$(printf %s "$TIMINGS" | sha256sum | cut -c1-8); fi
else
    make -s -f tools/speed/Makefile -j4 pc arm plugin QEMU="$QEMU" 2>&1 |
        sed -E '/__sync_synchronize|sync-\{none|specify exactly|note: the message|in function/d' || exit 1
fi
# the build id of the binaries make just built from this tree (tools/build_id.sh, as the calculator's log prints it):
# calc_speed.sh writes it to each RUN/build for tools/calib/drift.py, which it cannot tell of a prebuilt binary itself
BENCH_BUILD=$(sh tools/build_id.sh | sed 's/.*"\(.*\)".*/\1/')
if [ -n "${CORE_ARMBIN:-}" ]; then BENCH_BUILD=   # (not the binary built here)
elif [ "${ENGINE:-noods}" = core ]; then export CORE_ARMBIN=build/$model/nds4nspire.elf; fi
mkdir -p "build/speed-arm/runs/$LABEL" build/bench || exit 1
runs=()
pids=()
next=0
failed=0
wait_scene() {
    if ! wait "${pids[next]}"; then
        echo "Benchmark failed; see ${runs[next]}.log" >&2
        failed=1
    fi
    next=$((next + 1))
}
while read -r name rom frames measure args; do
    case "$name" in ''|'#'*) continue;; esac
    if [ $# -gt 0 ] && ! printf '%s\n' "$@" | grep -Fx -- "$name" >/dev/null; then continue; fi
    [ "$args" = - ] && args=
    config=
    if [ "${ENGINE:-noods}" = core ]; then
        config=${BASE_CONFIG:-bare}
        if [ -n "$SHIPPED_ARGS" ]; then
            own=" $args " whole=
            # a line that names the shipped settings whole (scoreboard.txt): what is left of it are its own words
            case "$own" in *" $SHIPPED_ARGS "*) whole=1 own="${own/" $SHIPPED_ARGS "/ }";; esac
            if [ -z "$whole" ] && [[ "$own" == *" jit="* ]]; then config=bare
            else
                for word in $own; do
                    case "$word" in args=*|keys=*|state=*) continue;; esac   # (the scene's input, not a setting)
                    case " $SHIPPED_ARGS " in *" $word "*) ;; *) config=$BASE_CONFIG+scene;; esac
                done
                args="$SHIPPED_ARGS $own"   # (the last value of a word wins: the scene's)
            fi
        fi
        config+=$VARIANT
    fi
    if (( ${#pids[@]} - next >= JOBS )); then wait_scene; fi
    echo "$name: $frames frames, timing $measure-$((frames - 1))"
    # shellcheck disable=SC2086
    NDS_BENCH_PREBUILT=1 NDS_BENCH_BUILD="$BENCH_BUILD" NDS_BENCH_CONFIG="$config" NDS_BENCH_NOPGO="$NOPGO" \
        tools/speed/calc_speed.sh "$LABEL/$name" "$ROMS/$rom" "$frames" "$measure" $args > "build/speed-arm/runs/$LABEL/$name.log" 2>&1 &
    pids+=("$!")
    runs+=("build/speed-arm/runs/$LABEL/$name")
done < <(cat $SCENES)
while (( next < ${#pids[@]} )); do wait_scene; done
(( failed == 0 )) || exit 1
(( ${#runs[@]} > 0 )) || { echo "No benchmark scenes matched" >&2; exit 1; }
for requested in "$@"; do
    if ! printf '%s\n' "${runs[@]##*/}" | grep -Fx -- "$requested" >/dev/null; then
        echo "Unknown benchmark scene: $requested" >&2; exit 1
    fi
done
grep -h "pictures" "${runs[@]/%/.log}"
table=$(python3 tools/speed/speed_report.py --table "${runs[@]}") || exit 1
printf '%s\n' "$table" | tee "build/bench/$LABEL.txt"
# the same runs as CSV, one row per scene (tools/speed/scoreboard.py csv: the scoreboard's columns)
python3 -I tools/speed/scoreboard.py csv "${runs[@]}" > "build/bench/$LABEL.csv" || exit 1
exit 0   # (inside the braces: bash must not read on in a file edited meanwhile)
}
