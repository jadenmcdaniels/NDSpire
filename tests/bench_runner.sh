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

# each run says its configuration: the shipped one, and another name for a scene line that changes a setting
shipped=$(sed -n 's/^# config: //p' tools/speed/shipped.txt)
config() { cat "build/speed-arm/runs/$label-$1/$2/config"; }
test "$(config ok first)" = "$shipped"
test "$(config ok skipped)" = "$shipped+scene"
# a line that names the shipped settings whole and changes one after them is not the shipped configuration
words=$(grep -v '^#' tools/speed/shipped.txt)
printf '%s\n' "whole rockwrestler.nds 5 2 $words" "changed rockwrestler.nds 5 2 $words render=3" \
    "silent rockwrestler.nds 5 2 audio=0 rom=ram" > "$dir/words.txt"
SCENES="$dir/words.txt" "$runner" "$label-words" > "$dir/words.log" 2>&1
test "$(config words whole)" = "$shipped"
test "$(config words changed)" = "$shipped+scene"
test "$(config words silent)" = "$shipped+scene"
grep -Fxq "engine: core/$shipped whole" "build/bench/$label-words.txt"
grep -Fxq "engine: core/$shipped+scene changed silent" "build/bench/$label-words.txt"
PGO=0 "$runner" "$label-nopgo" first > "$dir/nopgo.log" 2>&1
test "$(config nopgo first)" = "$shipped+nopgo"
SHIPPED=0 TIMINGS=fill=118,write=6,word=6,writeback=60 "$runner" "$label-bare" first > "$dir/bare.log" 2>&1
[[ "$(config bare first)" == bare+timings-???????? ]]
if python3 tools/speed/speed_report.py --compare "build/bench/$label-nopgo.txt" "build/bench/$label-bare.txt" > "$dir/compare.log"; then
    echo "Two configurations were compared" >&2; exit 1
fi
grep -Fq 'not comparable' "$dir/compare.log"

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
