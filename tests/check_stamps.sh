#!/bin/bash
# The build notices a changed flag and a changed file list (issue #102, mk/stamps.mk). A few objects of each kind,
# programs, unit suites and bench binaries are built in build/ as usual; then `make -q` (which writes nothing) checks
# them unchanged, with global/per-file flags changed, with sources/PGO modules removed, and for cross-target isolation
# (PGO=0, CPU=noods ping-pong). All dry runs and query goals are verified to leave every file under build/ untouched
# (sub-second timestamps). Last, isolated temp BUILD trees exercise real rebuilds (STAMP_WRITE_SH), real source
# removal links, and `make clean <target>` (STAMP_RECIPE).
set -euo pipefail
cd "$(dirname "$0")/.."
if [ -z "${CAPMEM_IN:-}" ]; then exec tools/capmem.sh "$0" "$@"; fi
if ! command -v arm-none-eabi-gcc >/dev/null || ! command -v nspire-gcc >/dev/null; then
    . "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
fi
unset MAKEFLAGS MAKELEVEL
B=build
DRV=src/noods/core/hle/snd_drv.o          # -Os and SND_COLD_FLAGS (Makefile)
HLE=src/noods/core/hle/snd_hle.o          # SND_COLD_FLAGS only
TPL=src/core/jit/jit_tpl.o                # -Os, a C file
MS=third_party/nspire-usbms/usbms.o       # DEV_XFLAGS and -Os
PC=$B/pc/obj-block ARM=$B/arm-qemu/obj-block LS=$B/arm-qemu/obj-block-ls PGO=$B/arm-pgo/obj-block TNS=$B/tns/obj-block
objects=($PC/$DRV $PC/$TPL $B/pc/app/$MS $B/pc/app/src/app/keymap.o $ARM/$DRV $ARM/$HLE $ARM/$TPL
         $LS/$DRV $LS/$TPL $PGO/$DRV $TNS/$DRV $TNS/$HLE $TNS/$TPL $TNS/$MS $TNS/src/app/keymap.o)
programs=($B/pc/nds4nspire-headless $B/arm-qemu/nds4nspire.elf)
suites=($B/tests/host/gamedb/gamedb $B/tests/arm/gamedb/gamedb.elf)
benches=($B/bench/bench.elf)
nc_bench=$B/nocache/geombench/geombench.elf
make -s -j"${JOBS:-$(tools/gate_jobs.sh)}" "${objects[@]}" "${programs[@]}" "${suites[@]}" "${benches[@]}" >/dev/null
make -s -j"${JOBS:-$(tools/gate_jobs.sh)}" VIEWCACHE=0 "$nc_bench" >/dev/null

failures=0 checks=0
check() {
    local ok=$1 msg=$2
    checks=$((checks + 1))
    if [ "$ok" != 1 ]; then
        echo "FAILED: $msg" >&2
        failures=$((failures + 1))
    fi
}
# expect same|remade TARGET [VAR=VALUE...]
expect() {
    local want=$1 target=$2 got=same status=0
    shift 2
    make -s -q "$@" "$target" >/dev/null 2>&1 || status=$?
    (( status == 1 )) && got=remade
    (( status > 1 )) && got="error $status"
    checks=$((checks + 1))
    if [ "$got" != "$want" ]; then
        echo "FAILED: $target ${*@Q}: $got, wanted $want" >&2
        failures=$((failures + 1))
    fi
}
unchanged() {
    for t in "${objects[@]}" "${programs[@]}" "${suites[@]}" "${benches[@]}"; do expect same "$t"; done
    expect same "$nc_bench" VIEWCACHE=0
}
snapshot() { find "$B" -type f -print0 | sort -z | xargs -0 stat -c '%n %y %s'; }

unchanged
before=$(snapshot)

# a flag of every object, for each compiler
for t in $ARM/$DRV $ARM/$TPL $PGO/$DRV $TNS/$DRV $TNS/$TPL $TNS/src/app/keymap.o; do expect remade $t ARM_OPT=-O2; done
for t in $PC/$DRV $PC/$TPL $B/pc/app/$MS; do expect remade $t PC_OPT=-O1; expect same $t ARM_OPT=-O2; done
expect remade $B/pc/app/src/app/keymap.o SOUND=0
expect remade $TNS/src/app/keymap.o SOUND=0

