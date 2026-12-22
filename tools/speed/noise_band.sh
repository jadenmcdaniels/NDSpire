#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The bench's noise band (issue #11): code placement alone moves model ms, so a small "win" can be layout luck. This
# benches this tree's own core (ENGINE=core) linked in several orders (mk/arm-qemu.mk LAYOUT_SEED: the same objects,
# shuffled), and writes per scene the spread of host/frame and msModel over them, in percent of the median, to
# tools/speed/noise.txt. speed_report.py --compare, ci/bench_compare.py and tools/calib/cmp_runs.py read it: a
# change counts as a win only if it beats its scene's band, and only for tables of this engine (noise.txt's
# "# engine:" line, from speed_report.py --noise).
#   tools/speed/noise_band.sh [NAME...]
# NAMEs: only those scenes (the others' lines in noise.txt are kept if they are of the same configuration, else dropped). SEEDS="0 1 2 3 4" (default; 0 is the normal
# link order), OUT=FILE (default tools/speed/noise.txt), JOBS, QEMU, ROMS as in tools/speed/bench.sh. SCENES: the
# scene lists (default bench.sh's and tools/speed/heldout.txt, so it needs the held-out dumps as well). Tables:
# build/bench/noise-sSEED.txt. Measure again when the code changes much (a new subsystem, the ordering file).
set -uo pipefail
{
cd "$(dirname "$0")/../.."
SEEDS=${SEEDS:-0 1 2 3 4}
OUT=${OUT:-tools/speed/noise.txt}
export ENGINE=core
# bench.sh's lists and the held-out scenes, which tools/speed/heldout_check.sh judges against their bands too
export SCENES=${SCENES:-tools/speed/games.txt tools/speed/boot.txt tools/speed/scenes.txt tools/speed/heldout.txt}
# Every ROM first: bench.sh finds a missing one only after it has benched all the other scenes
export ROMS=${ROMS:-$(tools/romdir.sh)}
for list in $SCENES; do
    [ -r "$list" ] || { echo "Cannot read scene list: $list" >&2; exit 1; }
done
missing=
while read -r name rom _; do
    case "$name" in ''|'#'*) continue;; esac
    if [ $# -gt 0 ] && ! printf '%s\n' "$@" | grep -Fx -- "$name" >/dev/null; then continue; fi
    if [ ! -r "$ROMS/$rom" ] && [[ " $missing " != *" $rom "* ]]; then missing="$missing $rom"; fi
done < <(cat $SCENES)
[ -z "$missing" ] || { echo "Missing under $ROMS:$missing (README.md: NDSPIRE_TESTROMS, NDSPIRE_GAMES)" >&2; exit 1; }
tables=()
for s in $SEEDS; do
    [[ "$s" =~ ^[0-9]+$ ]] || { echo "SEEDS must be non-negative integers" >&2; exit 1; }
    echo "== layout seed $s"
    LAYOUT_SEED=$s tools/speed/bench.sh "noise-s$s" "$@" || { echo "Bench failed (seed $s)" >&2; exit 1; }
    tables+=("build/bench/noise-s$s.txt")
done
(( ${#tables[@]} >= 2 )) || { echo "SEEDS needs at least two layouts" >&2; exit 1; }
# relink in the normal order, so a later bench.sh does not measure the last shuffle by accident
relink=(arm-qemu)
if [ "${PGO:-1}" = 1 ]; then relink+=(arm-pgo); fi   # (PGO=0 has no such target)
make -s LAYOUT_SEED= "${relink[@]}" || exit 1
new=$(python3 tools/speed/speed_report.py --noise "${tables[@]}") || exit 1
# the other scenes' bands stay only if they are of the configuration measured now
engine() { sed -n 's/^# engine: //p'; }
keep=
if [ -r "$OUT" ]; then
    if [ "$(engine < "$OUT")" = "$(engine <<< "$new")" ]; then keep=1
    else echo "$OUT was measured with $(engine < "$OUT"), this is $(engine <<< "$new"): its other scenes' bands are dropped" >&2; fi
fi
{
    echo "# The bench's noise band per scene (issue #11), from tools/speed/noise_band.sh: this tree's core linked in"
    echo "# ${#tables[@]} orders (LAYOUT_SEED $SEEDS), the spread (max - min) of host/frame and of msModel over them in percent"
    echo "# of the median, and msModel's spread in ms. An A/B change of msModel inside its scene's band is noise."
    echo "# Measured at $(git rev-parse --short HEAD)$(git diff --quiet HEAD || echo ' (uncommitted changes)'), $(date +%F)."
    printf '%s\n' "$new" | sed -n '1p'
    printf '%s\n' "$new" | sed '1d'
    # scenes measured before and not this time
    if [ -n "$keep" ]; then
        while read -r line; do
            name=${line%% *}
            case "$name" in ''|'#'*) continue;; esac
            if ! grep -q "^$name " <<< "$new"; then printf '%s\n' "$line"; fi
        done < "$OUT"
    fi
} > "$OUT.new" && mv "$OUT.new" "$OUT" || exit 1
cat "$OUT"
}
