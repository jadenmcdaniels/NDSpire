#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/geom/skimcmp.sh DUMP... : dec05-geom, the skim on against the skim off on dumped GX call streams (skimcmp.cpp):
# every read's value and the whole state file after every swap (EVERY=N: after every Nth call too; RUNS=N: the
# GXFIFO runs' length). Round 2: LAZY=1 the lazy path on against off, FAST=1 in the fast timing, IE=1 with the GXFIFO
# interrupt enabled, READS=1 every register read after every call (skimcmp.cpp). geom-eager: DIRECT=1 the fast
# timing's direct loop against the ring path (every call's side effects and FIFO state too; DIRECT=2 the skim on the
# direct engine only). Host build (ARM=1: the ARM build under qemu-arm); exit status 1 on any difference.
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build/geomprobe
gcc -O2 -c -Isrc/noods src/prof/prof.c -o build/geomprobe/prof.o
g++ -O2 -std=c++11 -w -DGEOM_STANDALONE=1 -DGEOM_FXLOG=1 -DLOG_LEVEL=0 -Isrc/noods tools/geom/skimcmp.cpp src/noods/core/gpu/gpu_3d.cpp \
    src/noods/core/gpu/exact_div.cpp build/geomprobe/prof.o -o build/geomprobe/skimcmp
run=(build/geomprobe/skimcmp)
if [ -n "${ARM:-}" ]; then   # (geom-eager: ARM=1, the ARM build under qemu-arm -cpu arm926: WRITERUN_ASM's passes; needs make arm-qemu)
    . "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
    F="-marm -march=armv5te -mtune=arm926ej-s -O3 -fomit-frame-pointer -fno-strict-aliasing -ffunction-sections -fdata-sections"
    arm-none-eabi-gcc $F -c -DCS_NO_SWITCH -Isrc/noods src/prof/prof.c -o build/geomprobe/prof-arm.o
    # (int32_t as int, as mk/arm-qemu.mk: the kernels name the C++ functions by their mangled names)
    arm-none-eabi-g++ $F -U__INT32_TYPE__ -D__INT32_TYPE__=int -U__UINT32_TYPE__ '-D__UINT32_TYPE__=unsigned int' -std=gnu++17 -w -DGEOM_STANDALONE=1 -DGEOM_FXLOG=1 -DLOG_LEVEL=0 -Isrc/noods tools/geom/skimcmp.cpp \
        src/noods/core/gpu/gpu_3d.cpp src/noods/core/gpu/exact_div.cpp src/video/geom/geom_core_arm.S src/video/geom/geom_arm.cpp build/geomprobe/prof-arm.o build/arm-qemu/shim/newlib_shim.o \
        build/arm-qemu/shim/atomic_shim.o build/arm-qemu/shim/arena_shim.o -specs=rdimon.specs -Wl,--gc-sections \
        -Wl,--wrap=time,--wrap=localtime,--wrap=_sbrk -o build/geomprobe/skimcmp-arm.elf
    run=("${QEMU:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm}" -cpu arm926 build/geomprobe/skimcmp-arm.elf)
fi
st=0
opts=(); for o in LAZY FAST READS DIRECT IE EVERY RUNS KINDS; do [ -n "${!o:-}" ] && opts+=("$o=${!o}"); done
for d in "$@"; do "${run[@]}" "$d" "${opts[@]}" || st=1; done
exit $st
