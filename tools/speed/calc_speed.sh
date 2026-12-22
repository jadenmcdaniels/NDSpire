#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); while [ ! -x "$d/tools/capmem.sh" ] && [ "$d" != / ]; do d=$(dirname "$d"); done; exec "$d/tools/capmem.sh" "$0" "$@"; fi   # memory cap: tools/capmem.sh
# What unmodified NooDS costs on the TI-Nspire CX II's CPU (ARM926EJ-S, 396 MHz), from a PC:
#   tools/speed/calc_speed.sh NAME ROM FRAMES MEASURE [HARNESS ARGS...]
#     NAME     a label: results go to build/speed-arm/runs/NAME
#     FRAMES   DS frames to run; MEASURE the first one counted (boot frames before it aren't)
#     HARNESS ARGS  passed to tools/speed/headless.cpp (keys=..., audio=0, ...)
#   Frames MEASURE-1 and FRAMES-1 (outside the timed frames) are dumped to RUN/arm_fNNNN.ppm, and
#   the PC build (build/speed-pc/headless, make -f tools/speed/Makefile pc) runs the same frames: its
#   hashes of those frames must match the ARM build's (pc_run.txt, RUN/pc_fNNNN.ppm).
#   SPLIT=0 skips the two game_split runs, which count guest instructions and measure the share of
#   the ARM9's and (second run) the ARM7's instructions (tools/speed/speed_hooks.h).
#   FUNCS=N lists the N busiest functions (default 30).
#   state=S among the HARNESS ARGS skips a slow boot under qemu: the PC build runs frames 0-S with the
#   other arguments and saves a NooDS state after frame S (RUN/boot.state, tools/speed/headless.cpp's
#   savestate=); the ARM runs load it (loadstate=) and start at frame S+1. MEASURE must be above S.
#   The PC check then runs from boot without the state, so matching pictures also show that the ARM
#   build loaded the PC build's state right.
# Builds tools/speed/Makefile's arm and plugin targets, runs build/speed-arm/game_test under the qemu-arm
# with plugin support and the ARM926 plugin (pocketsnes-files/tools/calc_tools/speed/arm926.c, built into
# build/speed-arm), and prints tools/speed/speed_report.py's tables. The plugin gets the memory timings
# fitted to the calculator (fill=118,write=6,word=6,writeback=60: pocketsnes-files/TESTING.md);
# instruction counts don't depend on them.
# Each run copies the binaries it runs into RUN (its symbols are read from there).
# Needs the Ndless toolchain (. "$NSPIRE_TOOLS") and that qemu (QEMU=...).
set -uo pipefail
{ # (bash reads all of this before running it: editing the script can't change runs under way)
cd "$(dirname "$0")/../.."
NAME=$1; ROM=$2; FRAMES=$3; MEASURE=$4; shift 4
QEMU=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
if [ "${NDS_PRESENT_FULL:-0}" = 1 ]; then NDS_PRESENT_EXACT=1; else NDS_PRESENT_EXACT=${NDS_PRESENT_EXACT_60:-0}; fi   # either gate needs the calibrated timings and cycle stamps
if [ -z "${TIMINGS:-}" ] && [ "$NDS_PRESENT_EXACT" = 1 ]; then TIMINGS=$(<tools/speed/present_timings.txt); fi
TIMINGS=${TIMINGS:-fill=118,write=6,word=6,writeback=60}
SPLIT=${SPLIT:-1}
FUNCS=${FUNCS:-30}
B=build/speed-arm
# ENGINE=core measures this repo's own core (root Makefile: make arm-qemu pc plugin) through the fe_api runner
# src/fe/headless_main.c instead of unmodified NooDS: no split runs, base= is not passed.
ENGINE=${ENGINE:-noods}
if [ "$ENGINE" = core ]; then
    SPLIT=0
    # CORE_ARMBIN / CORE_PCBIN: another build of the core (e.g. ev1's build/evprobe, make EVPROBE=1)
    ARMBIN=${CORE_ARMBIN:-build/arm-qemu/nds4nspire.elf} PCBIN=${CORE_PCBIN:-build/pc/nds4nspire-headless} PLUGIN=${CORE_PLUGIN:-build/speed/arm926.so}
    # The core prints only the requested dumps with quiet=0.
    quiet=0
else
    ARMBIN=$B/game_test PCBIN=build/speed-pc/headless PLUGIN=$B/arm926.so
    quiet=1
fi
command -v arm-none-eabi-g++ >/dev/null || { echo "no Ndless toolchain on PATH (. \"\$NSPIRE_TOOLS\")"; exit 1; }
if [ "${NDS_BENCH_PREBUILT:-0}" != 1 ]; then
    if [ "$ENGINE" = core ]; then
        make -s pc arm-qemu plugin QEMU_PLUGIN_DIR="${QEMU%/qemu-arm}" || exit 1
    else
        make -s -f tools/speed/Makefile arm plugin QEMU="$QEMU" || exit 1
    fi
fi
if [ "$ENGINE" = core ] || [ "${NDS_BENCH_PREBUILT:-0}" = 1 ]; then
    [ -x "$PCBIN" ] || { echo "Missing PC reference: $PCBIN" >&2; exit 1; }
fi

RUN=$B/runs/$NAME
mkdir -p "$RUN"
# a run that fails part way leaves no results of an earlier run in RUN for tools/calib/drift.py to take as its own.
# args_state.txt says which frame boot.state was saved after: it goes where this run's state stops being that one (below)
rm -f "$RUN/build" "$RUN/config" "$RUN/nopgo" "$RUN/model.out" "$RUN/report.txt"
echo "$ENGINE" > "$RUN/engine"
if [ -n "${NDS_BENCH_CONFIG:-}" ]; then echo "$NDS_BENCH_CONFIG" > "$RUN/config"; fi   # (bench.sh: the configuration's name)
if [ -n "${NDS_BENCH_NOPGO:-}" ]; then echo "$NDS_BENCH_NOPGO" > "$RUN/nopgo"; fi   # (the modules without their profile)
# the build id as the calculator's log prints it (tools/build_id.sh): tools/calib/drift.py matches the two. Only the
# binary make just built from this tree is known to be that build: here, or by tools/speed/bench.sh, which builds once
# for all its scenes and says which build (NDS_BENCH_BUILD). Another prebuilt binary, or another one (CORE_ARMBIN),
# is "unknown"
if [ "${NDS_BENCH_PREBUILT:-0}" = 1 ]; then
    BUILD_ID=${NDS_BENCH_BUILD:-unknown}
elif [ -n "${CORE_ARMBIN:-}" ]; then
    BUILD_ID=unknown
else
    BUILD_ID=$(sh tools/build_id.sh | sed 's/.*"\(.*\)".*/\1/')
fi
cp "$ARMBIN" "$RUN/game_test" || exit 1
if [ "$ENGINE" != core ]; then cp "$B/game_split" "$RUN/" || exit 1; fi
# Semihosting splits the command line at spaces: plain names
RUN_ROM=$RUN/rom.nds
if [ "${NDS_BENCH_NDZ:-0}" = 1 ]; then RUN_ROM=$RUN/rom.ndz; fi
ln -sfn "$(realpath "$ROM")" "$RUN_ROM" || exit 1
sym() { arm-none-eabi-nm "$1" | awk -v s="$2" '$3 == s {print $1}'; }

# The harness arguments go in files (args=): newlib's semihosting start-up drops a command line of
# more than 255 bytes (libgloss/arm/crt0.S), which the program sees as no arguments at all
args() {   # file, extra harness arguments...
    local f=$1
    shift
    local base=base="$RUN"
    [ "$ENGINE" = core ] && base=
    local dumps=()
    if (( !LCD_RUN )); then dumps+=(dump=$((MEASURE - 1))+$((FRAMES - 1))); fi
    printf '%s\n' measure="$MEASURE" $base "${HARNESS[@]}" quiet="$quiet" "${dumps[@]}" "$@" > "$f"
}
HARNESS=()
STATE=
for a in "$@"; do
    case "$a" in state=*) STATE=${a#state=};; *) HARNESS+=("$a");; esac
done
# The continuous boot command audits the raw LCD trace itself, including any
# missing deliveries before the timing window. The PC referee also records WAV blocks.
BOOT_PCM=${NDS_BOOT_PCM:-}
BOOT_PCM_PRELOAD=${NDS_BOOT_PCM_PRELOAD:-}
unset NDS_BOOT_PCM NDS_BOOT_PCM_PRELOAD
# The optional LCD runner observes the actual pixels. The independent PC referee
# hashes the core's RGB565 output in its own untimed process from boot.
LCD_RUN=0
PC_HARNESS=()
for a in "${HARNESS[@]}"; do
    case "$a" in
        lcd=device) LCD_RUN=1 ;;
        devicehz=*|profclock=*) ;;   # (the present-model runner's own: not the PC referee's)
        *) PC_HARNESS+=("$a") ;;
    esac
