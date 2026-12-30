#!/bin/bash
# The build notices a changed flag and a changed file list (issue #102, mk/stamps.mk). A few objects of each kind and the
# two programs without a build id are built in build/ as usual; then `make -q` (which writes nothing) is asked whether
# they are up to date: as they are, with a flag for all objects changed, with a flag or a list of single files changed,
# and with a file gone from a link. Last, that all this asking left the tree as it was.
set -euo pipefail
cd "$(dirname "$0")/.."
if [ -z "${CAPMEM_IN:-}" ]; then exec tools/capmem.sh "$0" "$@"; fi
command -v arm-none-eabi-gcc >/dev/null || . "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
unset MAKEFLAGS MAKELEVEL
B=build
DRV=src/noods/core/hle/snd_drv.o          # -Os and SND_COLD_FLAGS (Makefile)
HLE=src/noods/core/hle/snd_hle.o          # SND_COLD_FLAGS only
TPL=src/core/jit/jit_tpl.o                # -Os, a C file
MS=third_party/nspire-usbms/usbms.o       # DEV_XFLAGS and -Os
PC=$B/pc/obj-block ARM=$B/arm-qemu/obj-block PGO=$B/arm-pgo/obj-block TNS=$B/tns/obj-block
objects=($PC/$DRV $PC/$TPL $B/pc/app/$MS $B/pc/app/src/app/keymap.o $ARM/$DRV $ARM/$HLE $ARM/$TPL
         $PGO/$DRV $TNS/$DRV $TNS/$HLE $TNS/$TPL $TNS/$MS $TNS/src/app/keymap.o)
programs=($B/pc/nds4nspire-headless $B/arm-qemu/nds4nspire.elf)
make -s -j"${JOBS:-$(tools/gate_jobs.sh)}" "${objects[@]}" "${programs[@]}" >/dev/null

failures=0 checks=0
# expect same|remade TARGET [VAR=VALUE...]
expect() {
    local want=$1 target=$2 got=same status=0
    shift 2
    make -s -q "$@" "$target" >/dev/null 2>&1 || status=$?
    (( status == 1 )) && got=remade
    (( status > 1 )) && got="error $status"
    checks=$((checks + 1))
    if [ "$got" != "$want" ]; then
        echo "FAILED: $target ${*@Q}: $got, wanted $want" >&2
        failures=$((failures + 1))
    fi
}
unchanged() { for t in "${objects[@]}" "${programs[@]}"; do expect same "$t"; done; }
stamps() { find $B -name '.*flags' -o -name '*.link' -o -name .sound | sort | xargs stat -c '%n %Y %s'; }

unchanged
before=$(stamps)
# a flag of every object, for each compiler
for t in $ARM/$DRV $ARM/$TPL $PGO/$DRV $TNS/$DRV $TNS/$TPL $TNS/src/app/keymap.o; do expect remade $t ARM_OPT=-O2; done
for t in $PC/$DRV $PC/$TPL $B/pc/app/$MS; do expect remade $t PC_OPT=-O1; expect same $t ARM_OPT=-O2; done
expect remade $B/pc/app/src/app/keymap.o SOUND=0
expect remade $TNS/src/app/keymap.o SOUND=0
# a flag only some files get, and a file that leaves the list of those that get it
for d in $ARM $PGO $TNS; do
    expect remade $d/$DRV SND_COLD_FLAGS=-fno-exceptions
    expect remade $d/$HLE SND_COLD_FLAGS=-fno-exceptions
    expect remade $d/$DRV SND_OS_SRCS=
done
for d in $ARM $TNS; do expect remade $d/$TPL TPL_C_OBJ=none.o; done
expect remade $TNS/$MS DEV_XFLAGS=-funsigned-char
expect remade $B/pc/app/$MS DEV_XFLAGS=-funsigned-char
# a file gone from the program
for t in "${programs[@]}"; do expect remade "$t" R3DX_SRCS=; done
# the asking wrote nothing
unchanged
checks=$((checks + 1))
if [ "$(stamps)" != "$before" ]; then
    echo "FAILED: make -q changed the stamps" >&2
    failures=$((failures + 1))
fi
echo "check_stamps: $checks checks, $failures failed"
(( failures == 0 ))
