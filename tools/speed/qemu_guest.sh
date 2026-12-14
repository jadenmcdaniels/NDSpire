#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# The fixed guest environment of every modeled run (fast-model, 2026-12-13; DEVNOTES "fast-model: a fixed guest"):
#   tools/speed/qemu_guest.sh QEMU [qemu-arm options] -- PROGRAM [ARGS]
# qemu-arm (user mode) builds the guest's first stack from its environment, the program's path resolved to an
# absolute path (linux-user/main.c: realpath(exec_path), copied onto the stack as the exec file name), argv and 16
# random bytes (AT_RANDOM), so the caller's exported variables, PWD, TMPDIR, the worktree's path and the run's label
# all moved every stack address of the modeled program, and with them its modeled cycles. Here qemu runs with an
# empty environment, -seed 1, and the program as /dev/fd/200: a copy of PROGRAM in an anonymous memory file, whose
# path realpath cannot resolve, so the guest sees the same exec name in every run. argv[0] is that name too; the
# other arguments are as given (callers name files relative to a fixed directory: tools/speed/calc_speed.sh runs in
# the run's folder, the others from the repo root). The plugin's arguments are qemu's, never the guest's.
q=$1 name=$1
shift
[[ $q == */* ]] || q=$(command -v "$q") || { echo "qemu_guest.sh: no $name" >&2; exit 127; }
exec python3 -I -c '
import os, sys
q, args = sys.argv[1], sys.argv[2:]
if "--" not in args:
    sys.exit("qemu_guest.sh: QEMU [options] -- PROGRAM [ARGS]")
k = args.index("--")
opts, prog, rest = args[:k], args[k + 1], args[k + 2:]
fd = os.memfd_create("guest", 0)          # (not close-on-exec: qemu opens it as /dev/fd/200)
with open(prog, "rb") as f:
    data = memoryview(f.read())
while data:
    data = data[os.write(fd, data):]
os.dup2(fd, 200)
os.close(fd)
os.execve(q, [q, "-seed", "1"] + opts + ["/dev/fd/200"] + rest, {})
' "$q" "$@"
