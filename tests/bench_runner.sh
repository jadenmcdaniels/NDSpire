#!/bin/bash
if [ -z "${CAPMEM_IN:-}" ]; then exec "$(dirname "$0")/../tools/capmem.sh" "$0" "$@"; fi
# Exercise the actual parallel runner with short homebrew scenes and a failed PC reference.
set -eu
cd "$(dirname "$0")/.."
mkdir -p build/bench build/tmp
export TMPDIR="$PWD/build/tmp"
export ENGINE=core JOBS=2
dir=$(mktemp -d build/bench/runner-XXXXXX)
label=${dir##*/}
export SCENES="$dir/scenes.txt"
printf '%s\n' 'first rockwrestler.nds 5 2 -' 'second traffic_escape.nds 5 2 -' \
    'skipped rockwrestler.nds 5 2 render=3' > "$SCENES"
runner=tools/speed/bench.sh
"$runner" "$label-ok" > "$dir/ok.log" 2>&1
for scene in first second; do
    grep -Fq "frames 1 4: the ARM build's pictures match the PC build's" "build/speed-arm/runs/$label-ok/$scene.log"
    grep -Eq "^$scene +2 +" "build/bench/$label-ok.txt"
done
grep -Fq '0 matched pictures, 2 matched skipped frames' "build/speed-arm/runs/$label-ok/skipped.log"

must_fail() {
    local name=$1
    shift
    if "$runner" "$label-$name" "$@" > "$dir/$name.log" 2>&1; then
        echo "Expected benchmark failure for $name" >&2
        return 1
    fi
    test ! -e "build/bench/$label-$name.txt"
}

must_fail empty no-such-scene
must_fail partial first no-such-scene
printf '%s\n' 'missing missing-benchmark-test-rom.nds 5 2 -' >> "$SCENES"
must_fail worker missing second
grep -Fq 'missing.log' "$dir/worker.log"
CORE_PCBIN=/bin/true must_fail nohash first
grep -Fq 'Frame 1 pictures missing or different' "build/speed-arm/runs/$label-nohash/first.log"
CORE_PCBIN="$dir/missing-pc" must_fail no_reference first
grep -Fq 'Missing PC reference' "build/speed-arm/runs/$label-no_reference/first.log"
echo "Parallel benchmark, drawn and skipped checkpoints, scene selection, failed worker and missing PC evidence passed."
