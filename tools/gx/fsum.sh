#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/gx/fsum.sh LABEL [NAME...]: per scene the model line, the subsystems and the gx1 track's functions
L=$1; shift
for n in "${@:-mkds nsmb platinum}"; do
  r=build/speed-arm/runs/$L/$n/report.txt
  echo "== $L $n: $(sed -n 3p $r | sed 's/.*= \([0-9.]* ms\), CPI \([0-9.]*\); per frame \([0-9]*\) I-cache misses, \([0-9]*\) D-cache read misses, \([0-9]*\) store.*/\1 CPI \2 I \3 D \4 St \5/')"
  grep -E "^  (dma|io|sched|geom|division) " $r
  grep -E "Dma::|GxFifo|ioWrite9|ioRead9|writeFallback|readFallback|Core::schedule|DivSqrt|udivmoddi|interp_g_tasks" $r | head -14
done
