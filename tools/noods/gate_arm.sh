#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# WI-2 gate (a) on arm-qemu: for each bench game the PC build boots to the state frame and saves a state,
# the arm-qemu build loads it, runs to FRAMES-1, and its frames MEASURE-1 and FRAMES-1 hash like unmodified NooDS's
# (tests/suites/noods_games/ref_frames.txt). One game at a time (long runs). EXTRA='rom=stream cache=4M' reruns with the
# ROM streamed through rom_read(). Prints the hash lines, "OK"/"DIFF" per frame and the heap high-water mark.
set -u
cd "$(dirname "$0")/../.."
. "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
Q=~/nspire/build/tools/qemu/root/usr/bin/qemu-arm
G=${ROMS:-$(tools/romdir.sh)}/games
W=build/gate_arm; mkdir -p $W
for sc in "mkds 2460 2160 2150" "nsmb 3700 3400 3390" "platinum 19360 19060 19049"; do
    set -- $sc; g=$1; F=$2; M=$3; S=$4
    K=tests/suites/noods_games/$g.keys
    { cat $K; echo quiet=1; echo savestate=$S:$W/$g.state; } > $W/$g.pc.txt
    build/pc/nds4nspire-headless $G/$g.nds $((S + 1)) args=$W/$g.pc.txt > $W/$g.pc.log 2>&1
    { cat $K; echo "dump=$((M-1))+$((F-1))"; echo "out=$W/$g"; echo "loadstate=$W/$g.state"; for e in ${EXTRA:-}; do echo $e; done; } > $W/$g.arm.txt
    $Q -cpu arm926 build/arm-qemu/nds4nspire.elf $G/$g.nds $F args=$W/$g.arm.txt > $W/$g.arm.log 2>&1
    for f in $((M-1)) $((F-1)); do
        want=$(grep "^$g $f " tests/suites/noods_games/ref_frames.txt | cut -d' ' -f3-)
        got=$(python3 - $W/${g}_f$f.ppm <<'PY'
import sys
d = open(sys.argv[1], 'rb').read().split(b'\n', 3)[3]
def fnv(ws):
    h = 2166136261
    for v in ws:
        for sh in (0, 8, 16, 24):
            h = ((h ^ ((v >> sh) & 0xFF)) * 16777619) & 0xFFFFFFFF
    return h
ws = [(d[i] >> 2) | (d[i+1] >> 2) << 6 | (d[i+2] >> 2) << 12 for i in range(0, len(d), 3)]
n = 256 * 192
print('top=%08x bottom=%08x' % (fnv(ws[:n]), fnv(ws[n:])))
PY
)
        [ "$got" = "$want" ] && echo "$g frame $f $got OK" || echo "$g frame $f got '$got' want '$want' DIFF"
    done
    grep '^noods' $W/$g.arm.log
done
