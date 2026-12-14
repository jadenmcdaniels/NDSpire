#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/geombench/geombench.sh DUMP... : the geometry engine on dumped GX call streams (GEOM_DUMP=FROM:N:PATH in the
# GEOM=check build; see geombench.cpp). Per dump: the oracle replay (plain qemu-arm), then Gpu3D's replay under the
# ARM926 plugin; the swap lists, the register reads and the final state file are compared. Prints the engine's
# instructions, model cycles (ms at 396 MHz) and I/D misses per replayed swap: the functions of the geom bucket
# plus the helpers they call (memcpy/memset, the division helpers), not the replay loop. FUNCS=N: N busiest functions.
# ANNOTATE='mangled_sym ...' prints those functions' per-instruction counts (summed over the swaps).
# geom2: SKIP='3 0 x' also replays with the geometry skip (geombench.cpp skipN/skipx: a frame in N built, none, every
# one built afterwards from the recording), under the plugin, each checked against the oracle's swaps and reads.
set -eu
command -v arm-none-eabi-nm >/dev/null || . "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
cd "$(dirname "$0")/../.."
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
QEMU0=${QEMU0:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm}
make -s build/speed/arm926.so build/geombench/geombench.elf
elf=build/geombench/geombench.elf
mark=$(arm-none-eabi-nm $elf | awk '$3 == "bench_mark" {print $1}')
st=0
fastmode=fast; [ "${GEOM_SKIM:-1}" = 0 ] && fastmode=noskim   # dec05-geom: GEOM_SKIM=0 replays without the skim
for d in "$@"; do
    res=build/geombench/$(basename "$d").res
    out=build/geombench/$(basename "$d").plugin
    "$QEMU0" -cpu arm926 $elf ref "$d" "$res"
    tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/arm926.so,mark=$mark,out=$out,fill=118,write=6,word=6,writeback=60" -- $elf $fastmode "$d" "$res"
    if cmp -s "$res.ref" "$res.fast"; then echo "$d: swap lists, reads and state file identical to the oracle"
    else echo "$d: DIFFERS from the oracle ($res.ref vs $res.fast)"; st=1; fi
    for k in fast ${SKIP:-}; do
    [ $k = fast ] || { m=skip$k; out=build/geombench/$(basename "$d").$m.plugin
        tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "build/speed/arm926.so,mark=$mark,out=$out,fill=118,write=6,word=6,writeback=60" -- $elf $m "$d" "$res" || st=1; }
    python3 - "$out" "$elf" <<'P'
import sys, subprocess, collections, bisect, os, re
txt = open(sys.argv[1]).read()
head, pcs = txt.split('pcs')
rows = {l.split()[0]: l.split()[1:] for l in head.split('\n') if l.strip()}
ins = [int(v) for v in rows['frame_insns']][0::2]
nf = max(1, len([v for v in ins if v > 1000]))
syms = []
for l in subprocess.run(['arm-none-eabi-nm', '-S', '-C', '--size-sort', sys.argv[2]], capture_output=True, text=True).stdout.split('\n'):
    p = l.split(None, 3)
    if len(p) == 4 and p[2] in 'tTwW': syms.append((int(p[0], 16), int(p[1], 16), p[3]))
syms.sort()
starts = [s[0] for s in syms]
acc = collections.Counter(); accc = collections.Counter(); acci = collections.Counter(); accd = collections.Counter()
misses = {}
mf = sys.argv[1] + '.misses'
for l in pcs.split('\n'):
    p = l.split()
    if len(p) < 3: continue
    pc, n, cy = int(p[0], 16), int(p[1]), int(p[2])
    k = bisect.bisect_right(starts, pc) - 1
    name = syms[k][2] if k >= 0 and pc < syms[k][0] + syms[k][1] else '?'
    acc[name] += n; accc[name] += cy
engine = re.compile(r'^(geom_|gx_)|Gpu3D::|^Vertex::|^Matrix::|^Vector::|^Recip|^udiv|^ExactDiv|^(memcpy|memset|memmove)$|^__(aeabi_.*div|u?div|u?mod|udivmoddi4|divmoddi4)')
eng = [k for k in acc if engine.search(k)]
ti = sum(acc[k] for k in eng) // nf; tc = sum(accc[k] for k in eng) // nf
print('engine per replayed swap: %d instructions, %d model cycles = %.2f ms (CPI %.2f); %d swaps' % (ti, tc, tc / 396e3, tc / max(1, ti), nf))
print('timed spans incl. the replay loop: %s' % ' '.join(str(v) for v in ins))
print('%10s %10s  function (per replayed swap)' % ('insns', 'cycles'))
for name, n in acc.most_common(int(os.environ.get('FUNCS', '25'))): print('%10d %10d  %s' % (n // nf, accc[name] // nf, name))
P
    done
    for s in ${ANNOTATE:-}; do
        arm-none-eabi-objdump -d --no-show-raw-insn --disassemble="$s" $elf | python3 -c '
import sys, re
txt = open(sys.argv[1]).read(); pcs = txt.split("pcs")[1]
counts = {}
for l in pcs.split("\n"):
    p = l.split()
    if len(p) >= 3: counts[int(p[0], 16)] = (int(p[1]), int(p[2]))
for l in sys.stdin:
    m = re.match(r"\s*([0-9a-f]+):\s*(.*)", l)
    if m:
        c = counts.get(int(m.group(1), 16), (0, 0)); print("%9d %9d  %s" % (c[0], c[1], l.strip()))' $out
    done
done
exit $st
