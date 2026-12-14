#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# dec12-calib: one model run in the calculator's own time buckets (the logger's, src/prof), for the calibration against
# the calculator logs (FINDINGS Part 49, tools/calib/buckets.py).
#   tools/calib/run.sh LABEL SCENE
#     SCENE  nsmb (World 1-1, frames 3400-3699 from state 3390) | plat (Twinleaf, 19060-19359 from 19049) | mkds | door
#            walk (Twinleaf pond, see tools/calib/walk.py) | walk-long (Twinleaf pond to north junction)
#   env: MHZ=396|432 (devicehz; default 432), RENDER=1..10|auto (default 1: every frame drawn), TIM=hw|present|FILE
#        AUDIO=1 enables the real ARM7 and SPU, and drains the core PCM ring.
#        (default hw: tools/speed/hw_timings.txt), XT=",k=v..." more plugin arguments (clockcost=, tlbsdram=, lcdperiod=,
#        lcdbusy=, fill=...: the later value wins), ARMBIN (default build/present-model/nds4nspire.elf), FUNCS (30)
#        ROM_NDZ=FILE selects an existing single-file NDZ fixture with the embedded save DB.
#        ROM_MODE=stream|ram (default stream), CACHE_KIB=2304, PROFCLOCK=1|2 (detailed|gameplay) or 0 (logger-off:
#        the calculator's default logger, no buckets; each pbucket line has the frame's cycles in its cpu column).
#        CHECKPOINT=FILE reuses a checkpoint at the scene's normal state frame. CALIB_FRAMES="END MEASURE" replaces the
#        scene's frames (tools/speed/cpu_census_run.sh's short pre-run).
# Per-frame time buckets ("pbucket" lines in run.txt) use the model clock. The rest is
# tools/others/run.sh's plain kind: r3d=fast shown=top slices=1 jit=1 geomskip=1 spusilent=1 out565=1 sram=2
# lcd=device, loose timing by default (core.cpp nds_loose). Output: build/speed-arm/runs/LABEL, log build/tmp/LABEL.log.
set -euo pipefail
{
cd "$(dirname "$0")/../.."
. "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
export TMPDIR=$PWD/build/tmp
mkdir -p "$TMPDIR"
L=$1; S=$2; shift 2
G=${ROMS:-$(tools/romdir.sh)}/games
case $S in
  walk) ROM=$G/platinum.nds; F="19460 19091"; A="args=tools/speed/games/plat-walk.keys state=19049";;
  walk-long) ROM=$G/platinum.nds; F="20308 19123"; A="args=tools/speed/games/plat-walk-long.keys state=19049";;
  plat) ROM=$G/platinum.nds; F="19360 19060"; A="args=tools/speed/games/platinum.keys state=19049";;
  door) ROM=$G/platinum.nds; F="20050 19550"; A="args=tools/speed/games/plat-door.keys state=19540";;
  nsmb) ROM=$G/nsmb.nds; F="3700 3400"; A="args=tools/speed/games/nsmb.keys state=3390";;
  mkds) ROM=$G/mkds.nds; F="2460 2160"; A="args=tools/speed/games/mkds.keys state=2150";;
  *) echo "scene: nsmb plat walk walk-long mkds door" >&2; exit 1;;
esac
F=${CALIB_FRAMES:-$F}   # (perf/cpu-census) "END MEASURE" instead of the scene's: a short run from the same state
case ${TIM:-hw} in
  hw) T=$(cat tools/speed/hw_timings.txt);;
  present) T=$(cat tools/speed/present_timings.txt);;
  *) T=$(cat "$TIM");;
esac
export FUNCS=${FUNCS:-30} ENGINE=core NDS_BENCH_PREBUILT=1
rom_args=()
if [ -n "${ROM_NDZ:-}" ]; then
  [ -r "$ROM_NDZ" ] || { echo "NDZ fixture is unreadable: $ROM_NDZ" >&2; exit 1; }
  ROM=$ROM_NDZ
  export NDS_BENCH_NDZ=1
  export CORE_ARMBIN=${ARMBIN:-build/calib-model/nds4nspire.elf}
  export CORE_PCBIN=${CORE_PCBIN:-build/calib-model/headless}
  case ${ROM_MODE:-stream} in
    stream) rom_args+=(rom=stream);;
    ram) ;;
    *) echo "ROM_MODE must be stream or ram" >&2; exit 1;;
  esac
  rom_args+=("cache=${CACHE_KIB:-2304}")
  profclock=${PROFCLOCK:-2}
else
  export CORE_ARMBIN=${ARMBIN:-build/present-model/nds4nspire.elf}
  profclock=${PROFCLOCK:-1}
fi
case $profclock in
  0|1|2) ;;
  *) echo "PROFCLOCK must be 0 (logger off), 1 (detailed) or 2 (gameplay)" >&2; exit 1;;
esac
export TIMINGS="$T${XT:-}" NDS_BENCH_CHECKPOINT=${CHECKPOINT:-}
case ${AUDIO:-0} in
  0) SOUND=spusilent=1 ;;
  1) SOUND="spusilent=0 audio=1" ;;
  *) echo "AUDIO must be 0 or 1" >&2; exit 1 ;;
esac
TAIL="r3d=fast shown=top render=${RENDER:-1} slices=1 jit=1 geomskip=1 $SOUND out565=1 sram=2 lcd=device devicehz=${MHZ:-432} profclock=$profclock"
# shellcheck disable=SC2086
tools/speed/calc_speed.sh "$L" "$ROM" $F $A $TAIL "${rom_args[@]}" "$@" > "build/tmp/$L.log" 2>&1 || { tail -5 "build/tmp/$L.log"; exit 1; }
grep -E "delivered=" "build/tmp/$L.log" | head -2 || true
exit
}