done
if [ -n "$BOOT_PCM" ]; then
    if ! [[ $ENGINE == core && $LCD_RUN == 1 && -z $STATE && -r $BOOT_PCM_PRELOAD &&
            $BOOT_PCM =~ ^pcmmark=[0-9a-f]+,pcmbuf=[0-9a-f]+$ ]]; then
        echo "Invalid continuous boot PCM observer configuration" >&2
        exit 1
    fi
fi
if (( LCD_RUN )); then
    if [ "${NDS_PRESENT_WORLD:-0}" = 1 ] && [ "$TIMINGS" != "$(<tools/speed/present_timings.txt)" ]; then
        echo "unsupported World ARM926 memory timings: $TIMINGS" >&2; exit 1
    fi
    if [ "$NDS_PRESENT_EXACT" = 1 ] && [ "$TIMINGS" != "$(<tools/speed/present_timings.txt)" ]; then
        echo "unsupported exact-60 ARM926 memory timings: $TIMINGS" >&2; exit 1
    fi
    printf '%s\n' "$TIMINGS" > "$RUN/lcd-timings.txt"
    # Every source frame, even those the ARM pacer skips.
    for i in "${!PC_HARNESS[@]}"; do
        if [[ ${PC_HARNESS[i]} == render=* ]]; then PC_HARNESS[i]=render=1; fi
    done
    [ "$ENGINE" = core ] && [ -n "$(sym "$RUN/game_test" present_model_sample)" ] ||
        { echo "lcd=device requires the optional present-model ARM ELF" >&2; exit 1; }
