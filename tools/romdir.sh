#!/bin/sh
# Prints the folder the development tools read ROMs from (their ROMS= default): build/roms, which holds links to the
# freely published homebrew test ROMs in $NDSPIRE_TESTROMS (rockwrestler.nds, delve.nds, ...; docs/BASELINE.md 7.2)
# and, as games/, to the folder of your own game dumps in $NDSPIRE_GAMES (mkds.nds, nsmb.nds, platinum.nds).
# Neither folder is part of the tree; nothing is copied. A tool whose ROM is missing stops at the open.
cd "$(dirname "$0")/.." || exit 2
d=$PWD/build/roms
mkdir -p "$d" || exit 2
if [ -n "$NDSPIRE_TESTROMS" ] && [ -d "$NDSPIRE_TESTROMS" ]; then
    t=$(cd "$NDSPIRE_TESTROMS" && pwd)
    for f in "$t"/*.nds; do [ -e "$f" ] && ln -sfn "$f" "$d/"; done
fi
if [ -n "$NDSPIRE_GAMES" ] && [ -d "$NDSPIRE_GAMES" ]; then
    ln -sfn "$(cd "$NDSPIRE_GAMES" && pwd)" "$d/games"
fi
if [ -z "$NDSPIRE_TESTROMS$NDSPIRE_GAMES" ]; then
    echo "romdir.sh: NDSPIRE_TESTROMS and NDSPIRE_GAMES are not set: no ROMs (see README.md)" >&2
fi
echo "$d"
