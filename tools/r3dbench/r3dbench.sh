#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/r3dbench/r3dbench.sh [fast] DUMP... : r3d's instructions per replayed 3D frame under the ARM926 plugin (see
# r3dbench.c). With "fast": the fast mode's (r3df) instructions per frame, cold then warm texture cache, per dump.
# ANNOTATE='sym ...' prints those functions' per-instruction counts (summed over the frames).
set -eu
cd "$(dirname "$0")/../.."
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
make -s build/speed/arm926.so build/r3dbench/r3dbench.elf
elf=build/r3dbench/r3dbench.elf
mark=$(arm-none-eabi-nm $elf | awk '$3 == "bench_mark" {print $1}')
out=build/r3dbench/plugin.out
tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/arm926.so,mark=$mark,out=$out,fill=118,write=6,word=6,writeback=60" -- $elf "$@" | tee build/r3dbench/run.txt
python3 - "$out" "$elf" <<'P'
import sys, subprocess, collections
txt = open(sys.argv[1]).read()
head, pcs = txt.split('pcs')
rows = {l.split()[0]: l.split()[1:] for l in head.split('\n') if l.strip()}
ins = [int(v) for v in rows['frame_insns']]
# marks: before and after each frame, so the intervals are frame, load, frame, load, ... (the last runs to exit)
print('instructions per replayed frame:', ' '.join(str(v) for v in ins[0::2]))
cyc = [int(v) for v in rows.get('frames', [])]
if cyc: print('model cycles per replayed frame:', ' '.join(str(v) for v in cyc[0::2]))
# per function (pc ranges from nm)
syms = []
for l in subprocess.run(['arm-none-eabi-nm', '-S', '--size-sort', sys.argv[2]], capture_output=True, text=True).stdout.split('\n'):
    p = l.split()
    if len(p) == 4 and p[2] in 'tTwW': syms.append((int(p[0], 16), int(p[1], 16), p[3]))
syms.sort()
import bisect
starts = [s[0] for s in syms]
acc = collections.Counter(); accc = collections.Counter()
for l in pcs.split('\n'):
    p = l.split()
    if len(p) != 3: continue
    pc, n, cy = int(p[0], 16), int(p[1]), int(p[2])
    k = bisect.bisect_right(starts, pc) - 1
    name = syms[k][2] if k >= 0 and pc < syms[k][0] + syms[k][1] else '?'
    acc[name] += n; accc[name] += cy
nf = max(1, (len(ins) + 1) // 2)   # functions: summed over the run, divided by the frames
print('%10s %10s  function (per replayed frame, whole run incl. untimed parts / frames)' % ('insns', 'cycles'))
for name, n in acc.most_common(25): print('%10d %10d  %s' % (n // nf, accc[name] // nf, name))
P
for s in ${ANNOTATE:-}; do
    arm-none-eabi-objdump -d --no-show-raw-insn --disassemble="$s" $elf | python3 -c '
import sys, re
txt = open(sys.argv[1]).read(); pcs = txt.split("pcs")[1]
counts = {}
for l in pcs.split("\n"):
    p = l.split()
    if len(p) == 3: counts[int(p[0], 16)] = int(p[1])
for l in sys.stdin:
    m = re.match(r"\s*([0-9a-f]+):\s*(.*)", l)
    if m: print("%9d  %s" % (counts.get(int(m.group(1), 16), 0), l.strip()))' $out
done