# a flag only some files get, and a file that leaves the list of those that get it
for d in $ARM $PGO $TNS; do
    expect remade $d/$DRV SND_COLD_FLAGS=-fno-exceptions
    expect remade $d/$HLE SND_COLD_FLAGS=-fno-exceptions
    expect remade $d/$DRV SND_OS_SRCS=
done
for d in $ARM $TNS; do expect remade $d/$TPL TPL_C_OBJ=none.o; done
expect remade $TNS/$MS DEV_XFLAGS=-funsigned-char
expect remade $B/pc/app/$MS DEV_XFLAGS=-funsigned-char

# conditional target-specific rules (SRAM_PROBE) and PGO module removal
expect remade $TNS/$TPL SRAM_PROBE=1
expect remade $TNS/$DRV PGO=0
expect remade $TNS/$TPL PGO=0
expect remade $TNS/$DRV PGO_OBJS=
expect remade $PGO/$DRV ARMP_PGO_OBJS=
expect remade $B/tns/.zehn TNS_ZEHN=--version=2

# PGO=0 must NOT contaminate arm-qemu
for t in $ARM/$DRV $ARM/$TPL $B/arm-qemu/nds4nspire.elf; do expect same $t PGO=0; done

# block_interp (CPU=noods) and jit_fuzz (LOCKSTEP=1) must NOT ping-pong shared obj-block stamps
expect same $PC/$DRV CPU=noods
expect same $PC/$TPL CPU=noods
expect same $LS/$DRV LOCKSTEP=1
expect same $LS/$TPL LOCKSTEP=1

# a file gone from the program
for t in "${programs[@]}"; do expect remade "$t" R3DX_SRCS=; done

# unit suites (no FORCE TEST_ROMS_STAMP, NDSPIRE_TESTROMS and TEST_INC tracked)
for t in "${suites[@]}"; do expect remade "$t" NDSPIRE_TESTROMS=/tmp/alt-testroms; done
expect remade $B/tests/arm/gamedb/gamedb.elf TEST_INC=-Itests/harness

# bench targets (moved include mk/stamps.mk after bench.mk)
expect remade $B/bench/bench.elf R3D_BENCH_DEFS=-DR3D_TEST=1
expect remade $B/bench/bench.elf R3D_BENCH_SRCS=tools/r3dbench/r3dbench.c
expect remade "$nc_bench" VIEWCACHE=0 GEOM_BENCH_SRCS=tools/geombench/geombench.cpp
expect remade "$nc_bench" VIEWCACHE=0 R3D_BENCH_DEFS=-DR3D_TEST=1

# pre-existing parse-time files (layout.txt, cpu.txt, sram_l3.txt, hot_sections_*.ld, arm_pgo.mk) on dry runs & queries
expect remade $B/arm-qemu/nds4nspire.elf LAYOUT_SEED=999
expect remade $B/pc/nds4nspire-headless CPU=noods
expect remade $B/arm-qemu/nds4nspire.elf SRAM_L3=1fff
make -s -n LAYOUT_SEED=999 arm-qemu >/dev/null
make -s -n CPU=noods pc >/dev/null
make -s -n SRAM_L3=1fff arm-qemu tns >/dev/null
make -s help ARM_OPT=-O2 >/dev/null
make -s suite-list ARM_OPT=-O2 >/dev/null

# all dry runs and queries left EVERY file under build/ completely untouched
unchanged
after=$(snapshot)
if [ "$after" != "$before" ]; then
    echo "FAILED: dry runs or query goals mutated build/:" >&2
    diff -u <(printf '%s\n' "$before") <(printf '%s\n' "$after") | head -20 >&2 || true
    check 0 "build/ tree unchanged after dry runs and queries"
else
    check 1 "build/ tree unchanged after dry runs and queries"
fi

# ---- Isolated real rebuilds, source removal link, and `make clean <target>` ----
mkdir -p "$B/tmp"
T=$(mktemp -d "$B/tmp/stamp-test.XXXXXX")
TC=$(mktemp -d "$B/tmp/stamp-clean.XXXXXX")
trap 'rm -rf "$T" "$TC"' EXIT

