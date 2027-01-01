#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The SPU dual-run check (TESTING.md "SPU mixer"): the SPU=check build mixes every sample with the fast path and with
# the reference model of tests/suites/spu_mix side by side and compares the output sample, every register and internal value and every
# capture store; this runs it over the three games (boot through their bench windows, the noods_games key scripts)
# and FRAMES (default 1500) frames of every homebrew ROM, 4 at a time, and prints one line per ROM:
#   NAME done ... all=FRAMEHASH audio=PCMHASH frames=N | spu check: S samples compared, D differing
# with the first differing samples (channel states) after it. The PCM and frame hashes must also equal
# tests/suites/spu_mix/pcm_ref.txt (the hashes NooDS's mixer gives). Usage: tools/audio/spu_check.sh [FRAMES]
# ARGS="slices=1 jit=1 [spubatch=N]" runs every ROM in slice mode (spu2: the windows against the model at every
# sample, "spu check: windows of N samples, W samples of them"); the refs are exact mode's, so they are not compared.
cd "$(dirname "$0")/../.."
FRAMES=${1:-1500}
make -s pc SPU=check >/dev/null || exit 1
OUT=$(mktemp -d build/spucheck/run.XXXXXX)
R=${ROMS:-$(tools/romdir.sh)}
{
echo "mkds $R/games/mkds.nds 2460 tests/suites/noods_games/mkds.keys"
echo "nsmb $R/games/nsmb.nds 3700 tests/suites/noods_games/nsmb.keys"
echo "platinum $R/games/platinum.nds 19360 tests/suites/noods_games/platinum.keys"
for f in $R/*.nds; do echo "$(basename $f .nds) $f $FRAMES -"; done
} | OUT=$OUT ARGS="${ARGS:-}" xargs -P 4 -L 1 bash -c '
    k=; [ "$4" != - ] && k="args=$4"
    build/spucheck/pc/nds4nspire-headless $2 $3 $k quiet=1 audio=1 $ARGS > $OUT/$1.out 2> $OUT/$1.err' _
for f in $OUT/*.out; do
    n=$(basename $f .out)
    ref=$(awk -v n=$n '$1 == n {print "all=" $5 " audio=" $6 " frames=" $7}' tests/suites/spu_mix/pcm_ref.txt)
    got=$(grep '^done' $f | sed 's/.*\(all=[0-9a-f]*\).*\(audio=[0-9a-f]* frames=[0-9]*\).*/\1 \2/')
    [ "$got" = "$ref" ] && same="= NooDS ref" || same="DIFFERS from NooDS ref ($ref)"
    [ -n "${ARGS:-}" ] && same="($ARGS: no ref)"
    echo "$n $(grep '^done' $f) $same | $(grep -h 'samples compared\|windows of' $OUT/$n.err | tr '\n' ' ')"
    grep -v -e 'samples compared' -e 'windows of' -e '^noods:' -e '^cpu:' -e '^jit:' $OUT/$n.err | head -20
done
