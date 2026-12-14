#!/bin/bash
# Checked device-path model for NSMB World 1-1. Run from an Ndless environment.
set -euo pipefail
runner=$(realpath "$0")
repo=$(dirname "$(dirname "$(dirname "$runner")")")
if [ -z "${CAPMEM_IN:-}" ]; then exec "$repo/tools/capmem.sh" "$runner" "$@"; fi
if (( $# < 1 || $# > 3 )); then echo "usage: $0 NSMB.nds [auto|1..10] [MHz=396|432]" >&2; exit 2; fi
rom=$(realpath -e -- "$1")
every=${2:-auto}
mhz=${3:-432}
if [[ ! -r $rom || ! $every =~ ^(auto|[1-9]|10)$ || ! $mhz =~ ^(396|432)$ ]]; then
    echo "need a readable ROM, auto or a draw divisor 1..10 and a 396/432 MHz clock" >&2; exit 2
fi
if [ "$(od -An -j12 -N4 -tx1 -- "$rom" | tr -d '[:space:]')" != 41324445 ]; then
    echo "unsupported ROM: this World 1-1 gate expects New Super Mario Bros. A2DE" >&2; exit 2
fi
cd "$repo"
export TMPDIR="$PWD/build/tmp"
mkdir -p "$TMPDIR"
make -s -j"${JOBS:-2}" present-model
run="device-world-r$every-$mhz"
TIMINGS="$(<tools/speed/present_timings.txt)" NDS_PRESENT_WORLD=1 ENGINE=core SPLIT=0 NDS_BENCH_PREBUILT=1 CORE_ARMBIN=build/present-model/nds4nspire.elf \
    tools/speed/calc_speed.sh "$run" "$rom" 3700 3400 args=tools/speed/games/nsmb.keys state=3330 \
    r3d=fast shown=top render="$every" slices=1 jit=1 geomskip=1 spusilent=1 out565=1 sram=2 lcd=device devicehz="$mhz"
