#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# M7: ON-CHIP MEMORY's pictures (srammode.c): ABOUT's ON-CHIP line at a fresh start (On 2: fe/trim, 2026-12-13,
# no tile), the start's message after a run that did not end (its marker left in the files folder) and ABOUT then, the
# message when the setting was already Off, the start after (On 2 again). The PC frontend with the free homebrew ROMs (read
# in place through symlinks). Writes build/shots/sram1/*.png.
#   tools/ui_shots/sram1.sh          (after make pc)
set -eu
cd "$(dirname "$0")/../.."
T=build/tests/ui_shots_sram1
OUT=build/shots/sram1
mkdir -p $T/games $OUT
ROMS=${ROMS:-$(tools/romdir.sh)}
for f in delve jamclown traffic_escape; do ln -sf $ROMS/$f.nds $T/games/$f.nds.tns; done
FILES=$(mktemp -d $T/files.XXXXXX)
: > $T/first.log; : > $T/run.log; : > $T/after.log; : > $T/already.log   # (--log appends)
head -c 3000 /dev/zero > $FILES/program.tns
about='screen games\nnav SETTINGS\npress down\nselect More\npress enter\nscreen more\nselect About\npress enter\nscreen about\nshot %s\npress esc\npress esc\nnav QUIT\npress enter\n'
# a first run: On 2 without a settings block (ABOUT), then the marker of a run that did not end
printf "$about" sram1-00-about-first-run > $T/first.script
build/pc/nds4nspire --games $T/games --files $FILES --program $FILES/program.tns --seen-help --shots $OUT --log $T/first.log \
    --script $T/first.script
grep -q 'about: on-chip ON' $T/first.log || { echo "the first run is not On"; exit 1; }
printf 'left by a run that did not end\nstarted at clock 1 s\n' > $FILES/nds4nspire_sram.run
build/pc/nds4nspire --games $T/games --files $FILES --program $FILES/program.tns --seen-help --shots $OUT --log $T/run.log \
    --script tools/ui_shots/sram1.script
if grep -q 'script: FAILED\|text cut short' $T/run.log; then grep 'FAILED\|cut short' $T/run.log; exit 1; fi
grep -aq "sram=0" $FILES/program.tns || { echo "the start that found the marker did not save sram=0"; exit 1; }
# the start after: On 2 again, no message
printf "$about" sram1-07-about-on-again > $T/after.script
build/pc/nds4nspire --games $T/games --files $FILES --program $FILES/program.tns --seen-help --shots $OUT --log $T/after.log \
    --script $T/after.script
grep -aq "sram=3" $FILES/program.tns || { echo "the start after did not save sram=3"; exit 1; }
# review-sram1 S2-6: an older build's block with the tile Off (sram=0, no reason kept) and the marker of a run that did not
# end: the start says the setting was already Off
python3 -I -c "
import sys
t = b'nds4nspire settings 1\\nsram=0\\nhelp_seen=1\\n'
sys.stdout.buffer.write(bytes(3000) + t + bytes(4096 - len(t)) + b'NDS4NCFG' + len(t).to_bytes(4, 'little') + (4096).to_bytes(4, 'little'))
" > $FILES/old.tns
printf 'left by a run that did not end\nstarted at clock 1 s\n' > $FILES/nds4nspire_sram.run
printf 'screen message\nshot sram1-06-notice-already-off\npress enter\nscreen games\nnav QUIT\npress enter\n' > $T/already.script
build/pc/nds4nspire --games $T/games --files $FILES --program $FILES/old.tns --seen-help --shots $OUT --log $T/already.log \
    --script $T/already.script
grep -q 'message: On-chip memory (already Off) The last start with it did not end.' $T/already.log || { echo "no already-Off notice"; exit 1; }
if grep -q 'script: FAILED\|text cut short' $T/first.log $T/already.log $T/after.log || grep -q '^message:' $T/first.log $T/after.log; then
    grep 'FAILED\|cut short\|^message:' $T/first.log $T/already.log $T/after.log; exit 1; fi
grep -h "sram:\|about: on-chip" $T/first.log $T/run.log $T/after.log $T/already.log
ls $OUT
