#!/bin/bash
# The struct offsets the ARM926 plugin's guest-context profile needs (tools/calc_speed/arm926.c "ctx"), printed as
# plugin arguments: o_cpsr=..,o_arm7=..,o_iep=..,o_noods=..,o_halted=..,o_usr13=..,o_nextpc=..
#   tools/cpu/cpuprof_offsets.sh        (from the repo root, with the ARM toolchain on PATH)
# The offsets come from the compiler: a snippet with offsetof() is compiled to assembly with the flags make uses for
# src/core/cpu/interp_glue.cpp in the arm-qemu build (the present-model build shares its objects' layout).
set -euo pipefail
cd "$(dirname "$0")/../.."
mkdir -p build/tmp
src=build/tmp/cpuprof_offsets.cpp
cat > "$src" <<'EOF'
#include <stddef.h>
#include "core/core.h"
extern "C" {
#include "../../src/core/cpu/interp.h"
}
#define D(name, val) __asm__("\nCPDEF " #name " %c0" : : "i" ((int) (val)))
void cpuprof_offsets(void)
{
    D(o_cpsr, offsetof(interp_cpu_t, cpsr));
    D(o_arm7, offsetof(interp_cpu_t, arm7));
    D(o_iep, offsetof(interp_cpu_t, jit_iep));
    D(o_noods, offsetof(interp_cpu_t, noods));
    D(o_halted, offsetof(Interpreter, halted));
    D(o_usr13, offsetof(interp_cpu_t, usr) + 13 * 4);
    D(o_nextpc, offsetof(interp_cpu_t, next_pc));
    D(o_r13, offsetof(interp_cpu_t, r) + 13 * 4);
    D(o_bank, offsetof(interp_cpu_t, bank));
}
EOF
all=$(make -n -W src/core/cpu/interp_glue.cpp arm-qemu 2>/dev/null || true)
cmd=$(grep -- '-c src/core/cpu/interp_glue.cpp' <<< "$all" | sed -n 1p)
[ -n "$cmd" ] || { echo "cpuprof_offsets: no compile line for interp_glue.cpp (make -n arm-qemu)" >&2; exit 1; }
cmd=${cmd%% -MMD*}
eval "$cmd -Wno-invalid-offsetof -S -o - $src" | sed -n 's/^CPDEF \([a-z_0-9]*\) #\{0,1\}\(-\{0,1\}[0-9]*\)$/\1=\2/p' | paste -sd, -
