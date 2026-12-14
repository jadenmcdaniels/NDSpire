#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# g2d dual render on arm-qemu (TESTING.md "g2d check build"): the V2D=check ARM build (g2d's ARM kernels against
# NooDS's Gpu2D on every line) over each game scene's timed frames, from a state the PC build saves at the
# scene's state frame (as tools/speed/calc_speed.sh does). One line per scene; logs in build/v2d_check_arm/.
#   tools/v2d_check_arm.sh [NAME ...]    (default: the scenes of tools/speed/games.txt); JOBS (default 3, max 4)
set -u
cd "$(dirname "$0")/.."
ROMS=${ROMS:-$(tools/romdir.sh)}
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu/root/usr/bin/qemu-arm}
JOBS=${JOBS:-3}
OUT=build/v2d_check_arm
mkdir -p "$OUT"
make -s -j4 pc >/dev/null && make -s -j4 arm-qemu V2D=check >/dev/null || exit 1
want=("$@")
run_one() {
    local name=$1 rom=$2 frames=$3 args=$4 state=$5
    local st="$OUT/$name.state" a="$OUT/$name.args"
    printf 'quiet=1\n%s\nsavestate=%s:%s\n' "$args" "$state" "$st" > "$OUT/$name.pcargs"
    build/pc/nds4nspire-headless "$rom" $((state + 1)) args="$OUT/$name.pcargs" >/dev/null 2>&1 || { echo "$name: state failed"; return; }
    printf 'quiet=1\n%s\nloadstate=%s\n' "$args" "$st" > "$a"
    "$QEMU" -cpu arm926 build/v2dcheck/arm-qemu/nds4nspire.elf "$rom" "$frames" args="$a" > "$OUT/$name.out" 2> "$OUT/$name.log"
    local s; s=$(grep '^g2d check:' "$OUT/$name.log" | tail -1)
    echo "$name (arm, frames $((state + 1))-$((frames - 1))): ${s#g2d check: }"
}
active=0
while read -r name rom frames measure rest; do
    case "$name" in ''|'#'*) continue;; esac
    if [ ${#want[@]} -gt 0 ] && ! printf '%s\n' "${want[@]}" | grep -qx "$name"; then continue; fi
    args=$(echo "$rest" | tr ' ' '\n' | grep '^args=' | head -1)
    state=$(echo "$rest" | tr ' ' '\n' | grep '^state=' | head -1); state=${state#state=}
    case "$rom" in games/*) r="$ROMS/$rom";; *) r="$ROMS/games/$rom";; esac
    run_one "$name" "$r" "$frames" "$args" "$state" &
    active=$((active + 1))
    if [ $active -ge "$JOBS" ]; then wait -n; active=$((active - 1)); fi
done < tools/speed/games.txt
wait
