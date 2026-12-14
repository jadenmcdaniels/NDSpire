#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Test the actual plugin with an ARM926 store trace, no game or hardware needed.
set -euo pipefail
cd "$(dirname "$0")/../.."
. "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
export TMPDIR=$PWD/build/tmp
mkdir -p "$TMPDIR"
d=$(mktemp -d "$TMPDIR/scatter.XXXXXX")
make -s plugin
arm-none-eabi-as -mcpu=arm926ej-s -o "$d/a.o" - <<'ASM'
.global _start
_start:
    ldr r0, =buf
    stmia r0!, {r1-r8}
    stmia r0!, {r1-r8}
    str r1, [r0]
    str r1, [r0, #64]
    str r1, [r0, #32]
    str r1, [r0]
    str r1, [r0, #128]
    str r1, [r0]
    ldr r2, [r0, #256]
    mov r0, #0
    mov r7, #1
    svc #0
.bss
.balign 32
buf: .space 512
ASM
arm-none-eabi-ld -o "$d/a" "$d/a.o"
qemu=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
trace() {
    tools/speed/qemu_guest.sh "$qemu" -cpu arm926 -plugin "build/speed/arm926.so,out=$d/$1$2" -- "$d/a"
}
trace base ""
trace zero ",scatter=0"
cmp "$d/base" "$d/zero"
trace mixed ",scatter=28"
grep -qx 'scatter cost 28 count 3' "$d/mixed"
# Same price as SDRAM, but explicitly write-through. No stream-switch surcharge.
buf=$(arm-none-eabi-nm "$d/a" | awk '$3=="buf"{print $1}')
trace fast ",scatter=28,dfastlo=$buf,dfasthi=$(printf '%x' $((0x$buf+512))),dwrite=10"
grep -qx 'scatter cost 28 count 0' "$d/fast"
test "$(awk '/^cycles /{print $2}' "$d/mixed")" -gt "$(awk '/^cycles /{print $2}' "$d/base")"
echo "scatter checks passed"
