#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# M7: the on-chip SRAM's hot stretch ranked again, one command (DEVNOTES "M7 on-chip SRAM, level 2"; TESTING 5):
#   tools/speed/sram_rank.sh LABEL [BUDGET]
# runs tools/speed/sram_scenes.txt (the calculator's configuration, four scenes) with the ARM926 plugin's misses per
# 4 KB page and per line (TIMINGS=...,fastfill=34,pages=1,dlines=1: a fill from the SRAM 34 cycles, the calculator probe)
# on this tree's build (ENGINE=core: make pc arm-qemu plugin), the JIT's zones at 16 / 4 pages with its counts on (the
# scene lines' jitzone=16,4 jitheat=2,3840,1: what level 2 runs, past its budget so the curve shows),
# the shared benchmark runner builds once and checks all scenes, at most JOBS (default 4) at a time; then
# tools/speed/sram_hot.py --ld BUDGET (default 65536: the 16 pages of level 2's hot stretch, level 1 its first 7)
# over the four runs (the functions' sizes from this tree's build/tns/nds4nspire.elf) writes
# src/core/sram/hot_sections.ld, and the chosen functions with their ms per run go to
# build/speed-arm/runs/LABEL/hot.txt. Then the page budget (tools/speed/sram_budget.py over the same runs and a 160 KB
# list, hot40.txt): every candidate page's ms given back (the stretch's chunks, the arenas' zone pages, the context's
# and the Core's pages), weighted to the scenes played most, and level 2's 26 taken greedily: budget.txt, its last lines
# printed. A change in its counts or data pages is a change to sram.c's plans (sram_budget.py says which).
# KEEP=OLD.ld keeps OLD.ld's functions first in its order (sram_hot.py --keep).
# RUNS="DIR..." (integ/spu): rank existing runs instead of running sram_scenes.txt, e.g. calibration-model runs of the
# three games as they are played (tools/calib/run.sh with PROFCLOCK=0 AUDIO=1 XT=,pages=1,dlines=1 and memlog=1;
# each directory named nsmb*, mkds*, plat* for the page budget's weights; TESTING "Re-ranking the hot stretch from the
# calibration model").
# NOWRITE=1: the ordering goes to build/speed-arm/runs/LABEL/hot_sections.ld only. Rebuild (make tns pc arm-qemu) and
# run tns_link after it: a function the ordering names and the link no longer has fails there.
set -eu
cd "$(dirname "$0")/../.." || exit 2
LABEL=$1; BUDGET=${2:-65536}
export JOBS=${JOBS:-4}
export ENGINE=core TIMINGS=${TIMINGS:-fill=118,write=6,word=6,writeback=60,fastfill=34,pages=1,dlines=1}
command -v arm-none-eabi-nm >/dev/null || { echo "no Ndless toolchain on PATH (. \"\$NSPIRE_TOOLS\")"; exit 1; }
R=build/speed-arm/runs/$LABEL
mkdir -p "$R"
make -s -j4 tns > "$R/make.log" 2>&1 || { echo "build failed: $R/make.log"; exit 1; }
runs=()
if [ -n "${RUNS:-}" ]; then
    read -r -a runs <<< "$RUNS"
else
    # (PGO=0 for the bench only: make tns above builds the program as it ships)
    PGO=0 SCENES=tools/speed/sram_scenes.txt tools/speed/bench.sh "$LABEL" > "$R/bench.log" 2>&1 || {
        echo "benchmark failed: $R/bench.log" >&2
        exit 1
    }
    while read -r name _; do
        case "$name" in ''|'#'*) continue;; esac
        runs+=("$R/$name")
    done < tools/speed/sram_scenes.txt
fi
for run in "${runs[@]}"; do
    if [[ ! -s "$run/model.out.pages" || ! -s "$run/model.out.dlines" ]]; then
        echo "Missing page or data-line counts in $run (see $run.log)" >&2
        exit 1
    fi
done
keep=()
[ -n "${KEEP:-}" ] && keep=(--keep "$KEEP")
cp build/tns/nds4nspire.elf "$R/tns.elf"   # (the functions' sizes as the calculator's build has them)
python3 tools/speed/sram_hot.py --ld --sizes "$R/tns.elf" "${keep[@]}" "$BUDGET" "${runs[@]}" > "$R/hot_sections.ld" || exit 1
python3 tools/speed/sram_hot.py --sizes "$R/tns.elf" "${keep[@]}" "$BUDGET" "${runs[@]}" > "$R/hot.txt"
python3 tools/speed/sram_hot.py --sizes "$R/tns.elf" "${keep[@]}" 163840 "${runs[@]}" > "$R/hot40.txt"
python3 tools/speed/sram_budget.py "$R/hot40.txt" "${runs[@]}" > "$R/budget.txt" || exit 1
[ -n "${NOWRITE:-}" ] || cp "$R/hot_sections.ld" src/core/sram/hot_sections.ld
head -1 "$R/hot.txt"
tail -4 "$R/budget.txt"
echo "budget: $R/budget.txt"
echo "ordering: $R/hot_sections.ld${NOWRITE:+ (not written to src/core/sram)}"
