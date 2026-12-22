#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The JIT's lockstep gate (jitlock=1): the JIT core and a shadow core running the slice interpreter, compared after
# every translated block (CPU states, times, slice flags; the stores too with the LOCKSTEP=1 objects).
#   tools/cpu/jit_lockstep_all.sh BIN LABEL [NAME ...]
# BIN: an arm-qemu program (build it with `make arm-qemu LOCKSTEP=1` for the store log and keep a copy: the next
# plain `make arm-qemu` relinks build/arm-qemu/nds4nspire.elf) or build/pc/nds4nspire-headless. Scenes: the homebrew
# ROMs of tools/speed/scenes.txt from boot, and the three games' bench windows from STATES/GAME/boot.state (a bench
# run directory, default the newest build/speed-arm/runs/*/mkds/boot.state's parent), saved again without the sound HLE
# when the run had it (tools/cpu/lock_state.sh). JOBS at a time (default 4).
# Prints per scene the comparisons made and "0 diverged", or the first divergence; exit 1 on any. BOTH="ARGS": more
# arguments for every scene (ev1: a class S switch; both machines get it).
cd "$(dirname "$0")/../.." || exit 2
BIN=$1; LABEL=$2; shift 2
ROMS=${ROMS:-$(tools/romdir.sh)}
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm}
JOBS=${JOBS:-4}
STATES=${STATES:-$(dirname "$(dirname "$(ls -t build/speed-arm/runs/*/mkds/boot.state 2>/dev/null | head -1)")")}
D=build/jit/lock/$LABEL; mkdir -p "$D"
one() {   # name rom frames args...
    local n=$1 rom=$2 fr=$3; shift 3
    ln -sfn "$(realpath "$ROMS/$rom")" "$D/$n.nds"
    if [ -n "$run" ]; then
        local state
        state=$(tools/cpu/lock_state.sh "$run" "$D/$n.state" 2>&1) || { echo "$n: 0 comparisons; $state"; return; }
        set -- "$@" "loadstate=$state"
    fi
    printf '%s\n' quiet=1 slices=1 audio=1 jit=1 jitlock=1 ${BOTH:-} "$@" > "$D/$n.args"
    case "$BIN" in *.elf) "$QEMU" -cpu arm926 "$BIN" "$D/$n.nds" "$fr" "args=$D/$n.args" > "$D/$n.out" 2> "$D/$n.err";;
    *) "$BIN" "$D/$n.nds" "$fr" "args=$D/$n.args" > "$D/$n.out" 2> "$D/$n.err";; esac
    local cmp div
    cmp=$(grep -o 'lockstep [0-9]* compared' "$D/$n.err" | awk '{s += $2} END {print s + 0}')
    div=$(grep -o 'compared [0-9]* diverged' "$D/$n.err" | awk '{s += $2} END {print s + 0}')
    echo "$n: $cmp comparisons, $div diverged$(grep -h -m1 'DIVERGENCE' "$D/$n.err" | cut -c1-140 | sed 's/^/; /')"
}
want() { [ $# -eq 1 ] && return 0; local n=$1; shift; printf '%s\n' "$@" | grep -qx "$n"; }
out=$D/summary.txt; : > "$out"
while read -r name rom frames measure args; do
    case "$name" in ''|'#'*) continue;; esac
    run=
    case "$name" in mkds|nsmb|platinum|nsmb-intro|nsmb-intro2)   # (stage 5: the opening cutscene's windows too, no keys)
        [ -e "$STATES/$name/boot.state" ] || continue
        run=$STATES/$name set_args=
        [ -e "tests/suites/noods_games/$name.keys" ] && set_args="args=tests/suites/noods_games/$name.keys $set_args";;
    *)  case "$rom" in games/*|mkds.nds|nsmb.nds|platinum.nds) continue;; esac
        set_args=$args; [ "$set_args" = - ] && set_args=;;
    esac
    want "$name" "$@" || continue
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do wait -n; done
    # shellcheck disable=SC2086
    one "$name" "$rom" "$frames" $set_args >> "$out" &
done < <(cat tools/speed/games.txt tools/speed/scenes.txt)
wait
sort "$out"
! grep -q 'DIVERGENCE\|: 0 comparisons' "$out"
