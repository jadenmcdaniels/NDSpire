#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The merge check for speed changes (issue #14): benches the held-out scenes (tools/speed/heldout.txt) and the
# from-boot runs (tools/speed/boot.txt) on BASE and on this tree, and fails if any scene got slower.
#   tools/speed/heldout_check.sh [BASE]
# BASE: a git revision (default origin/main), checked out with `git worktree add` under build/heldout-base and
# benched there with this tree's scene lists and key scripts. Tables: build/bench/heldout-base.txt (in this tree,
# copied from the base worktree) and build/bench/heldout-new.txt; then tools/speed/speed_report.py --compare.
# PCT=N: the slowdown allowed per scene in host/frame and in msModel (default 1.0 percent). ENGINE (default core,
# this repo's core), JOBS, QEMU, ROMS as in tools/speed/bench.sh. Needs the Ndless toolchain and $NDSPIRE_GAMES with
# the held-out dumps (docs/BASELINE.md section 7.1); a missing ROM fails the check rather than skipping it.
set -uo pipefail
{
cd "$(dirname "$0")/../.."
BASE=${1:-origin/main}
PCT=${PCT:-1.0}
export ENGINE=${ENGINE:-core}
here=$PWD
lists="$here/tools/speed/heldout.txt $here/tools/speed/boot.txt"
rev=$(git rev-parse --verify "$BASE^{commit}") || { echo "Unknown revision: $BASE" >&2; exit 1; }
bt=build/heldout-base
if [ -e "$bt" ]; then git worktree remove --force "$bt" || exit 1; fi
git worktree add --detach "$bt" "$rev" >/dev/null || exit 1
trap 'git -C "$here" worktree remove --force "$bt"' EXIT
# The base may predate the held-out key scripts: give it this tree's
mkdir -p "$bt/tools/speed/heldout" && cp tools/speed/heldout/* "$bt/tools/speed/heldout/" || exit 1
echo "== base $(git rev-parse --short "$rev")"
(cd "$bt" && SCENES="$lists" tools/speed/bench.sh heldout-base) || { echo "Base bench failed" >&2; exit 1; }
mkdir -p build/bench && cp "$bt/build/bench/heldout-base.txt" build/bench/ || exit 1
echo "== this tree $(git rev-parse --short HEAD)$(git diff --quiet HEAD || echo ' (uncommitted changes)')"
SCENES="$lists" tools/speed/bench.sh heldout-new || { echo "Bench failed" >&2; exit 1; }
python3 tools/speed/speed_report.py --compare build/bench/heldout-base.txt build/bench/heldout-new.txt "$PCT" --engine "$ENGINE"
}
