#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The interrupt replay's identity gate (dec05 memo; DEVNOTES "Interrupt response replay"): scenes of
# tools/speed/games.txt (default: platinum plat-door nsmb mkds), each run with the path off (memo=0) and on in one
# binary; every frame's hash, the PCM hash and two state files compared (tools/cpu/jit_ident.sh).
#   tools/cpu/memo_ident.sh BIN LABEL [NAME ...]
# BIN = build/pc/nds4nspire-headless or build/arm-qemu/nds4nspire.elf (run under qemu-arm -cpu arm926).
# Per scene and option set (SETS, default "fast def snd": gxfast=2 spusilent=2; gxfast=0 spusilent=1; gxfast=0 with
# the sound mixed) the path off against:
#   memo=1; on PC builds also memo=2 (the self-check: a record that would have been wrong aborts the program) and,
#   in the first set, memo=1 memocut=N for N in CUTS (default "1 150 300 450 600 750 900 1050 1200": the hand-over
#   test, every recording given up about N cycles into its response). CUTS="" / CHECK=0 leave them out.
# FROM=boot (default): from power-on to the end of the scene's window. FROM=state: the window only, from a state
# the PC build saves at the scene's state= frame (build/jit/ident/LABEL-NAME-SET.boot.state; needs the PC build).
# JOBS pairs at a time (default 2: 4 emulators). Log: build/jit/ident/LABEL.txt; exit 1 on any difference.
cd "$(dirname "$0")/../.." || exit 2
BIN=$1; LABEL=$2; shift 2 2>/dev/null
[ -n "$BIN" ] && [ -n "$LABEL" ] || { echo "usage: tools/cpu/memo_ident.sh BIN LABEL [NAME ...]"; exit 2; }
ROMS=${ROMS:-$(tools/romdir.sh)}
JOBS=${JOBS:-2}; FROM=${FROM:-boot}; SETS=${SETS:-fast def snd}; CHECK=${CHECK:-1}
CUTS=${CUTS-1 150 300 450 600 750 900 1050 1200}
PCBIN=build/pc/nds4nspire-headless
[ $# -gt 0 ] || set -- platinum plat-door nsmb mkds
mkdir -p build/jit/ident
out=build/jit/ident/$LABEL.txt; : > "$out"
tail_fast="r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 gxfast=2 spusilent=2 out565=1"
tail_def="r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 gxfast=0 spusilent=1 out565=1"
tail_snd="r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 gxfast=0 audio=1 out565=1"
pair() {   # tag rom frames common argsB state-frames...
    local tag=$1 rom=$2 fr=$3 common=$4 bb=$5; shift 5
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
    tools/cpu/jit_ident.sh "$BIN" "$LABEL-$tag" "$rom" "$fr" "$common" "memo=0" "$bb" "$@" >> "$out" 2>&1 &
}
while read -r name rom frames measure keys state; do
    case "$name" in ''|'#'*) continue;; esac
    printf '%s\n' "$@" | grep -qx "$name" || continue
    case "$rom" in games/*) ;; *) rom=games/$rom;; esac
    s=${state#state=}; first=1
    for set in $SETS; do
        t=tail_$set; common="$keys ${!t}"; mid=$((frames / 2))
        if [ "$FROM" = state ]; then
            st=build/jit/ident/$LABEL-$name-$set.boot.state
            printf '%s\n' quiet=1 $common savestate="$s:$st" > "$st.args"
            "$PCBIN" "$ROMS/$rom" $((s + 1)) args="$st.args" > "$st.txt" 2>&1 || { echo "$name-$set: fatal: no boot state" >> "$out"; continue; }
            common="$common loadstate=$st"; mid=$(((s + frames) / 2))
        fi
        pair "$name-$set-on" "$ROMS/$rom" "$frames" "$common" "memo=1" $mid $((frames - 10))
        case "$BIN" in *.elf) ;; *)
            [ "$CHECK" = 1 ] && pair "$name-$set-check" "$ROMS/$rom" "$frames" "$common" "memo=2" $mid $((frames - 10))
            [ $first = 1 ] && for n in $CUTS; do pair "$name-$set-cut$n" "$ROMS/$rom" "$frames" "$common" "memo=1 memocut=$n" $mid $((frames - 10)); done;;
        esac
        first=0
    done
done < tools/speed/games.txt
wait
sort "$out"
for f in build/jit/ident/$LABEL-*-on/b.err; do echo "$(basename "$(dirname "$f")"): $(grep -h '^jit: memo' "$f" | tail -1 | cut -c1-200)"; done
! grep -q 'DIFFER\|fatal' "$out"