fi
if [ -n "$STATE" ]; then
    [ "$MEASURE" -gt "$STATE" ] || { echo "MEASURE ($MEASURE) must be above state=$STATE"; exit 1; }
    [ -x "$PCBIN" ] || { echo "state= needs the PC build ($PCBIN): make -f tools/speed/Makefile pc"; exit 1; }
    if [ -n "${NDS_BENCH_CHECKPOINT:-}" ]; then
        [ -r "$NDS_BENCH_CHECKPOINT" ] || { echo "unreadable checkpoint: $NDS_BENCH_CHECKPOINT" >&2; exit 1; }
        # the run's own boot.state as the checkpoint is still the state args_state.txt describes; another file is not
        if ! [ "$NDS_BENCH_CHECKPOINT" -ef "$RUN/boot.state" ]; then
            rm -f "$RUN/args_state.txt"
            ln -sfn "$(realpath "$NDS_BENCH_CHECKPOINT")" "$RUN/boot.state" || exit 1
        fi
    else
        rm -f "$RUN/boot.state" "$RUN/boot.state.txt"
        sbase=base="$RUN"; [ "$ENGINE" = core ] && sbase=   # the fe_api runner has no base= argument
        printf '%s\n' quiet=1 $sbase "${PC_HARNESS[@]}" savestate="$STATE:$RUN/boot.state" > "$RUN/args_state.txt"
        "$PCBIN" "$RUN_ROM" $((STATE + 1)) args="$RUN/args_state.txt" > "$RUN/state_run.txt" 2>&1 ||
            { cat "$RUN/state_run.txt"; exit 1; }
        grep -h "saved" "$RUN/state_run.txt"
    fi
    HARNESS+=(loadstate="$RUN/boot.state")
else
    rm -f "$RUN/args_state.txt"   # from boot: no state of an earlier run
