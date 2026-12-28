#!/bin/bash
set -eo pipefail
cd "$(dirname "$0")/.."
if [ -z "${CAPMEM_IN:-}" ]; then exec tools/capmem.sh "$0" "$@"; fi
command -v arm-none-eabi-gcc >/dev/null || . "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
export TMPDIR="$PWD/build/tmp"
mkdir -p "$TMPDIR"
out=$(mktemp -d build/tmp/viewcache.XXXXXX)
qemu=${QEMU:-qemu-arm}
r=src/video/r3d
flags=(-O3 -std=gnu11 -fno-strict-aliasing -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$r" -Isrc/fe -Isrc/common)
arm=(-marm -march=armv5te -mtune=arm926ej-s -fomit-frame-pointer -U__INT32_TYPE__ -D__INT32_TYPE__=int
     -U__UINT32_TYPE__ '-D__UINT32_TYPE__=unsigned int' tools/speed/newlib_shim.c -specs=rdimon.specs)
pool=(-DV35_POOL -DV35_VIDEO_POOL -DNO_THREADS tests/v35_pool.c)
view=(-DV35_LIVE -DV35_VERIFY tests/v35_view.c "$r"/{r3df_tex,r3df_lcd,v35_codec,r3df_span,r3d_tables,r3d_raster}.c "$r"/r3dx_*.c)
gcc "${flags[@]}" "${pool[@]}" -o "$out/pool"
"$out/pool"
arm-none-eabi-gcc "${arm[@]}" "${flags[@]}" "${pool[@]}" -o "$out/pool.elf"
"$qemu" -cpu arm926 "$out/pool.elf"
gcc "${flags[@]}" "${view[@]}" -o "$out/view"
"$out/view"
arm-none-eabi-gcc "${arm[@]}" "${flags[@]}" "${view[@]}" "$r"/r3df*arm.S "$r"/r3dx_*_arm.S -o "$out/view.elf"
"$qemu" -cpu arm926 "$out/view.elf"
