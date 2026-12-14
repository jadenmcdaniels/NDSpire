#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Instructions and model cycles per mixed sample of the SPU's mixers (Spu::runSampleNoods, the oracle,
# Spu::runSampleFast, and spu2's windows of 33 samples through Spu::runSample), by channel format and count: the spu_mix suite's `bench` probe (tests/suites/spu_mix) under
# qemu-arm and the ARM926 plugin, 1,000 samples per case between plugin marks. Needs . "$NSPIRE_TOOLS".
set -eu
cd "$(dirname "$0")/../.."
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
make -s build/speed/arm926.so build/tests/arm/spu_mix/spu_mix.elf
elf=build/tests/arm/spu_mix/spu_mix.elf
mark=$(arm-none-eabi-nm $elf | awk '$3 == "bench_mark" {print $1}')
out=build/bench/spu_plugin.out
mkdir -p build/bench
tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/arm926.so,mark=$mark,out=$out,fill=118,write=6,word=6,writeback=60" -- \
    $elf bench > build/bench/spu_run.txt
python3 - "$out" build/bench/spu_run.txt <<'P'
import sys
rows = {l.split()[0]: l.split()[1:] for l in open(sys.argv[1]).read().split('pcs')[0].split('\n') if l.strip()}
insns, cyc = rows['frame_insns'], rows['frames']
names = [l.split()[1:] for l in open(sys.argv[2]) if l.startswith('KERNEL')]
res = {}
for i, (n, mixer, count) in enumerate(names):
    res.setdefault(n, {})[mixer] = (int(insns[3 * i]) / int(count), int(cyc[3 * i]) / int(count))
print('%-12s %12s %12s %12s %12s %12s %12s' % ('case', 'noods ins', 'fast ins', 'win33 ins', 'noods cyc', 'fast cyc',
    'win33 cyc'))
for n, r in res.items():
    print('%-12s %12.1f %12.1f %12.1f %12.1f %12.1f %12.1f' % (n, r['noods'][0], r['fast'][0], r['win33'][0],
        r['noods'][1], r['fast'][1], r['win33'][1]))
P
