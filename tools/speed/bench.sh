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
if [ "${ENGINE:-noods}" = core ]; then
    make -s -j4 pc arm-qemu plugin QEMU_PLUGIN_DIR="${QEMU%/qemu-arm}" || exit 1
else
    make -s -f tools/speed/Makefile -j4 pc arm plugin QEMU="$QEMU" 2>&1 |
        sed -E '/__sync_synchronize|sync-\{none|specify exactly|note: the message|in function/d' || exit 1
fi
# the build id of the binaries make just built from this tree (tools/build_id.sh, as the calculator's log prints it):
# calc_speed.sh writes it to each RUN/build for tools/calib/drift.py, which it cannot tell of a prebuilt binary itself
BENCH_BUILD=$(sh tools/build_id.sh | sed 's/.*"\(.*\)".*/\1/')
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
    if (( ${#pids[@]} - next >= JOBS )); then wait_scene; fi
    echo "$name: $frames frames, timing $measure-$((frames - 1))"
    # shellcheck disable=SC2086
    NDS_BENCH_PREBUILT=1 NDS_BENCH_BUILD="$BENCH_BUILD" tools/speed/calc_speed.sh "$LABEL/$name" "$ROMS/$rom" "$frames" "$measure" $args > "build/speed-arm/runs/$LABEL/$name.log" 2>&1 &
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
}
