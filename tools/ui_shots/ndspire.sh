#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# fe/ndspire: the name the player sees (the games list, SETTINGS, ABOUT's first row, a message page's path title, the
# list with no game): the PC frontend, homebrew read in place through a symlink. Writes build/shots/ndspire/*.png and
# contact.png. Needs `make pc`.
set -eu
cd "$(dirname "$0")/../.."
O=build/shots/ndspire
W=$(mktemp -d build/tmp/ndspire.XXXXXX)
mkdir -p "$O" "$W/games" "$W/empty" "$W/files"
ln -sf "$(tools/romdir.sh)"/jamclown.nds "$W/games/jamclown.nds.tns"
echo notagame > "$W/empty/bad.nds.tns"
printf 'screen games\nshot ndspire_games\nnav SETTINGS\nwait 4\nshot ndspire_settings\npress down\nselect More\npress enter\nscreen more\nselect About\npress enter\nscreen about\nshot ndspire_about\npress esc\npress esc\nnav QUIT\npress enter\n' > "$W/a.script"
printf 'wait 30\nshot ndspire_no_games\nquit\n' > "$W/b.script"
printf 'screen message\nwait 10\nshot ndspire_message\nquit\n' > "$W/c.script"
P="build/pc/nds4nspire --exact-cpu --files $W/files --seen-help --shots $O"
$P --games "$W/games" --log "$W/a.log" --script "$W/a.script" > /dev/null 2>&1
$P --games "$W/empty" --log "$W/b.log" --script "$W/b.script" > /dev/null 2>&1
$P --games "$W/empty" --log "$W/c.log" --game "$W/empty/bad.nds.tns" --script "$W/c.script" > /dev/null 2>&1
! grep -h 'script: FAILED' "$W"/*.log
(cd "$O" && python3 ../../../tools/fe_bench/contact.py contact.png 3 ndspire_games.png ndspire_settings.png ndspire_about.png ndspire_no_games.png ndspire_message.png)
echo "build/shots/ndspire: $(ls "$O" | tr '\n' ' ')"
