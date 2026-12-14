#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The guest-context profile of one scene (dec05, lane cpuprof; tools/calc_speed/arm926.c "ctx"):
#   tools/cpu/cpu_ctx_run.sh LABEL ROM FRAMES MEASURE [calc_speed.sh's harness arguments...]
# Two runs of tools/speed/calc_speed.sh with the same binary and arguments (ENGINE=core, NDS_BENCH_PREBUILT=1,
# CORE_ARMBIN / TIMINGS / FUNCS from the environment as for calc_speed.sh; fsplit=6000000 is added when TIMINGS has
# no fsplit):
#   LABEL-pre  the plain run: its symbols.txt (the arenas' addresses) and its jitmap (every live block);
#   LABEL      the same with the plugin's ctx arguments: model.out.ctx beside the usual files.
# The heap is a static array and the runs are deterministic, so the second run's blocks sit where the first's did;
# the script checks it (the two jit.map files must be equal) and that the two runs counted the same instructions.
# PRE=keep reuses an existing LABEL-pre (same binary, same arguments: your responsibility); PRELABEL=OTHER takes
# OTHER-pre instead (what-if runs of one scene: TIMINGS="...,isize=4194304" changes the model, not the program).
# Then tools/speed/split_report.sh LABEL and tools/cpu/cpu_ctx.py RUN print the tables.
set -euo pipefail
cd "$(dirname "$0")/../.."
LABEL=$1; shift
B=build/speed-arm/runs
ARMBIN=${CORE_ARMBIN:-build/arm-qemu/nds4nspire.elf}
TIMINGS=${TIMINGS:-$(cat tools/speed/present_timings.txt)}
case "$TIMINGS" in *fsplit=*) ;; *) TIMINGS="$TIMINGS,fsplit=6000000";; esac
export ENGINE=core NDS_BENCH_PREBUILT=1 CORE_ARMBIN=$ARMBIN
mkdir -p build/tmp
PREL=${PRELABEL:-$LABEL}-pre
if [ -z "${PRELABEL:-}" ] && { [ "${PRE:-}" != keep ] || [ ! -s "$B/$PREL/jit.map" ]; }; then
    TIMINGS="$TIMINGS" tools/speed/calc_speed.sh "$PREL" "$@" jitmap="$B/$PREL/jit.map" > "build/tmp/$PREL.log" 2>&1 ||
        { tail -5 "build/tmp/$PREL.log"; exit 1; }
fi
[ -s "$B/$PREL/jit.map" ] || { echo "no $B/$PREL/jit.map (jit=1 among the arguments?)" >&2; exit 1; }
sym() { arm-none-eabi-nm "$ARMBIN" | awk -v s="$1" '$3 == s {print $1}'; }
probe=$(sym jit_drv_slice_c); irqfn=$(sym _Z16blk_on_interruptP4Corei)
[ -n "$probe" ] && [ -n "$irqfn" ] || { echo "no jit_drv_slice_c / blk_on_interrupt in $ARMBIN" >&2; exit 1; }
offs=$(tools/cpu/cpuprof_offsets.sh)
ctx="ctxsyms=$B/$PREL/symbols.txt,ctxmap=$B/$PREL/jit.map,ctxprobe=$probe,ctxirqfn=$irqfn,$offs"
# (dec05 irq: the interrupt entry's other caller, where the binary has it: interp_g_irq_fast, an entry in place at an
# HLE return or a running CPU's interrupt event served without the task's function)
irq2=$(sym interp_g_irq_fast)
[ -n "$irq2" ] && ctx="$ctx,ctxirqfn2=$irq2"
TIMINGS="$TIMINGS,$ctx" tools/speed/calc_speed.sh "$LABEL" "$@" jitmap="$B/$LABEL/jit.map" > "build/tmp/$LABEL.log" 2>&1 ||
    { tail -5 "build/tmp/$LABEL.log"; exit 1; }
tail -2 "build/tmp/$LABEL.log"
cmp "$B/$PREL/jit.map" "$B/$LABEL/jit.map" || { echo "the two runs' block maps differ: not deterministic" >&2; exit 1; }
# The totals are not equal to the last instruction: the two runs' argument and environment strings differ in length,
# which moves the stack (a few hundred instructions of argument parsing, and the stack's cache lines: FINDINGS "model
# ms move with memory layout"). More than 0.01% of instructions apart is another program: stop.
a=$(sed -n 2p "$B/$PREL/model.out"); b=$(sed -n 2p "$B/$LABEL/model.out")
echo "block maps equal. plain: $a"; echo "                  ctx: $b"
python3 -c 'import sys
a, b = sys.argv[1].split(), sys.argv[2].split()
ia, ib, ca, cb = int(a[3]), int(b[3]), int(a[1]), int(b[1])
print("instructions %+d (%+.4f%%), cycles %+.3f%%" % (ib - ia, 100.0 * (ib - ia) / ia, 100.0 * (cb - ca) / ca))
sys.exit(abs(ib - ia) > ia / 10000)' "$a" "$b" || exit 1
head -1 "$B/$LABEL/model.out.ctx"
tools/speed/split_report.sh "$B/$LABEL" "${FUNCS:-60}" > /dev/null
echo "tables: python3 tools/cpu/cpu_ctx.py $B/$LABEL"
