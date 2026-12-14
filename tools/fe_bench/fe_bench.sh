#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Host instructions and model cycles of the frontend's picture kernels (tools/fe_bench/fe_bench.c), as
# tools/bench/bench.sh does for the video kernels. Needs . "$NSPIRE_TOOLS".
set -eu
cd "$(dirname "$0")/../.."
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
make -s build/speed/arm926.so build/bench/fe_bench.elf
mark=$(arm-none-eabi-nm build/bench/fe_bench.elf | awk '$3 == "bench_mark" {print $1}')
out=build/bench/fe_plugin.out
tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/arm926.so,mark=$mark,out=$out,fill=118,write=6,word=6,writeback=60" -- \
    build/bench/fe_bench.elf > build/bench/fe_run.txt
python3 - "$out" build/bench/fe_run.txt <<'P'
import sys
rows = {l.split()[0]: l.split()[1:] for l in open(sys.argv[1]).read().split('pcs')[0].split('\n') if l.strip()}
insns, cyc = rows['frame_insns'], rows['frames']
names = [l.split()[1] for l in open(sys.argv[2]) if l.startswith('KERNEL')]
for i, n in enumerate(names):
    print('%-22s %10d insns %10d cycles' % (n, int(insns[3 * i]), int(cyc[3 * i])))
P
