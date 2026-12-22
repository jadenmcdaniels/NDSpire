#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The bench scoreboard (issue #12): benches this commit in the frozen configuration (tools/speed/scoreboard.txt) and
# adds a row per scene to docs/bench/scoreboard.csv, replacing that commit's rows from an earlier run on the same setup.
# Then it prints the commit against the one benched before it (tools/speed/scoreboard.py show).
#   tools/speed/scoreboard.sh [NAME...]
# NAMEs: only those scenes of scoreboard.txt. CSV=FILE writes elsewhere (default docs/bench/scoreboard.csv). JOBS,
# QEMU, ROMS as in tools/speed/bench.sh. Run it on a clean checkout of a main commit, then commit the CSV: the rows are
# filed under HEAD, so the tree must be HEAD (no changed file, no untracked file under src/: the Makefile compiles
# whatever sources are there). The settings that would change the numbers (TIMINGS, CPI, MHZ, LAYOUT_SEED, another core
# binary, the Makefile's build variants such as CPU, VIEWCACHE, R3D) must be unset: they are part of the frozen
# configuration.
# Results: build/speed-arm/runs/sb-COMMIT/NAME (reports), build/bench/sb-COMMIT.txt (bench.sh's table).
set -uo pipefail
{
cd "$(dirname "$0")/../.."
CONF=tools/speed/scoreboard.txt
CSV=${CSV:-docs/bench/scoreboard.csv}
config=$(python3 -I tools/speed/scoreboard.py config "$CONF") || exit 1
# What calc_speed.sh and speed_report.py read (the first two lines), then what the Makefile builds differently for
for v in TIMINGS PGO SHIPPED CPI MHZ LAYOUT_SEED CORE_ARMBIN CORE_PCBIN CORE_PLUGIN NDS_PRESENT_FULL NDS_PRESENT_EXACT_60 \
         NDS_PRESENT_WORLD NDS_BENCH_NDZ NDS_BENCH_CHECKPOINT \
         CORE CORE_SRCS CPU VIEWCACHE V2D SPU R3D GEOM JITPROF MEMSIM IO7BISECT GEOMPROBE LAZYPROBE GEOMS0 EVPROBE \
         LOCKSTEP STATS PLUGIN_SRC; do
    [ -z "${!v:-}" ] || { echo "$v is set: the scoreboard's configuration $config fixes it (unset it)" >&2; exit 1; }
done
# The tree must be HEAD, but for the CSV itself (only a path inside the tree can be excluded: git refuses others)
root=$(pwd -P)
csv_abs=$(realpath -m -- "$CSV") || exit 1
except=()
case "$csv_abs" in "$root"/*) except=(":(top,exclude,literal)${csv_abs#"$root"/}");; esac
status=$(git status --porcelain --untracked-files=all -- . ${except[@]+"${except[@]}"}) ||
    { echo "git status failed: cannot tell whether the tree is HEAD" >&2; exit 1; }
# changed tracked files anywhere, and untracked ones under src/ (the Makefile's wildcards would compile them)
dirty=$(printf '%s\n' "$status" | grep -E '^([^?]|\?\? "?src/)')
if [ -n "$dirty" ]; then
    echo "The tree has changes: the rows would be filed under $(git rev-parse --short HEAD) but measure other code" >&2
    printf '%s\n' "$dirty" | head -10 >&2
    exit 1
fi
commit=$(git rev-parse --short=10 HEAD) || exit 1
# the commit's time in UTC, to the second: scoreboard.py orders the commits by it
date=$(TZ=UTC0 git show -s --date=format-local:%Y-%m-%dT%H:%M:%SZ --format=%cd HEAD) || exit 1
export ENGINE=core SCENES=$CONF
export ROMS=${ROMS:-$(tools/romdir.sh)}
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
names=()
roms=()
while read -r name rom _; do
    case "$name" in ''|'#'*) continue;; esac
    if [ $# -gt 0 ] && ! printf '%s\n' "$@" | grep -Fx -- "$name" >/dev/null; then continue; fi
    names+=("$name")
    [ -r "$ROMS/$rom" ] || { echo "Missing under $ROMS: $rom (README.md: NDSPIRE_GAMES)" >&2; exit 1; }
    roms+=("$rom")
done < "$CONF"
(( ${#names[@]} > 0 )) || { echo "No scoreboard scenes matched" >&2; exit 1; }
command -v arm-none-eabi-gcc >/dev/null || { echo "no Ndless toolchain on PATH (. \"\$NSPIRE_TOOLS\")" >&2; exit 1; }
# The bench machine's setup: rows of different setups are not compared. Like .github/workflows/bench.yml's
# fingerprint, but of the ROMs' contents, not their size and time: dumps of one game are padded to the same size
# (each part is checked: a part that failed would leave a fingerprint that different setups share)
qemu_bin=$(command -v -- "$QEMU") || { echo "no qemu-arm at $QEMU (QEMU=...)" >&2; exit 1; }
qemu_id=$("$qemu_bin" --version | head -1) && [ -n "$qemu_id" ] || { echo "$qemu_bin --version failed" >&2; exit 1; }
qemu_sum=$(sha256sum "$qemu_bin") || exit 1
gcc_id=$(arm-none-eabi-gcc --version | head -1) && [ -n "$gcc_id" ] ||
    { echo "arm-none-eabi-gcc --version failed" >&2; exit 1; }
rom_sums=$(for rom in $(printf '%s\n' "${roms[@]}" | sort -u); do
    sum=$(sha256sum "$ROMS/$rom") || exit 1
    printf '%s %s\n' "$rom" "${sum%% *}"
done) || exit 1
setup=$(printf '%s\n' "$qemu_id" "${qemu_sum%% *}" "$gcc_id" "$rom_sums" | sha256sum | cut -c1-12) || exit 1
label=sb-$commit
tools/speed/bench.sh "$label" "$@" || exit 1
mkdir -p "$(dirname "$CSV")" || exit 1
python3 -I tools/speed/scoreboard.py add "$CSV" --config "$config" --commit "$commit" --date "$date" --setup "$setup" \
    "${names[@]/#/build/speed-arm/runs/$label/}" || exit 1
echo
python3 -I tools/speed/scoreboard.py show "$CSV" --config "$config" "$commit"
}
