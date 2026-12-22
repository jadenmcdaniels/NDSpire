#!/bin/bash
# The start state for a JIT lockstep run (jitlock=1) of a bench scene, its path printed.
#   tools/cpu/lock_state.sh RUN OUT
# RUN/boot.state itself, unless the run saved it with the audible sound HLE on (sndhle=, tools/speed/shipped.txt): only
# one core can have that driver (src/noods/core/hle/snd_hle.h sndHleOf), so lockstep's shadow core goes without and the
# two part at once with the JIT right. Then the same frame is saved again to OUT, without it, by the PC build
# (PCBIN, default build/pc/nds4nspire-headless): the run's own arguments (RUN/args_state.txt) but for that word.
set -u
RUN=$1 OUT=$2
PCBIN=${PCBIN:-build/pc/nds4nspire-headless}
[ -e "$RUN/boot.state" ] || { echo "lock_state: no $RUN/boot.state" >&2; exit 1; }
if ! [ -r "$RUN/args_state.txt" ] || ! grep -q '^sndhle=[1-9]' "$RUN/args_state.txt"; then echo "$RUN/boot.state"; exit 0; fi
[ -x "$PCBIN" ] || { echo "lock_state: needs the PC build ($PCBIN): make pc" >&2; exit 1; }
frame=$(sed -n 's/^savestate=\([0-9]*\):.*/\1/p' "$RUN/args_state.txt")
[ -n "$frame" ] || { echo "lock_state: no savestate= in $RUN/args_state.txt" >&2; exit 1; }
rm -f "$OUT"
{ grep -v -e '^savestate=' -e '^sndhle=' "$RUN/args_state.txt"; echo "savestate=$frame:$OUT"; } > "$OUT.args"
"$PCBIN" "$RUN/rom.nds" $((frame + 1)) args="$OUT.args" > "$OUT.log" 2>&1 && [ -s "$OUT" ] ||
    { echo "lock_state: saving the state failed: $OUT.log" >&2; exit 1; }
echo "$OUT"
