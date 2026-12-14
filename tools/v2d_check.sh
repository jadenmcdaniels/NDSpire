#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# g2d dual-render acceptance (TESTING.md "g2d check build"): every scene from boot in the V2D=check PC build, both
# 2D renderers on every line; prints one line per scene (frames, lines compared, differing lines/pixels, lines
# NooDS drew because g2d declined them). Logs: build/v2d_check/NAME.log. JOBS (default 3, at most 4) in parallel.
#   tools/v2d_check.sh [NAME ...]     (default: all; names from tools/speed/games.txt and scenes.txt)
# Games are read in place from $ROMS/games (never copied). Homebrew scenes run max(their frames, MINFRAMES=1200).
set -u
cd "$(dirname "$0")/.."
ROMS=${ROMS:-$(tools/romdir.sh)}
JOBS=${JOBS:-3}
MINFRAMES=${MINFRAMES:-1200}
BIN=build/v2dcheck/pc/nds4nspire-headless
OUT=build/v2d_check
mkdir -p "$OUT"
make -s -j4 pc V2D=check >/dev/null || exit 1

declare -a NAMES CMDS
add() { NAMES+=("$1"); CMDS+=("$2"); }
while read -r name rom frames measure rest; do
    case "$name" in ''|'#'*) continue;; esac
    args=$(echo "$rest" | tr ' ' '\n' | grep '^args=' | head -1)
    case "$rom" in games/*) r="$ROMS/$rom";; *) r="$ROMS/games/$rom";; esac
    add "$name" "$BIN $r $frames $args"
done < tools/speed/games.txt
while read -r name rom frames measure keys; do
    case "$name" in ''|'#'*) continue;; esac
    f=$frames; [ "$f" -lt "$MINFRAMES" ] && f=$MINFRAMES
    k=""; [ "$keys" != "-" ] && k="$keys"
    add "$name" "$BIN $ROMS/$rom $f $k"
done < tools/speed/scenes.txt

want=("$@")
run_one() {
    local name=$1 cmd=$2
    $cmd >"$OUT/$name.out" 2>"$OUT/$name.log"
    local s; s=$(grep '^g2d check:' "$OUT/$name.log" | tail -1)
    echo "$name: ${s#g2d check: }"
}
active=0
for i in "${!NAMES[@]}"; do
    n=${NAMES[$i]}
    if [ ${#want[@]} -gt 0 ] && ! printf '%s\n' "${want[@]}" | grep -qx "$n"; then continue; fi
    run_one "$n" "${CMDS[$i]}" &
    active=$((active + 1))
    if [ $active -ge "$JOBS" ]; then wait -n; active=$((active - 1)); fi
done
wait
