#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/geom/g3probe.sh [SCENE...] : dec05-geom3 stage 0 (DEVNOTES "Cached display-list runs and their boxes: sized,
# not built"). Builds the PC probe (make pc GEOMPROBE=1, build/g3probe), makes each scene's boot state with the
# normal PC build if it is missing (build/g3probe/states), and runs the probe on the scene's window in both timings,
# and in the fast timing again with G3P_WATCH=1 (the pages watched as code pages are, to count the stores a write
# generation would see). Scenes: plat (Twinleaf 19060-19359), door (the house route 19550-20049), nsmb, mkds
# (default: all four). Tables: build/g3probe/out/SCENE_TIMING[_w].txt (per swap; geom_g3probe.cpp report()).
set -eu
cd "$(dirname "$0")/../.."
export TMPDIR=${TMPDIR:-$PWD/build/tmp}
mkdir -p "$TMPDIR" build/g3probe/states build/g3probe/out
G=${ROMS:-$(tools/romdir.sh)}/games
[ -x build/pc/nds4nspire-headless ] || make -s -j4 pc
make -s -j4 pc GEOMPROBE=1
for sc in ${@:-plat door nsmb mkds}; do
    case $sc in
        plat) rom=platinum keys=platinum st=19049 m=19060 fr=19360;;
        door) rom=platinum keys=plat-door st=19540 m=19550 fr=20050;;
        nsmb) rom=nsmb keys=nsmb st=3390 m=3400 fr=3700;;
        mkds) rom=mkds keys=mkds st=2150 m=2160 fr=2460;;
        *) echo "unknown scene $sc"; exit 1;;
    esac
    base="args=tools/speed/games/$keys.keys r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 out565=1 quiet=1"
    state=build/g3probe/states/$sc.state
    if [ ! -f $state ]; then
        printf '%s\n' $base gxfast=2 spusilent=2 savestate=$st:$state > build/g3probe/out/st_$sc.txt
        build/pc/nds4nspire-headless $G/$rom.nds $((st + 1)) args=build/g3probe/out/st_$sc.txt > /dev/null
    fi
    for t in fast def fast_w; do
        case $t in fast*) gx="gxfast=2 spusilent=2";; *) gx="gxfast=0 spusilent=1";; esac
        printf '%s\n' measure=$m $base $gx geomlazy=2 loadstate=$state > build/g3probe/out/a_${sc}_$t.txt
        out=build/g3probe/out/${sc}_$t.txt
        if [ $t = fast_w ]; then w=1; else w=; fi
        G3P_WATCH=$w G3P_OUT=$out build/g3probe/pc/nds4nspire-headless $G/$rom.nds $fr args=build/g3probe/out/a_${sc}_$t.txt \
            > build/g3probe/out/${sc}_$t.log 2>&1
        echo "== $sc $t"; cat $out
    done
done
