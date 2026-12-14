#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The ARM926 plugin's stale-fetch count for the JIT's ARM suites: each suite binary run under the plugin with the
# code arenas watched (jitlo/jithi: the whole heap, where the arenas are) and jit_write_code as the invalidate (inval). A fetch from an arena line written
# since its last jit_write_code counts; every count must be 0.
#   tools/cpu/jit_stale.sh [SUITE ...]        (default: jit_fuzz jit_mem jit_smc jit_determinism; build them first:
#                                              make test SUITE=jit_fuzz,jit_mem,jit_smc,jit_determinism)
cd "$(dirname "$0")/../.." || exit 2
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
PLUGIN=${CORE_PLUGIN:-build/speed/arm926.so}   # (CORE_PLUGIN: another build of the plugin, as calc_speed.sh)
STALE=${STALE_DIR:-build/jit/stale}             # (STALE_DIR: where the .out and .log files go)
[ -n "${CORE_PLUGIN:-}" ] || [ -e "$PLUGIN" ] || make -s plugin QEMU_PLUGIN_DIR="${QEMU%/qemu-arm}" || exit 1
sym() { arm-none-eabi-nm "$1" | awk -v s="$2" '$3 == s {print $1}'; }
mkdir -p "$STALE"
rc=0
for s in ${@:-jit_fuzz jit_mem jit_smc jit_determinism}; do
    elf=build/tests/arm/$s/$s.elf
    [ -e "$elf" ] || { echo "$s: not built"; rc=1; continue; }
    out=$STALE/$s.out
    read -r hl hs < <(arm-none-eabi-nm -S "$elf" | awk '$4 == "arena_shim_heap" {print $1, $2}')   # (the arenas are heap)
    arg=; [ "$s" = jit_determinism ] && arg=short   # (rockwrestler alone: the whole suite takes hours under the plugin)
    tools/speed/qemu_guest.sh "$QEMU" -cpu arm926 -plugin "$PLUGIN,out=$out,fill=118,write=6,word=6,writeback=60,jitlo=$hl,jithi=$(printf '%x' $((0x$hl + 0x$hs))),inval=$(sym "$elf" jit_write_code)" -- "$elf" $arg > "$STALE/$s.log" 2>&1
    line=$(grep ' checks, ' "$STALE/$s.log" | tail -1)
    st=$(awk '$1 == "stale" {print $2}' "$out" 2>/dev/null)
    echo "$s: stale fetches ${st:-?} ($line)"
    [ "${st:-1}" = 0 ] || rc=1
done
exit $rc
