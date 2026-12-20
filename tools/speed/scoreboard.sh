#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The bench scoreboard (issue #12): benches this commit in the frozen configuration (tools/speed/scoreboard.txt) and
# adds a row per scene to docs/bench/scoreboard.csv, replacing that commit's rows from an earlier run on the same setup.
# Then it prints the commit against the one benched before it (tools/speed/scoreboard.py show).
#   tools/speed/scoreboard.sh [NAME...]
# NAMEs: only those scenes of scoreboard.txt. CSV=FILE writes elsewhere (default docs/bench/scoreboard.csv). JOBS,
# QEMU, ROMS as in tools/speed/bench.sh. Run it on a clean checkout of a main commit, then commit the CSV: the rows are
# filed under HEAD, so the tree must be HEAD. The settings that would change the numbers (TIMINGS, CPI, MHZ,
# LAYOUT_SEED, another core binary) must be unset: they are part of the frozen configuration.
# Results: build/speed-arm/runs/sb-COMMIT/NAME (reports), build/bench/sb-COMMIT.txt (bench.sh's table).
set -uo pipefail
{
cd "$(dirname "$0")/../.."
CONF=tools/speed/scoreboard.txt
CSV=${CSV:-docs/bench/scoreboard.csv}
config=$(python3 -I tools/speed/scoreboard.py config "$CONF") || exit 1
for v in TIMINGS CPI MHZ LAYOUT_SEED CORE_ARMBIN CORE_PCBIN CORE_PLUGIN NDS_PRESENT_FULL NDS_PRESENT_EXACT_60 \
         NDS_PRESENT_WORLD; do
    [ -z "${!v:-}" ] || { echo "$v is set: the scoreboard's configuration $config fixes it (unset it)" >&2; exit 1; }
done
if [ -n "$(git status --porcelain --untracked-files=no -- . ":!$CSV")" ]; then
    echo "The tree has changes: the rows would be filed under $(git rev-parse --short HEAD) but measure other code" >&2
    exit 1
fi
commit=$(git rev-parse --short=10 HEAD) || exit 1
date=$(git show -s --format=%cs HEAD)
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
# The bench machine's setup, as .github/workflows/bench.yml fingerprints it: rows of different setups are not compared
setup=$( {
    "$QEMU" --version | head -1; sha256sum "$QEMU" | cut -d' ' -f1
    arm-none-eabi-gcc --version | head -1
    for rom in $(printf '%s\n' "${roms[@]}" | sort -u); do printf '%s %s\n' "$rom" "$(stat -L -c %s "$ROMS/$rom")"; done
} | sha256sum | cut -c1-8) || exit 1
label=sb-$commit
tools/speed/bench.sh "$label" "$@" || exit 1
mkdir -p "$(dirname "$CSV")" || exit 1
python3 -I tools/speed/scoreboard.py add "$CSV" --config "$config" --commit "$commit" --date "$date" --setup "$setup" \
    "${names[@]/#/build/speed-arm/runs/$label/}" || exit 1
echo
python3 -I tools/speed/scoreboard.py show "$CSV" --config "$config" "$commit"
}
