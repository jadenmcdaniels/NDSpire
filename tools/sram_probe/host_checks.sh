#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The SRAM probe's host build on its stand-in, every H0 / H path (review-sram1 N1, P1): make -C tools/sram_probe host,
# then tools/sram_probe/host_checks.sh. Each case: the lines it must have, and no W or H write on a page H0 excluded
# (no "W <page> next" line for it; H's page count 27 less the excluded). One line per case and a total. Each run gets
# its own marker and log in a new folder under build/sram_probe (nothing is deleted).
cd "$(dirname "$0")/../.." || exit 2
B=build/sram_probe/sram_probe_host
[ -x "$B" ] || { echo "not built: make -C tools/sram_probe host"; exit 2; }
D=$(mktemp -d build/sram_probe/host_checks.XXXXXX)
fail=0; n=0
check() {   # MODE DUMPED EXPECT...
    local mode=$1 dumped=$2; shift 2
    local log=$D/$mode-$dumped.txt ok=1 why="" nx=0
    "$B" "$D/marker-$mode-$dumped" "$log" "$mode" "$dumped" > /dev/null 2>&1 || { ok=0; why="exit status"; }
    for e in "$@"; do grep -qF -- "$e" "$log" || { ok=0; why="missing: $e"; break; }; done
    for a in $(sed -n 's/^H0 \(a40[0-9a-f]*\) .*EXCLUDED$/\1/p' "$log"); do
        nx=$((nx + 1))
        if grep -q "^W $a next" "$log"; then ok=0; why="W wrote the excluded $a"; fi
    done
    grep -q "^H0: the watch did not" "$log" && nx=27
    # level 2's pages (0xA4008000-0xA4022000): "W page skipped" for every excluded one, "W page next" for the others
    local l2='^W a40(0[89a-f]|1[0-9a-f]|2[0-2])[0-9a-f]{3} '
    if [ "$mode" != stop ] && { [ "$(grep -cE "${l2}skipped" "$log")" != "$nx" ] || [ "$(grep -cE "${l2}next" "$log")" != "$((27 - nx))" ]; }; then
        ok=0; why="W's level 2 lines: $(grep -cE "${l2}skipped" "$log") skipped, $(grep -cE "${l2}next" "$log") written, $nx excluded"
    fi
    if grep -q "^H level 2 hold: " "$log" && ! grep -q "in $((27 - nx)) pages;" "$log"; then
        ok=0; why="H's page count not 27 - $nx"
    fi
    # the start (run6): the OS's one-button message before anything of ours, the screen after OK, then 5 s to hold
    # ESC, each step logged before it runs; the end's wait bounded (its line last)
    if [ "$mode" = stop ]; then   # ESC held in the countdown: the title, the start's three steps, the stopped status
        [ "$(wc -l < "$log")" = 5 ] && sed -n 2p "$log" | grep -q "^start: the OS's one-button message next" &&
            sed -n 3p "$log" | grep -q "^start: OK" && sed -n 4p "$log" | grep -q "^start: screen drawn" &&
            sed -n 5p "$log" | grep -q "^status stopped_at_the_start_nothing_written (ESC held)" || { ok=0; why="the ESC path's lines"; }
    else
        local a b c e d
        a=$(grep -n "^start: the OS's one-button message next" "$log" | cut -d: -f1); b=$(grep -n "^start: OK" "$log" | cut -d: -f1)
        c=$(grep -n "^start: screen drawn" "$log" | cut -d: -f1); e=$(grep -n "^start: no ESC, going on" "$log" | cut -d: -f1)
        d=$(grep -n "^L level 2" "$log" | cut -d: -f1)
        [ -n "$a" ] && [ -n "$b" ] && [ -n "$c" ] && [ -n "$e" ] && [ -n "$d" ] && [ "$a" = 2 ] && [ "$a" -lt "$b" ] &&
            [ "$b" -lt "$c" ] && [ "$c" -lt "$e" ] && [ "$e" -lt "$d" ] ||
            { ok=0; why="the start's order: message $a, OK $b, screen $c, no ESC $e, L $d"; }
        tail -1 "$log" | grep -q "^end: 30 s passed, back to the OS" || { ok=0; why="the end's line not last"; }
    fi
    n=$((n + 1)); [ $ok = 1 ] || fail=$((fail + 1))
    printf '%-10s %-9s %s %s\n' "$mode" "$dumped" "$([ $ok = 1 ] && echo ok || echo FAILED)" "$why"
}
check none dumped "level2 ok: 27 of 27 pages usable" "H level 2 hold: ok (0 words changed in 27 pages"
check blank dumped "H0 a4014000 blank, unchanged: EXCLUDED" "W a4014000 skipped (excluded in H0)" \
      "level2 no: 26 of 27 pages usable; 1 of 27 pages not as in the dumps (the L lines)"
check fill dumped "H0 a4009000 fill (never written), unchanged: EXCLUDED" "W a4009000 skipped (excluded in H0)" \
      "level2 no: 26 of 27 pages usable; 1 of 27 pages not as in the dumps (the L lines)"
check text dumped "H0 a4015000 STRUCTURED (unknown content), unchanged: EXCLUDED" \
      "level2 no: 26 of 27 pages usable; 1 of 27 pages not as in the dumps (the L lines)"
check os dumped "H0 a4012000 boot (as in the dumps), CHANGED BY THE OS: EXCLUDED" \
      "level2 no: 26 of 27 pages usable; level 2's plan needs the excluded page(s) a4012000"
check osh dumped "H level 2 hold: CHANGED (1 words changed in 27 pages" "level2 no: 27 of 27 pages usable; the hold: 1 words changed"
check nowatch dumped "H0 level 2 watch not run: no OS sleep (host check)" \
      "H0: the watch did not run: level 2's 27 pages excluded, none written" \
      "H level 2 hold not run: no OS sleep (host check)" "level2 no: 0 of 27 pages usable; the watch did not run"
check watchfail dumped "H0 level 2 watch: FAILED: the file write failed" \
      "H0: the watch did not pass: level 2's 27 pages excluded, none written" \
      "H level 2 hold not run: the watch did not pass" "level2 no: 0 of 27 pages usable; the watch failed: the file write failed"
check none undumped "L level 2: 0 of 27 pages as in the dumps" "level2 no: 0 of 27 pages usable; 27 of 27 pages not as in the dumps"
check stop dumped "status stopped_at_the_start_nothing_written (ESC held)"
echo "sram_probe host checks: $n cases, $fail failed (logs in $D)"
[ $fail = 0 ]
