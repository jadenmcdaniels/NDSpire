#!/bin/bash
# Prints a worker count for the test runners (tests/run_all.sh, tools/ptest-readonly.sh) sized to the shared machine
# now: the CPUs not busy (nproc minus the 1-minute load, rounded up), at most one worker per GiB of available memory,
# clamped to GATE_JOBS_MIN..GATE_JOBS_MAX (default 2..8). Runs nothing itself (no capmem line needed).
# qemu-arm processes stay at most 4 whatever this prints (tests/run_all.sh QEMU_SLOTS).
min=${GATE_JOBS_MIN:-2} max=${GATE_JOBS_MAX:-8}
cpus=$(nproc 2>/dev/null || echo 2)
read -r load _ < /proc/loadavg 2>/dev/null || load=0
busy=$(( ${load%%.*} + 1 ))
idle=$(( cpus - busy ))
mem_kib=$(awk '$1 == "MemAvailable:" { print $2 }' /proc/meminfo 2>/dev/null)
by_mem=$(( ${mem_kib:-2097152} / 1048576 ))
n=$idle
(( by_mem < n )) && n=$by_mem
(( n > max )) && n=$max
(( n < min )) && n=$min
(( n > cpus )) && n=$cpus
echo "$n"