# 1. Real rebuild on flag change + idempotency + revert (exercises STAMP_WRITE_SH)
t_obj=$T/arm-qemu/obj-block/$TPL
t_bench=$T/bench/bench.elf
make -s -j"${JOBS:-$(tools/gate_jobs.sh)}" BUILD="$T" "$t_obj" "$t_bench" >/dev/null
h_obj0=$(sha256sum "$t_obj" | cut -d' ' -f1)
h_bench0=$(sha256sum "$t_bench" | cut -d' ' -f1)
expect same "$t_obj" BUILD="$T"
expect same "$t_bench" BUILD="$T"

make -s -j"${JOBS:-$(tools/gate_jobs.sh)}" BUILD="$T" ARM_OPT=-O2 "$t_obj" "$t_bench" >/dev/null
h_obj1=$(sha256sum "$t_obj" | cut -d' ' -f1)
h_bench1=$(sha256sum "$t_bench" | cut -d' ' -f1)
check "$([ "$h_obj1" != "$h_obj0" ] && echo 1 || echo 0)" "ARM_OPT=-O2 actually rebuilt $t_obj"
check "$([ "$h_bench1" != "$h_bench0" ] && echo 1 || echo 0)" "ARM_OPT=-O2 actually rebuilt $t_bench"
expect same "$t_obj" BUILD="$T" ARM_OPT=-O2
expect same "$t_bench" BUILD="$T" ARM_OPT=-O2

make -s -j"${JOBS:-$(tools/gate_jobs.sh)}" BUILD="$T" "$t_obj" "$t_bench" >/dev/null
h_obj2=$(sha256sum "$t_obj" | cut -d' ' -f1)
h_bench2=$(sha256sum "$t_bench" | cut -d' ' -f1)
check "$([ "$h_obj2" = "$h_obj0" ] && echo 1 || echo 0)" "reverting ARM_OPT restored original $t_obj"
check "$([ "$h_bench2" = "$h_bench0" ] && echo 1 || echo 0)" "reverting ARM_OPT restored original $t_bench"

# 2. Real source removal link test (add a source, build, remove it, verify symbol gone)
t_suite=$T/tests/host/selftest/selftest
make -s BUILD="$T" SUITE_selftest_SRCS="tests/suites/selftest/selftest.c src/prof/prof.c" "$t_suite" >/dev/null
check "$(nm "$t_suite" | grep -q ' prof_switch_on$' && echo 1 || echo 0)" "added source symbol present in $t_suite"
make -s BUILD="$T" "$t_suite" >/dev/null
check "$(nm "$t_suite" | grep -q ' prof_switch_on$' && echo 0 || echo 1)" "removed source symbol gone from $t_suite"
expect same "$t_suite" BUILD="$T"

# 3. `make clean <target>` (exercises STAMP_RECIPE and generated .ld recipes after clean deletes $TC)
tc_obj=$TC/arm-qemu/obj-block/$TPL
tc_bench=$TC/bench/bench.elf
tc_suite=$TC/tests/host/gamedb/gamedb
tc_arm_suite=$TC/tests/arm/gamedb/gamedb.elf
make -s BUILD="$TC" clean "$tc_obj" "$tc_bench" "$tc_suite" "$tc_arm_suite" >/dev/null
check "$([ -f "$tc_obj" ] && [ -f "$tc_bench" ] && [ -f "$tc_suite" ] && [ -f "$tc_arm_suite" ] && echo 1 || echo 0)" "make clean <targets> built all targets"
expect same "$tc_obj" BUILD="$TC"
expect same "$tc_bench" BUILD="$TC"
expect same "$tc_suite" BUILD="$TC"
expect same "$tc_arm_suite" BUILD="$TC"

# 4. Pure `make clean` and `make help` / `make -n` on absent BUILD create nothing
make -s BUILD="$TC" clean >/dev/null
check "$([ ! -e "$TC" ] && echo 1 || echo 0)" "make clean removed $TC without recreating it"
make -s BUILD="$TC" help ARM_OPT=-O2 >/dev/null
make -s -n BUILD="$TC" pc arm-qemu arm-pgo tns >/dev/null
check "$([ ! -e "$TC" ] && echo 1 || echo 0)" "make help and make -n created nothing in absent $TC"

echo "check_stamps: $checks checks, $failures failed"
(( failures == 0 ))
