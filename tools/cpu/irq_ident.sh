#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The identity gate of the dec05 irq lane (DEVNOTES "Interrupts and hand-offs in translated code"): scenes of
# tools/speed/games.txt (default: platinum plat-door nsmb mkds), each run with the lane's paths on (the default)
# against 1. the same binary with them off (jitx=OFF, default 1048575: every switch below 1048576, the lane's bits
# clear) and 2. the slice-mode interpreter (jit=0, the oracle); every frame's hash, the PCM hash and two state files
# compared (tools/cpu/jit_ident.sh).
#   tools/cpu/irq_ident.sh BIN LABEL [NAME ...]
# BIN = build/pc/nds4nspire-headless or build/arm-qemu/nds4nspire.elf (run under qemu-arm -cpu arm926).
# SETS (default "fast def snd"): gxfast=2 spusilent=2; gxfast=0 spusilent=1; gxfast=0 with the sound mixed.
# EXTRA="ARGS": on every side (e.g. EXTRA="sram=2", EXTRA="sram=1"). PAIRS (default "off oracle"): which comparisons.
# FROM=state (default): the scene's window only, from a state the PC build saves at the scene's state= frame
# (build/jit/ident/LABEL-NAME-SET.boot.state; needs the PC build); FROM=boot: from power-on to the window's end.
# JOBS pairs at a time (default 1: 2 emulators; at most 3 qemu processes on the shared machine).
# Log: build/jit/ident/LABEL.txt; exit 1 on any difference.
cd "$(dirname "$0")/../.." || exit 2
BIN=$1; LABEL=$2; shift 2 2>/dev/null
[ -n "$BIN" ] && [ -n "$LABEL" ] || { echo "usage: tools/cpu/irq_ident.sh BIN LABEL [NAME ...]"; exit 2; }
ROMS=${ROMS:-$(tools/romdir.sh)}
JOBS=${JOBS:-1}; FROM=${FROM:-state}; SETS=${SETS:-fast def snd}; OFF=${OFF:-1048575}; PAIRS=${PAIRS:-off oracle}
PCBIN=build/pc/nds4nspire-headless
[ $# -gt 0 ] || set -- platinum plat-door nsmb mkds
mkdir -p build/jit/ident
out=build/jit/ident/$LABEL.txt; : > "$out"
tail_fast="r3d=fast shown=top render=1 slices=1 geomskip=1 gxfast=2 spusilent=2 out565=1"
tail_def="r3d=fast shown=top render=1 slices=1 geomskip=1 gxfast=0 spusilent=1 out565=1"
tail_snd="r3d=fast shown=top render=1 slices=1 geomskip=1 gxfast=0 audio=1 out565=1"
pair() {   # tag rom frames common argsA argsB state-frames...
    local tag=$1 rom=$2 fr=$3 common=$4 aa=$5 bb=$6; shift 6
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
    tools/cpu/jit_ident.sh "$BIN" "$LABEL-$tag" "$rom" "$fr" "$common" "$aa" "$bb" "$@" >> "$out" 2>&1 &
}
while read -r name rom frames measure keys state; do
    case "$name" in ''|'#'*) continue;; esac
    printf '%s\n' "$@" | grep -qx "$name" || continue
    case "$rom" in games/*) ;; *) rom=games/$rom;; esac
    s=${state#state=}
    for set in $SETS; do
        t=tail_$set; common="$keys ${!t} ${EXTRA:-}"; mid=$((frames / 2))
        if [ "$FROM" = state ]; then
            st=build/jit/ident/$LABEL-$name-$set.boot.state
            printf '%s\n' quiet=1 $keys ${!t} jit=1 savestate="$s:$st" > "$st.args"
            "$PCBIN" "$ROMS/$rom" $((s + 1)) args="$st.args" > "$st.txt" 2>&1 || { echo "$name-$set: fatal: no boot state" >> "$out"; continue; }
            common="$common loadstate=$st"; mid=$(((s + frames) / 2))
        fi
        for p in $PAIRS; do
            case "$p" in
            off)    pair "$name-$set-off" "$ROMS/$rom" "$frames" "$common" "jit=1 jitx=$OFF" "jit=1" $mid $((frames - 10));;
            oracle) pair "$name-$set-oracle" "$ROMS/$rom" "$frames" "$common" "jit=0" "jit=1" $mid $((frames - 10));;
            esac
        done
    done
done < tools/speed/games.txt
wait
sort "$out"
! grep -q 'DIFFER\|fatal' "$out"
