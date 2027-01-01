#!/bin/bash
# Written for NDSpire (#115, rule 3) from git(1) and tar(1).
# tools/oracles.sh DIR: fetches the two test references that are not NDSpire's own code and so are not in the tree
# (issue #115, rule 3) into DIR, and prints the two settings that point make at them:
#
#   eval "$(tools/oracles.sh ~/ndspire-oracles)"
#   make test SUITE=geom,thumb2arm,block_interp
#
#   DIR/geom_ref     geom_ref.cpp, geom_ref.h: NooDS's geometry engine as it was (GPL-3.0-or-later)
#   DIR/melonds_arm  melonDS's ARM interpreter with its test driver (GPL-3.0-or-later; its LICENSE is beside it)
#
# They come from this repository's own history, at the last commit of main that held them (COMMIT; it has the fixes of
# #113 to geom_ref.cpp). A clone without that commit (a shallow one, CI's) fetches it alone from the remote.
# Nothing in DIR belongs in a commit: a DIR inside the tree is refused.
set -euo pipefail
COMMIT=873e00bdb36b98d1c34169017f5e37bd1e2ddaa4
REMOTE=${ORACLES_REMOTE:-origin}
[ $# = 1 ] && [ -n "$1" ] || { echo "usage: tools/oracles.sh DIR" >&2; exit 2; }
mkdir -p "$1"
out=$(cd "$1" && pwd -P)
cd "$(dirname "$0")/.."
top=$(pwd -P)
case "$out/" in
    "$top/build/"*) ;;   # (ignored by git)
    "$top/"*) echo "oracles.sh: $out is inside the tree; the references stay outside it (or under build/)" >&2; exit 2;;
esac
git cat-file -e "$COMMIT^{commit}" 2>/dev/null || git fetch -q --depth=1 "$REMOTE" "$COMMIT" >&2
tmp=$(mktemp -d "$out/.new.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
git archive "$COMMIT" src/video/geom/geom_ref.cpp src/video/geom/geom_ref.h tests/oracle/melonds_arm | tar -x -C "$tmp"
mkdir -p "$out/geom_ref" "$out/melonds_arm"
# (a file is replaced only when it differs, so that a second run rebuilds nothing)
place() {   # FROM TO
    local f
    (cd "$1" && find . -type f) | while read -r f; do
        mkdir -p "$(dirname "$2/$f")"
        cmp -s "$1/$f" "$2/$f" || cp "$1/$f" "$2/$f"
    done
}
place "$tmp/src/video/geom" "$out/geom_ref"
place "$tmp/tests/oracle/melonds_arm" "$out/melonds_arm"
printf 'export NDSPIRE_GEOM_REF=%q\nexport NDSPIRE_MELONDS=%q\n' "$out/geom_ref" "$out/melonds_arm"
