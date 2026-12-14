#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Instruction counts of the g2d kernels and whole g2d lines (tools/bench/g2d_bench.c) under qemu-arm -cpu arm926
# and the ARM926 plugin: "name instructions cycles instructions-per-pixel checksum" (49,152 px per item).
set -eu
cd "$(dirname "$0")/../.."
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
make -s build/speed/arm926.so build/bench/g2d_bench.elf
mark=$(arm-none-eabi-nm build/bench/g2d_bench.elf | awk '$3 == "bench_mark" {print $1}')
out=build/bench/g2d_plugin.out
tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/arm926.so,mark=$mark,out=$out,fill=118,write=6,word=6,writeback=60" -- \
    build/bench/g2d_bench.elf > build/bench/g2d_run.txt
python3 - "$out" build/bench/g2d_run.txt <<'P'
import sys
rows = {l.split()[0]: l.split()[1:] for l in open(sys.argv[1]).read().split('pcs')[0].split('\n') if l.strip()}
insns, cyc = rows['frame_insns'], rows['frames']
names = [l.split() for l in open(sys.argv[2]) if l.startswith('KERNEL')]
for i, (_, n, h) in enumerate(names):
    print('%-8s %10d %10d %6.2f %s' % (n, int(insns[3 * i]), int(cyc[3 * i]), int(insns[3 * i]) / 49152.0, h))
P
