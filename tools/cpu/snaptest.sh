#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# make test (and with "games" make test-games) on a commit, in a copy of that commit under build/snap/tree of this
# worktree, so that the work tree can change while it runs (suites such as r3df_homebrew and fe_* rebuild the
# programs they run). The copy's build/ is kept between runs (incremental builds).
#   tools/cpu/snaptest.sh [REV] [games]          -> build/snap/REV.log
cd "$(dirname "$0")/../.." || exit 2
REV=$(git rev-parse --short "${1:-HEAD}") || exit 2
S=build/snap/tree
mkdir -p "$S" build/snap
git archive "$REV" | tar -xm -C "$S" || exit 2   # (-m: extraction time, so make rebuilds what changed)
log=$PWD/build/snap/$REV.log
cd "$S" || exit 2
. "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
export TMPDIR=$PWD/build/tmp
mkdir -p build/tmp
{ echo "snapshot of $REV"; make -s -j4 pc arm-qemu tns > build/tmp/snapbuild.log 2>&1 && echo "build pc arm-qemu tns: ok" || echo "build: FAILED"
  make test; [ "${2:-}" = games ] && make test-games; } > "$log" 2>&1
grep "nds4nspire tests:" "$log"
