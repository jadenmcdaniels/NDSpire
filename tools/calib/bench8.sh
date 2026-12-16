#!/bin/bash
if [ -z "${CAPMEM_IN:-}" ]; then d=$(cd "$(dirname "$0")" && pwd); exec "$d/../capmem.sh" "$0" "$@"; fi
# usage: tools/calib/bench8.sh PREFIX BIN_DIR PLUGIN: the Part 107 cells l1 p1 n1 m1 at corepads 0 and 460 (4 qemu at a time),
# runs PREFIX{l,p,n,m}1{000,460} under build/speed-arm/runs; logs in build/tmp/<run>.log. MKDS exits 1 on the known frame 2160 PC mismatch.
set -u
cd "$(dirname "$0")/../.."
command -v arm-none-eabi-gcc >/dev/null || . "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"; export TMPDIR=$PWD/build/tmp; ulimit -f 4194304
P=$1 BIN=$2 PLG=$3
run_c() { AUDIO=1 MHZ=396 RENDER=1 PROFCLOCK=0 TIM=tools/calib/stream_timings.txt ROM_NDZ="$1" CHECKPOINT="$2" ARMBIN=$BIN/nds4nspire.elf CORE_PCBIN=$BIN/headless CORE_PLUGIN=$PLG tools/calib/run.sh "$3" "$4" sndhle=3 corepad="$5" > build/tmp/$3.log 2>&1; echo "$3 exit=$?"; }
N=$PWD/build/ndz-usb; K=$PWD/build/ckpt
for pad in 000 460; do
  c=$((10#$pad))
  run_c $N/platinum.ndz $K/on-l.state ${P}l1$pad walk-long $c &
  run_c $N/platinum.ndz $K/on-p.state ${P}p1$pad plat $c &
  run_c $N/nsmb.ndz $K/on-n.state ${P}n1$pad nsmb $c &
  run_c $N/mkds.ndz $K/on-m.state ${P}m1$pad mkds $c &
  wait
done
