#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# A PC counting run of one scene of lane `others` (dec05) from a model run's boot.state, the model run's arguments:
#   tools/others/pc.sh SCENE OUT [FRAMES] [extra args...]
#     SCENE  mkds | nsmb | plat | door; OUT: build/tmp/OUT.out (per-frame 565 hashes), OUT.err (the counters)
#     FRAMES the last frame + 1 (default the scene's window end); counters run from the state's frame to FRAMES
#   env: PCBIN (default build/cnt/pc/nds4nspire-headless: a PC build with the r3dstats kernel table,
#        `make pc BUILD=build/cnt`), STATE (default build/speed-arm/runs/oth-SCENE-def-pre/boot.state),
#        TMODE=def|fast|check (check: the GEOM=check build, which has no gxfast=)
# Prints nothing; the counters (r3dstats=1, geomskim=1, cpustats when asked) are in OUT.err / OUT.out.
set -euo pipefail
cd "$(dirname "$0")/../.."
S=$1; O=$2; shift 2
G=${ROMS:-$(tools/romdir.sh)}/games
case $S in
  plat) ROM=$G/platinum.nds; F=19360; M=19060; K=platinum;;
  door) ROM=$G/platinum.nds; F=20050; M=19550; K=plat-door;;
  nsmb) ROM=$G/nsmb.nds; F=3700; M=3400; K=nsmb;;
  mkds) ROM=$G/mkds.nds; F=2460; M=2160; K=mkds;;
  *) echo "scene: mkds nsmb plat door" >&2; exit 1;;
esac
if [ $# -gt 0 ] && [[ $1 =~ ^[0-9]+$ ]]; then F=$1; shift; fi
case ${TMODE:-def} in def) T="gxfast=0 spusilent=1";; fast) T="gxfast=2 spusilent=2";; check) T="spusilent=1";; esac
mkdir -p build/tmp
# shellcheck disable=SC2086
printf '%s\n' measure=$M args=tools/speed/games/$K.keys r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 $T \
    out565=1 loadstate=${STATE:-build/speed-arm/runs/oth-$S-def-pre/boot.state} r3dstats=1 geomskim=1 "$@" hash=565 \
    quiet=0 > build/tmp/$O.args
tools/capmem.sh ${PCBIN:-build/cnt/pc/nds4nspire-headless} "$ROM" $F args=build/tmp/$O.args > build/tmp/$O.out 2> build/tmp/$O.err
