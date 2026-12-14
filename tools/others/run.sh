#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The model runs of lane `others` (dec05): one scene of tools/speed/games.txt on the 396 MHz cache model, every frame
# drawn, top screen, SRAM level 2, the present-model ELF (notes/dec05-others.md has the tables made from them).
#   tools/others/run.sh KIND LABEL SCENE [extra harness args...]
#     KIND   plain  tools/speed/calc_speed.sh (FUNCS=250; TIMINGS = present_timings + fsplit + pages, dlines, causes)
#            ctx    tools/cpu/cpu_ctx_run.sh (LABEL-pre and LABEL; the guest-context profile, same TIMINGS)
#            wi     a what-if run of the ctx kind on PRELABEL's block map: XT=,isize=4194304 (no fetch misses),
#                   ,dsize=4194304 (no data misses), both (none); never a measurement of the calculator
#     SCENE  mkds | nsmb | plat (Twinleaf) | door (the house route)
#   env: TMODE=def (gxfast=0 spusilent=1, the shipped defaults; default) | fast (gxfast=2 spusilent=2)
#        FSPLIT=N (the plugin's heavy / light split; default per scene: mkds 17500000, nsmb 6000000, plat/door 6000000)
#        XT=",k=v..." more plugin TIMINGS; PRELABEL for KIND wi; ARMBIN (default build/present-model/nds4nspire.elf)
# Output: build/speed-arm/runs/LABEL (report.txt, lcd-report.txt, model.out, heavy/ light/ reports), log in
# build/tmp/LABEL.log; prints the pacer line and the lcd report.
set -euo pipefail
{ # (read whole before it runs: editing the script cannot change runs under way)
cd "$(dirname "$0")/../.."
. "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
export TMPDIR=$PWD/build/tmp
mkdir -p "$TMPDIR"
KIND=$1; L=$2; S=$3; shift 3
G=${ROMS:-$(tools/romdir.sh)}/games
case $S in
  plat) ROM=$G/platinum.nds; F="19360 19060"; A="args=tools/speed/games/platinum.keys state=19049"; FS=6000000;;
  door) ROM=$G/platinum.nds; F="20050 19550"; A="args=tools/speed/games/plat-door.keys state=19540"; FS=6000000;;
  nsmb) ROM=$G/nsmb.nds; F="3700 3400"; A="args=tools/speed/games/nsmb.keys state=3390"; FS=6000000;;
  mkds) ROM=$G/mkds.nds; F="2460 2160"; A="args=tools/speed/games/mkds.keys state=2150"; FS=17500000;;
  *) echo "scene: mkds nsmb plat door" >&2; exit 1;;
esac
case ${TMODE:-def} in
  def) T="gxfast=0 spusilent=1";;
  fast) T="gxfast=2 spusilent=2";;
  *) echo "TMODE: def | fast" >&2; exit 1;;
esac
FS=${FSPLIT:-$FS}
export FUNCS=${FUNCS:-250} ENGINE=core NDS_BENCH_PREBUILT=1 CORE_ARMBIN=${ARMBIN:-build/present-model/nds4nspire.elf}
export TIMINGS="$(cat tools/speed/present_timings.txt),fsplit=$FS,pages=1,dlines=1,causes=1${XT:-}"
TAIL="r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 $T out565=1 sram=2 lcd=device devicehz=396"
case $KIND in
  plain)
    # shellcheck disable=SC2086
    tools/speed/calc_speed.sh "$L" "$ROM" $F $A $TAIL "$@" > "build/tmp/$L.log" 2>&1 || { tail -5 "build/tmp/$L.log"; exit 1; }
    tools/speed/split_report.sh "build/speed-arm/runs/$L" "$FUNCS" > /dev/null
    grep -E "PC pacer matched|delivered=" "build/tmp/$L.log" | head -3 || true;;
  ctx)
    # shellcheck disable=SC2086
    tools/cpu/cpu_ctx_run.sh "$L" "$ROM" $F $A $TAIL "$@";;
  wi)
    [ -n "${PRELABEL:-}" ] || { echo "KIND wi needs PRELABEL (the ctx run whose -pre run holds the block map)" >&2; exit 1; }
    # (cpu_ctx_run.sh stops when the what-if run's instructions differ from the plain run's by more than 0.01%: with
    # lcd=device the frontend's pacing follows the model's cycles, so a what-if run executes a few more or fewer
    # frontend instructions; NSMB's isize run: -0.02%. The tables are still made; the difference is printed.)
    # shellcheck disable=SC2086
    PRELABEL=$PRELABEL tools/cpu/cpu_ctx_run.sh "$L" "$ROM" $F $A $TAIL "$@" || echo "(cpu_ctx_run.sh's check failed: see above)"
    tools/speed/split_report.sh "build/speed-arm/runs/$L" "$FUNCS" > /dev/null;;
  *) echo "KIND: plain | ctx | wi" >&2; exit 1;;
esac
cat "build/speed-arm/runs/$L/lcd-report.txt" 2>/dev/null || true
exit
}
