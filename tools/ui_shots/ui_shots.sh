#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The menus' pictures (DEVNOTES "Frontend F3"): the PC frontend through every screen with real banners, the free
# homebrew ROMs and, when they are there, the three bench games (your own dumps), all read in place through symlinks under
# build/ (never copied). Writes build/shots/ui/NN-name.png and 00-overview.png (the contact sheet).
#   tools/ui_shots/ui_shots.sh          (after make pc)
set -eu
cd "$(dirname "$0")/../.."
T=build/tests/ui_shots
OUT=build/shots/ui
mkdir -p $T/all $T/few $OUT
ROMS=${ROMS:-$(tools/romdir.sh)}
for f in delve jamclown minecraftds nmap rockwrestler speedtrap spirits_ds traffic_escape; do
    ln -sf $ROMS/$f.nds $T/all/$f.nds.tns
done
script=homebrew.script
if [ -e $ROMS/games/nsmb.nds ]; then
    for f in mkds nsmb platinum; do
        ln -sf "$(readlink -f $ROMS/games/$f.nds)" $T/all/$f.nds.tns
        ln -sf "$(readlink -f $ROMS/games/$f.nds)" $T/few/$f.nds.tns
    done
    script=games.script
else
    for f in delve jamclown traffic_escape; do ln -sf $ROMS/$f.nds $T/few/$f.nds.tns; done
fi
# a fresh program file (the first run: the help page) and a fresh files folder (no saves of an earlier run). fe/trim:
# the fast CPU is on at every start, as on the calculator (ABOUT says so); the second run, without a program file (its
# marker unwritable: a toast in the game), keeps the exact CPU (--exact-cpu)
FILES=$(mktemp -d $T/files.XXXXXX)
head -c 3000 /dev/zero > $FILES/program.tns
: > $T/all.log
build/pc/nds4nspire --games $T/all --files $FILES --program $FILES/program.tns --shots $OUT --log $T/all.log \
    --script tools/ui_shots/$script
: > $T/few.log
build/pc/nds4nspire --exact-cpu --games $T/few --files $FILES --shots $OUT --seen-help --log $T/few.log \
    --script tools/ui_shots/few.script
if grep -q 'script: FAILED\|text cut short' $T/all.log $T/few.log; then grep 'FAILED\|cut short' $T/*.log; exit 1; fi
cd $OUT
python3 ../../../tools/fe_bench/contact.py 00-overview.png 5 $(ls [0-9][0-9]-*.png | grep -v "^00-overview.png$")
echo "$(ls [0-9][0-9]-*.png | grep -vc "^00-overview.png$") shots and 00-overview.png in $OUT (files: $FILES)"
