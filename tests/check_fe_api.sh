#!/bin/bash
# src/fe/fe_api.h is the only way from the frontend (src/app) into the core (issue #115, stage 2), so that another core can
# be built beside this one. Asks the PC build's objects, so that a declaration without an #include (an extern, a weak one
# above all: with another core it is quietly NULL) shows too. Run after `make pc`.
#
# What src/app may name of the core's objects: what fe_api.h declares, the profiler's buckets (src/prof) and the on-chip
# memory mover (src/core/sram), which belong to no core: the stub build links both.
set -euo pipefail
export LC_ALL=C   # (sort and comm agree)
cd "$(dirname "$0")/.."
B=${BUILD:-build}
app=$(find "$B/pc/app/src/app" -name '*.o' | sort)
core=$(find "$B"/pc/obj*/src -name '*.o' -path "*/obj-block/*" | grep -v '/src/fe/' | sort)
[ -n "$app" ] && [ -n "$core" ] || { echo "check_fe_api: make pc first" >&2; exit 2; }
api=$(grep -oE '\bnds_[a-z0-9_]+ *\(' src/fe/fe_api.h | tr -d ' (' | sort -u)
own=$(echo "$core" | grep -E '/src/(prof|core/sram)/')
defined() { nm --defined-only "$@" 2>/dev/null | awk 'NF == 3 && $2 ~ /[A-Z]/ {print $3}' | sort -u; }
wanted=$(nm -u $app | awk '$1 ~ /^[Uwv]$/ {print $2}' | sort -u)
bad=$(comm -12 <(echo "$wanted") <(defined $core) | comm -23 - <(defined $own) | comm -23 - <(echo "$api") | comm -23 - <(defined $app))
status=0
for s in $bad; do
    echo "src/app names $s, which is the core's and not in src/fe/fe_api.h: $(grep -rlw "$s" src/app | tr '\n' ' ')" >&2
    status=1
done
if grep -rnE '#include *"[^"]*(noods|video|core/(cpu|jit))/|#include *"devices\.h"' src/app >&2; then status=1; fi
echo "check_fe_api: $(echo "$app" | wc -l) objects of src/app, $(comm -12 <(echo "$wanted") <(echo "$api") | wc -l) functions of fe_api.h used," \
     "$([ $status = 0 ] && echo 'no other way into the core' || echo 'FAILED')"
exit $status
