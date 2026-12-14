#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Builds the fe_api runner with the ROM-miss model (tools/speed/rom_miss.c) for a cache of KB kilobytes and runs it:
#   tools/speed/core_rom_miss.sh KB ROM FRAMES [runner args...]     (prints "rom_misses N cache_kb KB reads R ms M")
# The model counts 32 KB pages, LRU; each miss is 9.5 ms on the calculator. Output: build/rommiss-KB/.
set -eu
cd "$(dirname "$0")/../.."
KB=$1; ROM=$2; FRAMES=$3; shift 3
make -s BUILD=build/rommiss-$KB arm-qemu CORE_SRCS="${CORE_SRCS:-src/core_stub/core_stub.c} tools/speed/rom_miss.c" \
    INCLUDES="-Isrc/fe -Isrc/common -DROM_CACHE_KB=$KB" \
    ARM_LDFLAGS="-marm -march=armv5te -mtune=arm926ej-s -specs=rdimon.specs -Wl,--gc-sections -Wl,--wrap=time,--wrap=localtime,--wrap=_sbrk -Wl,--wrap=rom_read"
${QEMU:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm} -cpu arm926 build/rommiss-$KB/arm-qemu/nds4nspire.elf "$ROM" "$FRAMES" "$@"
