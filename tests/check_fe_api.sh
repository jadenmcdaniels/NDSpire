#!/bin/bash
# Written for NDSpire (#115, stage 2) from src/fe/fe_api.h and nm(1).
# src/fe/fe_api.h is the only way from the frontend (src/app) into the core (issue #115, stage 2), so that another core can
# be built beside this one. Asks the PC build's objects (and the calculator build's when present), so that a declaration
# without an #include (an extern, a weak one above all: with another core it is quietly NULL) shows too. Run after `make pc`.
#
# What src/app may name of the core's objects: what fe_api.h declares, the profiler's buckets (src/prof) and the on-chip
# memory mover (src/core/sram), which belong to no core: the stub build links both.
set -euo pipefail
export LC_ALL=C   # (sort and comm agree)
cd "$(dirname "$0")/.."
if [ "${1:-}" = "--selftest" ]; then
    cc=${CC:-cc}
    tmp=$(mktemp -d "${TMPDIR:-/tmp}/check_fe_api.XXXXXX")
    trap 'rm -rf "$tmp"' EXIT
    mkdir -p "$tmp/pc/app/src/app" "$tmp/pc/obj-block/src/noods" "$tmp/pc/obj-block/src/prof" \
             "$tmp/tns/obj-block/src/app" "$tmp/tns/obj-block/src/noods" "$tmp/tns/obj-block/src/prof"
    "$cc" -c -x c - -o "$tmp/pc/obj-block/src/noods/core.o" <<<'void nds_core_open(void){} void nds_snd_hle_why(void){}'
    "$cc" -c -x c - -o "$tmp/pc/obj-block/src/prof/prof.o" <<<'void nds_prof_helper(void){}'
    "$cc" -c -x c - -o "$tmp/pc/app/src/app/ok.o" <<<'void nds_core_open(void); void nds_prof_helper(void); void f(void){nds_core_open(); nds_prof_helper();}'
    cp "$tmp/pc/obj-block/src/noods/core.o" "$tmp/tns/obj-block/src/noods/core.o"
    cp "$tmp/pc/obj-block/src/prof/prof.o" "$tmp/tns/obj-block/src/prof/prof.o"
    cp "$tmp/pc/app/src/app/ok.o" "$tmp/tns/obj-block/src/app/ok.o"
    out=$(BUILD="$tmp" tests/check_fe_api.sh 2>&1)
    grep -q 'no other way into the core' <<<"$out" || { echo "selftest: clean case unexpected: $out" >&2; exit 1; }
    "$cc" -c -x c - -o "$tmp/bad.o" <<<'void nds_snd_hle_why(void); void g(void){nds_snd_hle_why();}'
    for side in pc tns; do
        dest=$([ "$side" = pc ] && echo "$tmp/pc/app/src/app/bad.o" || echo "$tmp/tns/obj-block/src/app/bad.o")
        cp "$tmp/bad.o" "$dest"
        rc=0; out=$(BUILD="$tmp" tests/check_fe_api.sh 2>&1) || rc=$?
        rm -f "$dest"
        if [ "$rc" -ne 1 ] || ! grep -q "src/app ($side) names nds_snd_hle_why" <<<"$out" || ! grep -q 'FAILED' <<<"$out"; then
            echo "selftest: $side violation expected exit 1 + FAILED, got rc=$rc: $out" >&2
            exit 1
        fi
    done
    echo "check_fe_api: selftest OK"
    exit 0
fi
B=${BUILD:-build}
app=$(find "$B/pc/app/src/app" -name '*.o' | sort)
core=$(find "$B"/pc/obj*/src -name '*.o' -path "*/obj-block/*" | grep -v '/src/fe/' | sort)
[ -n "$app" ] && [ -n "$core" ] || { echo "check_fe_api: make pc first" >&2; exit 2; }
# Strip C comments before collecting declared nds_*() functions so comments cannot whitelist private names.
api=$(python3 -c '
import re, sys
t = open("src/fe/fe_api.h", encoding="utf-8").read()
t = re.sub(r"/\*.*?\*/", "", t, flags=re.S)
t = re.sub(r"//[^\n]*", "", t)
print("\n".join(sorted(set(re.findall(r"\b(nds_[a-z0-9_]+)\s*\(", t)))))
')
defined() {
    [ $# -gt 0 ] || return 0
    nm --defined-only "$@" 2>/dev/null | awk 'NF == 3 && $2 ~ /[A-Z]/ {print $3}' | sort -u
}
status=0
part=
check_set() {
    local label=$1 app_objs=$2 core_objs=$3
    local own wanted bad refs
    own=$(echo "$core_objs" | grep -E '/src/(prof|core/sram)/' || true)
    wanted=$(nm -u $app_objs | awk '$1 ~ /^[Uwv]$/ {print $2}' | sort -u)
    bad=$(comm -12 <(echo "$wanted") <(defined $core_objs) | comm -23 - <(defined $own) | comm -23 - <(echo "$api") | comm -23 - <(defined $app_objs))
    for s in $bad; do
        refs=$( (grep -rlw "$s" src/app 2>/dev/null || true) | tr '\n' ' ')
        echo "src/app ($label) names $s, which is the core's and not in src/fe/fe_api.h: $refs" >&2
        status=1
    done
    printf -v part '%s: %d objects of src/app, %d functions of fe_api.h used' \
        "$label" "$(echo "$app_objs" | wc -l)" "$(comm -12 <(echo "$wanted") <(echo "$api") | wc -l)"
}
check_set pc "$app" "$core"
summary=$part
tns_app=$(find "$B"/tns/obj*/src/app -name '*.o' -path "*/obj-block/*" 2>/dev/null | sort || true)
tns_core=$(find "$B"/tns/obj*/src -name '*.o' -path "*/obj-block/*" 2>/dev/null | grep -Ev '/src/(fe|app|rom)/' | sort || true)
if [ -n "$tns_app" ] && [ -n "$tns_core" ]; then
    check_set tns "$tns_app" "$tns_core"
    summary="$summary; $part"
fi
if grep -rnE '#[[:space:]]*include[[:space:]]*["<][^">]*(noods|video|core/(cpu|jit))/|#[[:space:]]*include[[:space:]]*["<]devices\.h[">]' src/app >&2; then status=1; fi
echo "check_fe_api: $summary, $([ $status = 0 ] && echo 'no other way into the core' || echo 'FAILED')"
exit $status
