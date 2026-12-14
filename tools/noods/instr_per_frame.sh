#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Host ARM instructions per DS frame of the arm-qemu build under the ARM926 plugin (WI-2's stand-in for WI-3's
# bench harness): tools/noods/instr_per_frame.sh NAME ROM FRAMES MEASURE ARGSFILE
#   ARGSFILE: harness arguments (keys=..., loadstate=...); measure= and quiet=1 are added. Frames MEASURE..FRAMES-1
#   are timed (the plugin counts from the first timing_frame_mark call). Prints the mean of the plugin's frame_insns.
set -u
cd "$(dirname "$0")/../.."
. "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
NAME=$1; ROM=$2; FRAMES=$3; MEASURE=$4; AF=$5
ELF=build/arm-qemu/nds4nspire.elf
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
OUT=build/speed/$NAME; mkdir -p "$OUT"
cp "$AF" "$OUT/args.txt"; printf 'measure=%s\nquiet=1\n' "$MEASURE" >> "$OUT/args.txt"
MARK=$(arm-none-eabi-nm "$ELF" | awk '$3 == "timing_frame_mark" {print $1}')
tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/arm926.so,mark=$MARK,out=$OUT/model.out,fill=118,write=6,word=6,writeback=60" -- \
    "$ELF" "$ROM" "$FRAMES" args="$OUT/args.txt" > "$OUT/run.txt" 2>&1
grep -h '^done\|^noods' "$OUT/run.txt"
python3 - "$OUT/model.out" <<'PY'
import sys
for l in open(sys.argv[1]):
    p = l.split()
    if p and p[0] == 'frame_insns':
        v = list(map(int, p[1:]))
        print('frames %d  host instructions per frame: mean %d  (min %d max %d)' % (len(v), sum(v) // len(v), min(v), max(v)))
PY
