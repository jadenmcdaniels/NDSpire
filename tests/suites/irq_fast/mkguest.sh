#!/bin/bash
# irq_fast: guest_words.h from guest.S (arm-none-eabi binutils; run from the repo root after `. "$NSPIRE_TOOLS"`).
set -e
D=tests/suites/irq_fast
T=$(mktemp -d -p "${TMPDIR:-build/tmp}")
out=$D/guest_words.h
one() {   # name text-address entry defsyms...
    local n=$1 a=$2 e=$3; shift 3
    local d=(); for s in "$@"; do d+=(--defsym "$s"); done
    arm-none-eabi-as -march=armv5te "${d[@]}" -o $T/$n.o $D/guest.S
    arm-none-eabi-ld -Ttext=$a -e $e -o $T/$n.elf $T/$n.o 2>/dev/null
    arm-none-eabi-objcopy -O binary $T/$n.elf $T/$n.bin
    echo "static const uint32_t $n[] = {"
    od -An -v -tx4 -w16 $T/$n.bin | sed 's/ \([0-9a-f]\{8\}\)/ 0x\1u,/g; s/^/   /'
    echo "};"
}
{
echo "/* irq_fast: the synthetic guests' words. Made by mkguest.sh from guest.S; do not edit. */"
for c in 1 2 3 4 5 6 7 8; do one guest9_$c 0x02000000 start CASE=$c; done
for m in 0x11 0x12 0x13 0x17 0x1B; do one guest9_1_$m 0x02000000 start CASE=1 PRIV=$m; done
for c in 1 3 6; do one guest7_$c 0x02380000 start CASE=$c CPU7=1; done
one other7_halt 0x02380000 start_o CASE=0 OTHER=1 OTHER7=1
one other7_spin 0x02380000 start_o CASE=0 OTHER=1 OTHER7=1 OTHER_SPIN=1
one other9_halt 0x02000000 start_o CASE=0 OTHER=1
one other9_spin 0x02000000 start_o CASE=0 OTHER=1 OTHER_SPIN=1
} > $out
echo "wrote $out"
