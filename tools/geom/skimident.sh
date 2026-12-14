#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# dec05-geom: the skim on against the skim off in one binary (DEVNOTES "Geometry that never reaches the screen"):
#   tools/geom/skimident.sh LABEL ROM FRAMES [headless arguments...]
# runs the headless program twice (geomskim=0, geomskim=1) with hash=565 quiet=0 and a state saved after the last
# frame, and compares every frame's picture hashes, the final line and the two state files byte for byte. The
# outputs stay in build/skimident/LABEL-{0,1}.{txt,state}. ARM=1: the ARM build under qemu-arm -cpu arm926
# (build/arm-qemu/nds4nspire.elf) instead of build/pc/nds4nspire-headless. Prints one line; exit 1 on a difference.
# SWITCH=geomlazy (round 2): the same for the lazy path (geomlazy=0 against geomlazy=1; outputs LABEL-lazy-{0,1}).
# ON=n / OFF=n: the switch's values for the two runs (default 1 and 0).
set -u
cd "$(dirname "$0")/../.." || exit 2
[ $# -ge 3 ] || { sed -n 3,9p "$0"; exit 2; }
LABEL=$1; ROM=$2; FRAMES=$3; shift 3
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm}
if [ -n "${ARM:-}" ]; then run=("$QEMU" -cpu arm926 build/arm-qemu/nds4nspire.elf); else run=(setarch "$(uname -m)" -R build/pc/nds4nspire-headless); fi   # (-R: the JIT's statistics line counts code bytes that follow host addresses)
D=build/skimident
mkdir -p "$D"
SWITCH=${SWITCH:-geomskim}
[ "$SWITCH" = geomskim ] || LABEL=$LABEL-${SWITCH#geom}
for n in 0 1; do
    # (through an arguments file: the ARM build's command line holds 255 bytes)
    v=${OFF:-0}; [ $n = 1 ] && v=${ON:-1}   # (dec06-geomcuts: OFF, the value for "off", default 0)
    printf '%s\n' "$@" hash=565 quiet=0 $SWITCH=$v "savestate=$((FRAMES - 1)):$D/$LABEL-$n.state" > "$D/$LABEL-$n.args"
    "${run[@]}" "$ROM" "$FRAMES" "args=$D/$LABEL-$n.args" > "$D/$LABEL-$n.txt" 2>&1 ||
        { echo "$LABEL: the run with $SWITCH=$n failed: $D/$LABEL-$n.txt"; exit 1; }
done
# (the skim's and skip mode's statistics lines and the state's file name are the only lines that may differ; with
# SWITCH=geomlazy also the JIT lines' enters / resumes counts, the times the dispatcher was entered: the lazy path
# raises the GXFIFO interrupt request where it drains, which can add an event that finds nothing to do)
flt() { grep -v "^geomskim \|^geom swaps=\|^geom skip_tests=\|$LABEL-$1.state" "$D/$LABEL-$1.txt" |
    if [ "$SWITCH" = geomskim ]; then cat; else sed 's/ enters [0-9]*/ enters N/; s/ resumes [0-9]*/ resumes N/; s/ hits [0-9]*/ hits N/; s/ heap_highwater [0-9]*/ heap_highwater N/'; fi; }
if ! diff <(flt 0) <(flt 1) > "$D/$LABEL.diff"; then
    echo "$LABEL: DIFFERENT output with $SWITCH=1: $D/$LABEL.diff"; exit 1
fi
[ -s "$D/$LABEL-1.state" ] || { echo "$LABEL: no state written"; exit 1; }
cmp -s "$D/$LABEL-0.state" "$D/$LABEL-1.state" || { echo "$LABEL: DIFFERENT final state with $SWITCH=1"; exit 1; }
echo "$LABEL: $(grep -c '^frame ' "$D/$LABEL-1.txt") frames' hashes, the final line and the state ($(stat -c %s "$D/$LABEL-1.state") bytes) identical; $(grep '^geomskim ' "$D/$LABEL-1.txt") $([ "$SWITCH" = geomskim ] || grep '^geom swaps=' "$D/$LABEL-1.txt" | cut -c1-150)"