fi
# fast-model (2026-12-12): the modeled program sees the same strings in every run, whatever the worktree's path, the
# run's NAME or the caller's environment: qemu-arm copies its environment, argv and the program's path onto the
# guest's stack and the harness strings into the guest's memory, and their sizes moved every modeled number
# (DEVNOTES fast-model). So it runs in RUN (cwd) as "./game_test rom.n?? FRAMES args=args.guest", with an empty
# environment, a fixed AT_RANDOM and a fixed exec name (tools/speed/qemu_guest.sh), and it reads the harness file's copy NAME.guest
# (args.guest for args.txt, which keeps the paths the reports check), whose paths are relative to RUN: RUN's own files
# by name, the repo's through the link RUN/r (r/tools/speed/games/...). The plugin's own file arguments are host paths
# (absolute): the guest never sees them.
ROOT=$PWD
ln -sfn "$(realpath --relative-to="$RUN" "$ROOT")" "$RUN/r" || exit 1
guest_args() {   # harness file: its copy NAME.guest with the paths as the guest (cwd RUN) reads them
    local f=$1 line k v out=()
    while IFS= read -r line; do
        k=${line%%=*} v=${line#*=}
        if [[ $line == *=* ]]; then
            if [[ $v == "$RUN" ]]; then v=.
            elif [[ $v == "$RUN"/* ]]; then v=${v#"$RUN"/}
            elif [[ $v == /* && $v == "$ROOT"/* ]]; then v=r/${v#"$ROOT"/}
            elif [[ $v == */* && $v != /* && -e $v ]]; then v=r/$v
            fi
            line=$k=$v
        fi
        out+=("$line")
    done < "$f"
    printf '%s\n' "${out[@]}" > "${f%.txt}.guest"
}
host_path() { if [[ $1 == /* ]]; then echo "$1"; else echo "$ROOT/$1"; fi; }
host_plugin_args() {   # a plugin argument list: values that are relative paths of existing files made absolute
    local a out= IFS=,
    for a in $1; do
        if [[ $a == *=*/* && ${a#*=} != /* && -e ${a#*=} ]]; then a=${a%%=*}=$ROOT/${a#*=}; fi
        out+=${out:+,}$a
    done
    echo "$out"
}
run() {   # binary, plugin output, extra plugin args, harness output, harness args file
    local bin=$1 out=$2 extra=$3 log=$4 afile=$5 mark
    mark=$(sym "$bin" timing_frame_mark)
    guest_args "$afile"
    local gfile=${afile%.txt}.guest
    local cmdline="./${bin#"$RUN"/} ${RUN_ROM#"$RUN"/} $FRAMES args=${gfile#"$RUN"/}"
    [ ${#cmdline} -le 255 ] || { echo "command line over 255 bytes: $cmdline" > "$log"; return 1; }
    local q=$QEMU; [[ $q == */* ]] && q=$(host_path "$q")
    local pargs
    pargs=$(host_plugin_args "$(host_path "$PLUGIN"),mark=$mark,out=$(host_path "$out"),$TIMINGS$extra")
    ( cd "$RUN" && exec "$ROOT/tools/speed/qemu_guest.sh" "$q" -cpu arm926 -plugin "$pargs" -- $cmdline ) > "$log" 2>&1
}

run_plain() {
    args "$RUN/args.txt" out="$RUN/arm"
    # M4 JIT (ENGINE=core): the stale-fetch counter watches the code arenas, which are heap memory: the whole qemu heap
    # (arena_shim_heap) is watched; jit_write_code is the invalidate
    local jx=
    if [ "$ENGINE" = core ] && [ -n "$(sym "$RUN/game_test" jit_write_code)" ]; then
        local hl hs
        read -r hl hs < <(arm-none-eabi-nm -S "$RUN/game_test" | awk '$4 == "arena_shim_heap" {print $1, $2}')
        jx=",jitlo=$hl,jithi=$(printf '%x' $((0x$hl + 0x$hs))),inval=$(sym "$RUN/game_test" jit_write_code)"
    fi
    # M7: the SRAM mover tells the plugin which lines fill from SRAM (src/core/sram/sram.c sram_model_mark; never
    # called with sram=0)
    [ "$ENGINE" = core ] && [ -n "$(sym "$RUN/game_test" sram_model_mark)" ] && jx="$jx,fastmark=$(sym "$RUN/game_test" sram_model_mark)"
    if (( LCD_RUN )); then jx="$jx,presentmark=$(sym "$RUN/game_test" present_model_sample),presentwait=$(sym "$RUN/game_test" present_model_wait)"; fi
    # dec12-calib: the logger's buckets on the model's clock (the runner's profclock=1)
    # (or make arm-autotest's: a timed job of the calculator autotest, no lcd=device)
    if [ -n "$(sym "$RUN/game_test" prof_model_clock_hook)" ]; then jx="$jx,profclock=$(sym "$RUN/game_test" prof_model_clock_hook)"; fi
    if (( LCD_RUN )) && [ "$NDS_PRESENT_EXACT" = 1 ]; then jx+=",presentcycles=1"; fi
    if [ -n "$BOOT_PCM" ]; then jx+=",$BOOT_PCM,presentcycles=1"; fi
    run "$RUN/game_test" "$RUN/model.out" "$jx" "$RUN/run.txt" "$RUN/args.txt"
}
run_split() {   # 7 or 9: the CPU whose instructions are bracketed
    args "$RUN/args$1.txt" bracket=$1 out="$RUN/arm_split$1"
    run "$RUN/game_split" "$RUN/split$1.out" \
        ",rstart=$(sym "$RUN/game_split" speed_cpu_begin),rend=$(sym "$RUN/game_split" speed_cpu_end)" \
        "$RUN/split$1_run.txt" "$RUN/args$1.txt"
}
# The independent PC referee (from boot, untimed) runs beside the ARM model: the two write disjoint files in RUN
# (pc_*, args_pc.txt, pc.wav / arm_*, run.txt, model.out*) and nothing reads the other's output until both are done.
# PC_CONCURRENT=0 runs it after the model, as before 2026-12-12 (fast-gates: the same files either way).
pc_referee() {   # (a subshell: HARNESS and MEASURE change for the PC run only)
    HARNESS=("${PC_HARNESS[@]}")   # from boot: no loadstate=
    if (( LCD_RUN )); then HARNESS+=(hash=565); fi
    pc_env=()
    if [ -n "$BOOT_PCM" ]; then
        pc_env=(env LD_PRELOAD="$BOOT_PCM_PRELOAD" PCM_WAV="$RUN/pc.wav" PCM_BLOCKS="$RUN/pc.blocks")
        HARNESS+=(wav="$RUN/pc.wav")
        # The host harness writes WAV samples only before its measure mark.
        MEASURE=$FRAMES
    fi
    args "$RUN/args_pc.txt" out="$RUN/pc"
    exec "${pc_env[@]}" "$PCBIN" "$RUN_ROM" "$FRAMES" args="$RUN/args_pc.txt" > "$RUN/pc_run.txt" 2>&1   # (exec: the trap stops it)
}
PC_PID=
trap '[ -n "$PC_PID" ] && kill "$PC_PID" 2>/dev/null' EXIT
if [ -x "$PCBIN" ] && [ "${PC_CONCURRENT:-1}" = 1 ]; then
    ( pc_referee ) & PC_PID=$!
fi
if [ "$SPLIT" = 1 ]; then
    run_plain & P1=$!
    run_split 7 & P2=$!
    run_split 9 & P3=$!
    wait $P1 || { cat "$RUN/run.txt"; exit 1; }
    wait $P2 || { cat "$RUN/split7_run.txt"; exit 1; }
    wait $P3 || { cat "$RUN/split9_run.txt"; exit 1; }
else
    run_plain || { cat "$RUN/run.txt"; exit 1; }
fi
arm-none-eabi-nm -n -C "$RUN/game_test" > "$RUN/symbols.txt"
# M4 JIT: the arenas are heap memory without symbols: jit9_code / jit7_code and the stubs' copies from the run's
# "jit:" lines (tools/cpu/jit_syms.py)
[ "$ENGINE" = core ] && python3 tools/cpu/jit_syms.py "$RUN/run.txt" "$RUN/game_test" >> "$RUN/symbols.txt"
grep -v "^frame " "$RUN/run.txt" | head -5
if [ -x "$PCBIN" ] && [ "${PC_CONCURRENT:-1}" != 1 ]; then
    ( pc_referee ) & PC_PID=$!
fi
checkpoint() {
    awk -v frame="$1" -v engine="$ENGINE" '
        $1 == "frame" && $2 == frame {
            if (engine == "core" && $3 ~ /^top=([[:xdigit:]]{8}|-)$/ && $4 ~ /^bottom=([[:xdigit:]]{8}|-)$/)
                print $3, $4
            if (engine != "core" && $7 == "hash" && $8 ~ /^[[:xdigit:]]{8}$/)
                print $8
        }' "$2"
}
if [ -n "$PC_PID" ]; then
    wait "$PC_PID" || { cat "$RUN/pc_run.txt"; exit 1; }
    PC_PID=
fi
if [ -n "$BOOT_PCM" ]; then exit 0; fi
if [ -x "$PCBIN" ] && (( !LCD_RUN )); then
    checkpoints=($((FRAMES - 1)))
    if (( MEASURE > 0 && MEASURE < FRAMES )); then checkpoints=($((MEASURE - 1)) "${checkpoints[@]}"); fi
    skipped=0
    for frame in "${checkpoints[@]}"; do
        arm=$(checkpoint "$frame" "$RUN/run.txt")
        pc=$(checkpoint "$frame" "$RUN/pc_run.txt")
        if [ -z "$arm" ] || [ "$arm" != "$pc" ]; then
            echo "Frame $frame pictures missing or different (ARM '$arm', PC '$pc')" >&2
            exit 1
        fi
        if [ "$arm" = "top=- bottom=-" ]; then skipped=$((skipped + 1)); fi
    done
    if (( skipped )); then
        echo "frames ${checkpoints[*]}: $((${#checkpoints[@]} - skipped)) matched pictures, $skipped matched skipped frames"
    else
        echo "frames ${checkpoints[*]}: the ARM build's pictures match the PC build's"
    fi
fi
# PNG copies of the ARM build's dumps, for viewing (needs Python's PIL; skipped without it)
python3 -c 'import sys
from PIL import Image
for f in sys.argv[1:]: Image.open(f).save(f[:-4] + ".png")' "$RUN"/arm_f*.ppm 2>/dev/null || true
python3 tools/speed/speed_report.py "$RUN" "$FUNCS" | tee "$RUN/report.txt" || exit 1
echo "$BUILD_ID" > "$RUN/build"   # (written last: the run's results are all there)
if (( LCD_RUN )); then
    read -r every mhz < <(sed -n 's/^device_hud divisor=\([0-9]*\) mhz=\([0-9]*\) .*/\1 \2/p' "$RUN/run.txt")
    build/present-model/check-pacer "$RUN/model.out.pictures" "$every" || exit 1
    world=()
    if [ "${NDS_PRESENT_WORLD:-0}" = 1 ]; then world+=(--world); fi
    if [ "${NDS_PRESENT_EXACT_60:-0}" = 1 ]; then world+=(--exact-60); fi
    if [ "${NDS_PRESENT_FULL:-0}" = 1 ]; then world+=(--full-speed); fi
    python3 tools/speed/present_report.py "$RUN" "$MEASURE" "$FRAMES" "$every" "$mhz" "${world[@]}" | tee "$RUN/lcd-report.txt"
    exit ${PIPESTATUS[0]}
fi

# ANNOTATE='SYMBOL ...' (mangled, as arm-none-eabi-nm prints them): those functions' instructions
# with how many times a frame each ran
for s in ${ANNOTATE:-}; do
    arm-none-eabi-objdump -d --no-show-raw-insn --disassemble="$s" "$RUN/game_test" |
    python3 -c '
import sys, re
lines = open(sys.argv[1]).read().split("\n")
start = lines.index("pcs")
nframes = len([l for l in lines[:start] if l.startswith("frame_insns ")][0].split()) - 1
counts = {}
for l in lines[start + 1:]:
    if l.strip():
        pc, n, c = l.split()
        counts[int(pc, 16)] = (int(n), int(c))
total = 0
for l in sys.stdin:
    m = re.match(r"\s*([0-9a-f]+):\s*(.*)", l)
    if m:
        n, c = counts.get(int(m.group(1), 16), (0, 0))
        total += n
        print("%9.0f %9.0f  %s" % (n / nframes, c / nframes, l.strip()))
    elif l.strip().endswith(">:"):
        print(l.strip())
print("%9.0f  in all (instructions, model cycles per frame)" % (total / nframes))' "$RUN/model.out"
done
exit 0
}
