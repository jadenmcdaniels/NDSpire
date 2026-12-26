#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The level 3 probe's host build on its stand-in, every path (EXP-0116): make -C tools/sram_probe host, then
# tools/sram_probe/host_checks3.sh [SRAM_DUMP..]. Each case: the lines it must have, the mask it must end with, no "W
# <page> next" for an excluded page, none at all when the watch did not finish, the start's order. With dumps (256 KB,
# 0xA4000000 up): each must pass part K of the real table with all 13 pages. Its files go to a new folder under
# build/sram_probe (nothing is deleted).
cd "$(dirname "$0")/../.." || exit 2
B=build/sram_probe/sram3_probe_host
[ -x "$B" ] || { echo "not built: make -C tools/sram_probe host"; exit 2; }
D=$(mktemp -d build/sram_probe/host_checks3.XXXXXX)
fail=0; n=0
check() {   # NAME MODE DUMP MASK EXPECT...
    local name=$1 mode=$2 dump=$3 mask=$4; shift 4
    local log=$D/$name.txt ok=1 why="" a w x
    "$B" "$D/marker-$name" "$log" "$mode" ${dump:+"$dump"} > /dev/null 2>&1 || { ok=0; why="exit status"; }
    for e in "$@"; do grep -qF -- "$e" "$log" || { ok=0; why="missing: $e"; break; }; done
    [ -e "$D/marker-$name" ] && { ok=0; why="the marker is still there"; }
    if [ "$mode" = stop ]; then
        [ "$(wc -l < "$log")" = 5 ] || { ok=0; why="lines after ESC"; }
    else
        grep -qx "mask: SRAM_L3=$mask" "$log" || { ok=0; why="$(grep '^mask' "$log"), not $mask"; }
        for a in $(sed -n 's/^[KH]0* \(a40[0-9a-f]*\): .*EXCLUDED$/\1/p' "$log" | sort -u); do
            x=$(grep -n "^[KH]0* $a: .*EXCLUDED" "$log" | head -1 | cut -d: -f1); w=$(grep -n "^W $a next" "$log" | cut -d: -f1)
            [ -n "$w" ] && [ "$w" -gt "$x" ] && { ok=0; why="W wrote the excluded $a"; }
        done
        grep -q "^H0: the watch did not" "$log" && grep -q "^W .* next" "$log" && { ok=0; why="written without a watch"; }
        # nothing of ours before the OS's message; K (reads) before H0 (reads) before W; the end's line last
        a=$(grep -nE "^(start: the OS|start: no ESC|K a4023000|H0 the OS|H0 not run|W a4)" "$log" | cut -d: -f1 | tr '\n' ' ')
        [ "$(echo $a | tr ' ' '\n' | sort -n | tr '\n' ' ')" = "$a" ] && sed -n 2p "$log" | grep -q "^start: the OS's one-button" || { ok=0; why="the order: $a"; }
        grep -q "^restore: .* DIFFER" "$log" && { ok=0; why="not put back"; }
        tail -1 "$log" | grep -q "^end: 30 s passed, back to the OS" || { ok=0; why="the end's line not last"; }
    fi
    n=$((n + 1)); [ $ok = 1 ] || fail=$((fail + 1))
    printf '%-10s %s %s\n' "$name" "$([ $ok = 1 ] && echo ok || echo FAILED)" "$why"
}
check none none "" 1fff "level3 ok: 13 of 13 pages passed; watch ok write ok hold ok" "H hold next: mask 170b, the OS's sleeps" \
      "H hold next: mask 1fff, the OS's sleeps, files and USB" "restore: the pages written hold their bytes"
check known known "" 1ffb "K a4028000: the first other block at +000: EXCLUDED" "page a4028000 no (K: 1 known blocks differ)" "W a4028000 skipped"
check text text "" 1fff "is other text of the boot loader's: \"ABCDEFGHIJKLMNO.ABC" "level3 ok: 13 of 13"
check sleep sleep "" 1eff "H0 a4038000: 1 words CHANGED BY THE OS (the first at +120:" "page a4038000 no (H0: 1 words changed (sleeps))"
check file file "" 1eff "page a4038000 no (H0: 1 words changed (files))"
check usb usb "" 1eff "page a4038000 no (H0: 1 words changed (USB))"
check hold hold "" 1fbf "H a4036000: 1 words CHANGED: EXCLUDED" "page a4036000 no (H: 1 words changed)"
check nocable nocable "" 0 "H0: the watch did not finish: no page is written" "(no USB cable was plugged in within 60 s)"
check nousb nousb "" 0 "(the USB controller does not read)"
check nowatch nowatch "" 0 "H0: the watch did not run: no page is written" "level3 no: 0 of 13 pages passed (no OS sleep (host check)); watch not_run write not_run"
check watchfail watchfail "" 0 "level3 no: 0 of 13 pages passed (the file write failed); watch FAILED"
check stop stop "" - "status stopped_at_the_start_nothing_written (ESC held)"
for f in "$@"; do check "dump$n" none "$f" 1fff "K a4023000: 47 of 47 known blocks" "K a403c000: 35 of 35 known blocks" "level3 ok: 13 of 13"; done
# a marker left by a run that froze: nothing touched
"$B" "$D/marker-left" "$D/left0.txt" none > /dev/null 2>&1; echo left > "$D/marker-left"; "$B" "$D/marker-left" "$D/left.txt" none > /dev/null 2>&1
n=$((n + 1)); if [ "$(wc -l < "$D/left.txt")" = 1 ] && grep -q "^status previous_run_did_not_end_nothing_touched" "$D/left.txt"; then echo "left       ok"; else echo "left       FAILED"; fail=$((fail + 1)); fi
echo "sram3_probe host checks: $n cases, $fail failed (logs in $D)"
[ $fail = 0 ]
