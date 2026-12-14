#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# JIT identity check: one scene run twice, slice-mode interpreter against the JIT (or any two argument sets), and
# every frame hash (hash=all), the PCM hash and the state files at the given frames compared.
#   tools/cpu/jit_ident.sh BIN NAME ROM FRAMES "COMMON ARGS" "ARGS A" "ARGS B" [STATE_FRAME ...]
# BIN: build/pc/nds4nspire-headless, or build/arm-qemu/nds4nspire.elf (run under qemu-arm -cpu arm926).
# Arguments go through args=FILE (newlib keeps 255 bytes of command line). Results in build/jit/ident/NAME.
# Prints one line: NAME frames N identical | DIFFER at frame F; pcm same|DIFFER; states same|DIFFER. Exit 1 on a difference.
cd "$(dirname "$0")/../.." || exit 2
BIN=$1; NAME=$2; ROM=$3; FRAMES=$4; COMMON=$5; AA=$6; BB=$7; shift 7
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm}
D=build/jit/ident/$NAME
mkdir -p "$D"
ln -sfn "$(realpath "$ROM")" "$D/rom.nds"
run() {   # tag, args
    local t=$1; shift
    local st=()
    for f in "${STATES[@]}"; do st+=("savestate=$f:$D/$t.$f.state"); done
    printf '%s\n' hash=all quiet=1 $COMMON "$@" "${st[@]}" > "$D/$t.args"
    case "$BIN" in
    *.elf) "$QEMU" -cpu arm926 "$BIN" "$D/rom.nds" "$FRAMES" "args=$D/$t.args" > "$D/$t.out" 2> "$D/$t.err";;
    *) "$BIN" "$D/rom.nds" "$FRAMES" "args=$D/$t.args" > "$D/$t.out" 2> "$D/$t.err";;
    esac
    echo $? > "$D/$t.rc"
}
STATES=("$@")
run a $AA & run b $BB & wait
grep '^frame ' "$D/a.out" > "$D/a.frames"; grep '^frame ' "$D/b.out" > "$D/b.frames"
n=$(wc -l < "$D/a.frames"); rc=0
if [ "$n" -gt 0 ] && [ "$(cat "$D/a.rc")" = 0 ] && [ "$(cat "$D/b.rc")" = 0 ] && cmp -s "$D/a.frames" "$D/b.frames"; then fr="frames $n identical"; else
    f=$(diff "$D/a.frames" "$D/b.frames" | grep '^[<>]' | head -1 | awk '{print $3}'); fr="frames DIFFER at ${f:-?} (a: $n lines, exit $(cat "$D/a.rc")/$(cat "$D/b.rc"))"; rc=1; fi
pa=$(grep -o 'audio=[0-9a-f]*' "$D/a.out" | tail -1); pb=$(grep -o 'audio=[0-9a-f]*' "$D/b.out" | tail -1)
if [ "$pa" = "$pb" ]; then pcm="pcm same ($pa)"; else pcm="pcm DIFFER ($pa / $pb)"; rc=1; fi
sts="states"
for f in "${STATES[@]}"; do
    if [ -s "$D/a.$f.state" ] && cmp -s "$D/a.$f.state" "$D/b.$f.state"; then sts+=" $f same"; else sts+=" $f DIFFER"; rc=1; fi
done
echo "$NAME: $fr; $pcm; $sts; $(grep -h '^jit lockstep\|fatal' "$D/b.err" | head -2)"
exit $rc
