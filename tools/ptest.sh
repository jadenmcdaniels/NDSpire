#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# Everything, counts only: the three builds, the unit suites, then the game suites (skipped without ROMs).
cd "$(dirname "$0")/.." || exit 2
command -v arm-none-eabi-gcc >/dev/null || . "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
rc=0
mkdir -p build
for t in pc arm-qemu tns; do
    if make -s -j4 $t >build/ptest-$t.log 2>&1; then echo "build $t: ok"; else echo "build $t: FAILED (build/ptest-$t.log)"; rc=1; fi
done
tests/run_all.sh || rc=1
tests/run_all.sh --games || rc=1
exit $rc
