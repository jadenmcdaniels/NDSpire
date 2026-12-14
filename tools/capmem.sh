#!/bin/bash
# Run a command in its own systemd scope with a memory cap (default 8 GB; CAPMEM=12G to change, CAPMEM=off to run it
# bare), so a runaway program is killed alone instead of filling the machine's memory and taking the terminal and the
# session down with it. 2026-11-29: a unit test that allocated 28 GB did exactly that, twice (DEVNOTES "Memory cap").
# Every script that runs tests, the emulator or qemu re-executes itself through this file (the CAPMEM_IN line at its
# top). Run single programs the same way: tools/capmem.sh PROGRAM ARGS...
export CAPMEM_IN=1
ulimit -f 4194304   # no file over 4 GB either (the runaway of 2026-11-29 also wrote a 34 GB state file)
[ "$CAPMEM" = off ] && exec "$@"
exec systemd-run --user --scope -q -p MemoryMax="${CAPMEM:-8G}" -p MemorySwapMax=0 -- "$@"
