#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The JIT's identity gate: every scene with the slice-mode interpreter and with the JIT, all frame hashes, the PCM
# hash and two state files compared (tools/cpu/jit_ident.sh).
#   tools/cpu/jit_ident_all.sh BIN LABEL ["EXTRA JIT ARGS"] [NAME ...]
# BIN = build/pc/nds4nspire-headless or build/arm-qemu/nds4nspire.elf. Scenes: the three games from boot to the end
# of their bench windows (tools/speed/games.txt, key scripts tests/suites/noods_games/*.keys) and the homebrew ROMs
# of tools/speed/scenes.txt. JOBS scenes at a time (default 2: two processes each; at most 4 emulators at once).
# FRAMES_CAP=N cuts every scene to N frames (quick runs). BOTH="ARGS": on both sides (ev1: a class S switch, e.g.
# BOTH="spuev=16": the JIT against the slice interpreter with the switch on). Log: build/jit/ident/LABEL.txt; exit 1 on any difference.
cd "$(dirname "$0")/../.." || exit 2
BIN=$1; LABEL=$2; EXTRA=${3:-}; shift 3 2>/dev/null
ROMS=${ROMS:-$(tools/romdir.sh)}
JOBS=${JOBS:-2}
mkdir -p build/jit/ident
out=build/jit/ident/$LABEL.txt; : > "$out"
scene() {   # name rom frames common
    local n=$1 rom=$2 fr=$3 common=$4
    [ -n "${FRAMES_CAP:-}" ] && [ "$fr" -gt "$FRAMES_CAP" ] && fr=$FRAMES_CAP
    tools/cpu/jit_ident.sh "$BIN" "$LABEL-$n" "$ROMS/$rom" "$fr" "slices=1 audio=1 $common ${BOTH:-}" "jit=0" "jit=1 $EXTRA" $((fr / 2)) $((fr - 10)) >> "$out" 2>&1
}
want() { [ $# -eq 1 ] && return 0; local n=$1; shift; printf '%s\n' "$@" | grep -qx "$n"; }
while read -r name rom frames measure args; do
    case "$name" in ''|'#'*) continue;; esac
    case "$name" in mkds|nsmb|platinum) common="args=tests/suites/noods_games/$name.keys";; *)
        [ -e tests/suites/noods_games/$name.keys ] && continue
        case "$rom" in games/*|mkds.nds|nsmb.nds|platinum.nds) continue;; esac
        common=$args; [ "$common" = - ] && common=;; esac
    want "$name" "$@" || continue
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
    scene "$name" "$rom" "$frames" "$common" &
done < <(cat tools/speed/games.txt tools/speed/scenes.txt)
wait
sort "$out"
! grep -q 'DIFFER\|fatal' "$out"
