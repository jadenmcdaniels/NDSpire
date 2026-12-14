#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# tools/geom/geomprobe.sh DUMP... : dec05-geom step 1 (the ceiling of "geometry that never reaches the screen"). Per
# dump (GEOM_DUMP=FROM:N:PATH of the GEOM=check build, as tools/geombench): replays it through Gpu3D built with the
# probe hooks (PC), writes build/geomprobe/NAME.tr and prints tools/geom/geomprobe.py's tables (PROBE_ARGS: its options).
set -eu
cd "$(dirname "$0")/../.."
mkdir -p build/geomprobe
bin=build/geomprobe/geomprobe
srcs="tools/geom/geomprobe.cpp src/noods/core/gpu/gpu_3d.cpp src/noods/core/gpu/exact_div.cpp"
if [ ! -x $bin ] || [ -n "$(find $srcs src/noods/core/gpu/gpu_3d.h src/video/geom/geom_kernels.h -newer $bin)" ]; then
    gcc -O2 -c -Isrc/noods src/prof/prof.c -o build/geomprobe/prof.o
    g++ -O2 -std=c++11 -w -DGEOM_STANDALONE=1 -DGEOM_PROBE=1 -DLOG_LEVEL=0 -Isrc/noods $srcs build/geomprobe/prof.o -o $bin
fi
for d in "$@"; do
    t=build/geomprobe/$(basename "$d" .gd).tr
    $bin "$d" "$t"
    python3 tools/geom/geomprobe.py "$t" ${PROBE_ARGS:-}
done
