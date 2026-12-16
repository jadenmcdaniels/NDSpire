#!/bin/bash
# irq_memo: guest_words.h from guest.S (arm-none-eabi binutils; run from the repo root after `. "$NSPIRE_TOOLS"`).
set -e
D=tests/suites/irq_memo
T=$(mktemp -d -p "${TMPDIR:-build/tmp}")
out=$D/guest_words.h
{
echo "/* irq_memo: the synthetic guest's words. Made by mkguest.sh from guest.S; do not edit. */"
for c in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24; do
    arm-none-eabi-as -march=armv5te --defsym CASE=$c -o $T/g$c.o $D/guest.S
    arm-none-eabi-ld -Ttext=0x02000000 -e start -o $T/g$c.elf $T/g$c.o 2>/dev/null
    arm-none-eabi-objcopy -O binary $T/g$c.elf $T/g$c.bin
    echo "static const uint32_t guest9_$c[] = {"
    od -An -v -tx4 -w16 $T/g$c.bin | sed 's/ \([0-9a-f]\{8\}\)/ 0x\1u,/g; s/^/   /'
    echo "};"
done
echo "#define GUEST_PATCH 0x$(arm-none-eabi-nm $T/g6.elf | awk '$3=="patch"{print $1}')u   /* case 6: its mov r2, #0x11 */"
echo "#define GUEST_PATCH19 0x$(arm-none-eabi-nm $T/g19.elf | awk '$3=="patch19"{print $1}')u   /* case 19: the word its DMA rewrites */"
echo "#define GUEST_PATCH20 0x$(arm-none-eabi-nm $T/g20.elf | awk '$3=="patch20"{print $1}')u"
for v in "" SPIN SNDA SNDB SNDC; do
    case "$v" in SNDA) d="--defsym ARM7_SND=0x02120000";; SNDB) d="--defsym ARM7_SND=0x02100100";;
                 SNDC) d="--defsym ARM7_SND=0x02120000 --defsym ARM7_CAP=0x02100200";; "") d="";; *) d="--defsym ARM7_$v=1";; esac
    arm-none-eabi-as -march=armv5te --defsym ARM7=1 $d --defsym CASE=0 -o $T/a$v.o $D/guest.S
    arm-none-eabi-ld -Ttext=0x02380000 -e start7 -o $T/a$v.elf $T/a$v.o 2>/dev/null
    arm-none-eabi-objcopy -O binary $T/a$v.elf $T/a$v.bin
    echo "static const uint32_t guest7${v:+_$(echo $v | tr A-Z a-z)}[] = {"
    od -An -v -tx4 -w16 $T/a$v.bin | sed 's/ \([0-9a-f]\{8\}\)/ 0x\1u,/g; s/^/   /'
    echo "};"
done
} > $out
echo "wrote $out"
