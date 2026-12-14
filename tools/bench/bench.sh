#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Instruction counts of the video kernels from committed code (docs/BENCH.md "Kernels"):
#   tools/bench/bench.sh            run build/bench/bench.elf under qemu-arm -cpu arm926 and the ARM926 plugin,
#                                   print "name instructions cycles checksum"; compare with tools/bench/counts.txt
# Needs the ARM toolchain (. "$NSPIRE_TOOLS").
set -eu
cd "$(dirname "$0")/../.."
# the plugin-enabled qemu-arm: PT_QEMU (as tools/calc_speed/plugtest.h; make test's QEMU is the plain one)
QEMU=${PT_QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
make -s build/speed/arm926.so build/bench/bench.elf
mark=$(arm-none-eabi-nm build/bench/bench.elf | awk '$3 == "bench_mark" {print $1}')
out=build/bench/plugin.out
tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/arm926.so,mark=$mark,out=$out,fill=118,write=6,word=6,writeback=60" -- \
    build/bench/bench.elf > build/bench/run.txt
python3 - "$out" build/bench/run.txt <<'P'
import sys
rows = {l.split()[0]: l.split()[1:] for l in open(sys.argv[1]).read().split('pcs')[0].split('\n') if l.strip()}
insns, cyc = rows['frame_insns'], rows['frames']
names = [l.split() for l in open(sys.argv[2]) if l.startswith('KERNEL')]
for i, (_, n, h) in enumerate(names):          # frames 0, 3, 6...: the kernels (the others hold the printf and the clear)
    print('%-8s %10d %10d %s' % (n, int(insns[3 * i]), int(cyc[3 * i]), h))
P
