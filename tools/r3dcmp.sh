#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/r3dcmp.sh [SCENE...]: the 3D layer of the fast rasteriser (r3d=fast) against the exact one with anti-aliasing
# masked (r3d=oracle), and the anti-aliasing-only difference (r3d=exact against r3d=oracle), over each scene's bench
# window (tools/speed/games.txt, tools/speed/scenes.txt): every STEP-th frame's 3D layer (headless layer3d=1, before
# 2D composition) compared by tools/r3dcmp/r3dcmp.c. Prints one table row per scene: fast-vs-oracle MAE (5-bit
# channels), % of drawn pixels within +-2, coverage difference, identical words, then the same for AA on vs off.
# Limits (DESIGN 7, M5): MAE <= 0.5, within2 >= 99%, coverage <= 0.3%. LIMITS=1 exits 1 when a scene fails them.
# PICS=1 writes build/shots/r3df/NAME.png (oracle | fast | |difference| x 4, 2x scale) for the window's middle
# frame and NAME_aa.png (exact | oracle | difference). Scenes default to the game scenes and the 3D homebrew ROMs.
# States are booted once on the PC build into build/r3dcmp/states (derived from your own game dumps: never committed).
# FASTARGS="r3ddirect=0" (any headless arguments) adds arguments to the fast runs; TAG=NAME keeps their frames and
# pictures apart (build/r3dcmp/SCENE_NAME, build/shots/r3df/SCENE_NAME.png).
set -u
cd "$(dirname "$0")/.."
ROMS=${ROMS:-$(tools/romdir.sh)}
STEP=${STEP:-3}
BUILD=${BUILD:-build}
OUT=build/r3dcmp
# BIN: a program made beforehand, used as it is (the suites: make test builds it). Without it this tree's own, which is
# always brought up to date first: an old one would be compared without a word.
[ -n "${BIN:-}" ] || make -s BUILD="$BUILD" ${SAN:+SAN="$SAN"} pc >/dev/null || exit 1
BIN=${BIN:-$BUILD/pc/nds4nspire-headless}
mkdir -p $OUT/states build/shots/r3df
gcc -O2 -Wall -o $OUT/r3dcmp tools/r3dcmp/r3dcmp.c || exit 1
SCENES=("$@")
[ ${#SCENES[@]} -eq 0 ] && SCENES=(mkds nsmb platinum nsmb-map mkds-menu-L3 plat-bag plat-door jamclown delve nmap minecraftds traffic_escape)
fail=0
printf '%-14s %8s %8s %8s %9s %8s | %8s %8s %9s %8s\n' scene mae within2 coverage identical frames aa_mae aa_within aa_cover aa_ident
for name in "${SCENES[@]}"; do
    line=$(grep -h "^$name " tools/speed/games.txt tools/speed/scenes.txt | head -1)
    [ -z "$line" ] && { echo "$name: not in games.txt/scenes.txt"; continue; }
    read -r _ rom frames measure rest <<<"$line"
    case "$rom" in games/*) ;; *) [ -f "$ROMS/$rom" ] || rom=games/$rom;; esac
    romp=$ROMS/$rom
    [ -f "$romp" ] || { echo "$name: no ROM $romp"; continue; }
    args=(); state=
    for a in $rest; do case "$a" in state=*) state=${a#state=};; -) ;; *) args+=("$a");; esac; done
    load=()
    if [ -n "$state" ]; then
        st=$OUT/states/$name.state
        if [ ! -f "$st" ]; then
            $BIN "$romp" $((state + 1)) "${args[@]}" quiet=1 savestate=$state:$st >/dev/null 2>&1 || { echo "$name: boot failed"; continue; }
        fi
        load=(loadstate=$st)
    fi
    d=$OUT/$name${TAG:+_$TAG}; mkdir -p $d
    fl=(); for ((f = measure; f < frames; f += STEP)); do fl+=($f); done
    printf 'dump=%s\n' "$(IFS=+; echo "${fl[*]}")" > $d/dump.txt
    for m in exact oracle fast; do
        extra=; [ $m = fast ] && extra=${FASTARGS:-}
        # shellcheck disable=SC2086
        $BIN "$romp" $frames "${args[@]}" "${load[@]}" args=$d/dump.txt quiet=1 layer3d=1 out=$d/$m r3d=$m $extra > $d/$m.txt 2>&1 &
    done
    wait
    r1=$($OUT/r3dcmp $d/oracle $d/fast "${fl[@]}")
    r2=$($OUT/r3dcmp $d/oracle $d/exact "${fl[@]}")
    get() { echo " $1" | sed -n "s/.* $2 \([0-9.]*\).*/\1/p"; }
    printf '%-14s %8s %7s%% %7s%% %8s%% %8s | %8s %7s%% %8s%% %7s%%\n' "$name" "$(get "$r1" mae)" "$(get "$r1" within2)" \
        "$(get "$r1" coverage)" "$(get "$r1" identical)" "$(get "$r1" frames)" "$(get "$r2" mae)" "$(get "$r2" within2)" \
        "$(get "$r2" coverage)" "$(get "$r2" identical)"
    if [ "${LIMITS:-0}" = 1 ]; then
        echo "$r1" | awk -v n="$name" '{ for (i = 1; i < NF; i++) v[$i] = $(i + 1); gsub("%", "", v["within2"]); gsub("%", "", v["coverage"]);
            if (v["mae"] + 0 > 0.5 || v["within2"] + 0 < 99 || v["coverage"] + 0 > 0.3) { print n ": OVER THE LIMITS"; exit 1 } }' || fail=1
    fi
    if [ "${PICS:-0}" = 1 ]; then
        mid=${fl[$(( ${#fl[@]} / 2 ))]}
        mkdir -p $d/pics
        $OUT/r3dcmp -d $d/pics $d/oracle $d/fast $mid >/dev/null && mv $d/pics/f$(printf %04d $mid).ppm $d/pics/fast.ppm
        $OUT/r3dcmp -d $d/pics $d/oracle $d/exact $mid >/dev/null && mv $d/pics/f$(printf %04d $mid).ppm $d/pics/aa.ppm
        python3 - "$d/pics" "build/shots/r3df/$name${TAG:+_$TAG}" "$mid" <<'P'
import sys
from PIL import Image, ImageDraw
src, dst, f = sys.argv[1], sys.argv[2], sys.argv[3]
for k, lab in (("fast", "oracle (exact, AA off) | fast | |diff| x4"), ("aa", "oracle (AA off) | exact (AA on) | |diff| x4")):
    im = Image.open("%s/%s.ppm" % (src, k)).resize((768 * 2, 384), Image.NEAREST)
    out = Image.new("RGB", (768 * 2, 384 + 16), (0, 0, 0)); out.paste(im, (0, 16))
    ImageDraw.Draw(out).text((4, 2), "%s frame %s: %s" % (dst.split('/')[-1], f, lab), fill=(255, 255, 255))
    out.save(dst + ("" if k == "fast" else "_aa") + ".png")
P
    fi
done
exit $fail
