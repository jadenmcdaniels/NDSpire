#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# gx1 identity check: the same scene through two builds (BIN_A = before, BIN_B = after) with the same arguments;
# every frame hash (hash=all), the PCM hash (audio=1) and the state files at the given frames compared.
#   tools/gx/bin_ident.sh BIN_A BIN_B NAME ROM FRAMES "ARGS" [STATE_FRAME ...]
# BINs: PC headless builds, or .elf (run under plain qemu-arm -cpu arm926). Results in build/gx/ident/NAME.
# Prints one line; exit 1 on a difference.
cd "$(dirname "$0")/../.." || exit 2
A=$1; B=$2; NAME=$3; ROM=$4; FRAMES=$5; ARGS=$6; shift 6
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm}
D=build/gx/ident/$NAME
mkdir -p "$D"
ln -sfn "$(realpath "$ROM")" "$D/rom.nds"
STATES=("$@")
run() {   # tag, binary
    local t=$1 bin=$2 st=()
    for f in "${STATES[@]}"; do st+=("savestate=$f:$D/$t.$f.state"); done
    printf '%s\n' hash=all audio=1 quiet=1 $ARGS "${st[@]}" > "$D/$t.args"
    case "$bin" in
    *.elf) "$QEMU" -cpu arm926 "$bin" "$D/rom.nds" "$FRAMES" "args=$D/$t.args" > "$D/$t.out" 2> "$D/$t.err";;
    *) "$bin" "$D/rom.nds" "$FRAMES" "args=$D/$t.args" > "$D/$t.out" 2> "$D/$t.err";;
    esac
    echo $? > "$D/$t.rc"
}
run a "$A" & run b "$B" & wait
grep '^frame ' "$D/a.out" > "$D/a.frames"; grep '^frame ' "$D/b.out" > "$D/b.frames"
n=$(wc -l < "$D/a.frames"); rc=0
if [ "$n" -gt 0 ] && [ "$(cat "$D/a.rc")" = 0 ] && [ "$(cat "$D/b.rc")" = 0 ] && cmp -s "$D/a.frames" "$D/b.frames"; then fr="frames $n identical"; else
    f=$(diff "$D/a.frames" "$D/b.frames" | grep '^[<>]' | head -1 | awk '{print $2}'); fr="frames DIFFER at ${f:-?} (a: $n lines, exit $(cat "$D/a.rc")/$(cat "$D/b.rc"))"; rc=1; fi
pa=$(grep -o 'audio=[0-9a-f]*' "$D/a.out" | tail -1); pb=$(grep -o 'audio=[0-9a-f]*' "$D/b.out" | tail -1)
if [ -n "$pa" ] && [ "$pa" = "$pb" ]; then pcm="pcm same ($pa)"; else pcm="pcm DIFFER ($pa / $pb)"; rc=1; fi
sts="states"
for f in "${STATES[@]}"; do
    if [ -s "$D/a.$f.state" ] && cmp -s "$D/a.$f.state" "$D/b.$f.state"; then sts+=" $f same"; else sts+=" $f DIFFER"; rc=1; fi
done
echo "$NAME: $fr; $pcm; $sts"
exit $rc
