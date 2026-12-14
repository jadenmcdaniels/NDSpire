#!/bin/bash
# jit_halt: guest_words.h from guest.S (arm-none-eabi binutils; run from the repo root after `. "$NSPIRE_TOOLS"`).
set -e
D=tests/suites/jit_halt
T=$(mktemp -d -p "${TMPDIR:-build/tmp}")
out=$D/guest_words.h
one() {   # name text-address entry march defsyms...
    local n=$1 a=$2 e=$3 m=$4; shift 4
    local d=(); for s in "$@"; do d+=(--defsym "$s"); done
    arm-none-eabi-as -march=$m "${d[@]}" -o $T/$n.o $D/guest.S
    arm-none-eabi-ld -Ttext=$a -e $e -o $T/$n.elf $T/$n.o 2>/dev/null
    arm-none-eabi-objcopy -O binary $T/$n.elf $T/$n.bin
    echo "static const uint32_t $n[] = {"
    od -An -v -tx4 -w16 $T/$n.bin | sed 's/ \([0-9a-f]\{8\}\)/ 0x\1u,/g; s/^/   /'
    echo "};"
}
{
echo "/* jit_halt: the synthetic guests' words. Made by mkguest.sh from guest.S; do not edit. */"
one halt9 0x02000000 start armv5te
one halt7 0x02380000 start armv4t CPU7=1
one spin9 0x02000000 start_o armv5te OTHER=1 OTHER_SPIN=1
one spin7 0x02380000 start_o armv4t OTHER=1 OTHER_SPIN=1
one idle9 0x02000000 start_o armv5te OTHER=1
one idle7 0x02380000 start_o armv4t OTHER=1 OTHER7=1
} > $out
echo "wrote $out"
