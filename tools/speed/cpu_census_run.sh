#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The CPU census's runs (perf/cpu-census; tools/speed/cpu_census.py reads them):
#   tools/speed/cpu_census_run.sh LABEL SCENE "PRE_END PRE_MEASURE" [harness args...]
# env: as tools/calib/run.sh (ARMBIN, CORE_PCBIN, ROM_NDZ, CHECKPOINT, AUDIO, MHZ, RENDER, PROFCLOCK, TIM, XT).
#  1. LABEL-pre: a few frames of the same scene from the same state (tools/calib/run.sh with CALIB_FRAMES): the JIT
#     arenas' addresses (its symbols.txt; the heap is a static array, so the full run's arenas sit at the same place:
#     checked below on the "jit: on:" line);
#  2. LABEL-pre/rtag.txt: the plugin's inclusive tags (tools/calc_speed/arm926.c rtag=): every memory stub copy of the
#     ARM9 arena (stub9_* / stub7_* / stub_ioblk: the guest address in r0), the C memory path jit_c_mem (r1; nested
#     inside a stub's tag when a stub called it), the I/O thunks' stubs stub_io / stub_io_x (r0 = the register's
#     function); a tag ends at the next instruction in a block area (jit9_code.., jit7_code..) or at stub_slow_exit
#     (the slice's exit: the dispatcher's work is not the access's);
#  3. LABEL: the scene with causes=1,dlines=1,pages=1,fsplit=6000000,wcauses=1,rtag=..., memlog=1 and jitmap=.
set -euo pipefail
cd "$(dirname "$0")/../.."
L=$1; S=$2; PRE=$3; shift 3
R=build/speed-arm/runs
ELF=${ARMBIN:-build/calib-model/nds4nspire.elf}
# (the pre-run's own checks may fail: a window this short can end where the PC reference, run from boot, differs from
# the checkpoint's run (MKDS: tools/speed/present_report.py's delivered pixels); only its arenas are used)
CALIB_FRAMES=$PRE tools/calib/run.sh "$L-pre" "$S" memlog=1 "$@" > /dev/null || true
grep -q ' jit9_code$' "$R/$L-pre/symbols.txt" || { echo "no arenas in $R/$L-pre/symbols.txt" >&2; exit 1; }
python3 - "$R/$L-pre/symbols.txt" "$ELF" > "$R/$L-pre/rtag.txt" <<'EOF'
import re, subprocess, sys
sy = {}
for l in open(sys.argv[1]):
    p = l.split()
    if len(p) >= 3 and re.fullmatch(r'[0-9a-f]{8}', p[0]):
        sy.setdefault(p[2], []).append(int(p[0], 16))
def last(n):   # the arena copy (jit_syms.py appends it after the ELF's own)
    return max(sy[n])
for n in sorted(sy):
    if re.fullmatch(r'stub9_(ld|lds|st)(32|16|8)|stub9_blk[rw]u?', n):
        print('a %x 0 0' % last(n))
    elif re.fullmatch(r'stub7_(ld|lds|st)(32|16|8)|stub7_blk[rw]u?|stub7_cw(32|16|8|blk)', n):
        print('a %x 0 1' % last(n))
    elif n == 'stub_ioblk':
        print('a %x 0 2' % last(n))
    elif n in ('stub_io', 'stub_io_x'):
        print('f %x 0' % last(n))
    elif n == 'stub_slow_exit':
        print('x %x' % last(n))
elf = subprocess.run(['arm-none-eabi-nm', sys.argv[2]], capture_output=True, text=True).stdout
for l in elf.split('\n'):
    p = l.split()
    if len(p) == 3 and p[2] == 'jit_c_mem':
        print('a %s 1 2' % p[0])
for c in ('9', '7'):
    print('e %x %x' % (last('jit%s_code' % c), last('heap_after_jit' + c)))
EOF
# (MKDS key on: calc_speed.sh's pixel check against a PC run from boot stops at frame 2160 since fix/touch moved its
# race from boot, DEVNOTES "Integration r5"; the model's own outputs are complete, so a failed check only warns)
XT="${XT:-},causes=1,dlines=1,pages=1,fsplit=6000000,wcauses=1,rtag=$PWD/$R/$L-pre/rtag.txt" \
    tools/calib/run.sh "$L" "$S" memlog=1 jitmap="$PWD/$R/$L/jit.map" "$@" ||
    echo "warning: tools/calib/run.sh $L failed a check (its output above); the model's outputs are used" >&2
[ -s "$R/$L/model.out.wcauses" ] || { echo "no $R/$L/model.out.wcauses" >&2; exit 1; }
a=$(grep '^jit: on:' "$R/$L-pre/run.txt"); b=$(grep '^jit: on:' "$R/$L/run.txt")
[ "$a" = "$b" ] || { echo "the arenas moved between the pre-run and the run: $a / $b" >&2; exit 1; }
echo "census run: $R/$L (python3 tools/speed/cpu_census.py $R/$L)"
