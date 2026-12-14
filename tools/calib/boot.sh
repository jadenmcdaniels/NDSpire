#!/bin/bash
if [ -z "$CAPMEM_IN" ]; then d=$(cd "$(dirname "$0")" && pwd); exec "$d/../capmem.sh" "$0" "$@"; fi
# Run one continuous ARM model and one independent PC referee from power-on.
# BOOT_SNDHLE=N (optional): both replays get sndhle=N (the audible SND HLE's key; the audit expects it then).
# BOOT_SNDHLE=default (integ/r3): N is the calculator's default, CONFIG_SNDHLE_DEFAULT in src/app/config.h (what a
# settings block without the key gets; the replays are the core, whose own default is 0, so it is passed as sndhle=N).
set -euo pipefail
cd "$(dirname "$0")/../.."
if [[ ${BOOT_SNDHLE:-} == default ]]; then
    BOOT_SNDHLE=$(sed -n 's/^#define CONFIG_SNDHLE_DEFAULT \([0-9]\)$/\1/p' src/app/config.h)
    [[ $BOOT_SNDHLE =~ ^[0-3]$ ]] || { echo "CONFIG_SNDHLE_DEFAULT not found in src/app/config.h" >&2; exit 2; }
    echo "BOOT_SNDHLE=default: sndhle=$BOOT_SNDHLE (src/app/config.h CONFIG_SNDHLE_DEFAULT)"
    export BOOT_SNDHLE
fi
if [[ $# != 3 || ! $1 =~ ^[a-zA-Z0-9_-]{1,32}$ ]]; then
    echo "Usage: tools/calib/boot.sh LABEL EXISTING_PLATINUM_NDZ ARCHIVED_CALCULATOR_LOG" >&2
    exit 2
fi
label=$1
# PROFCLOCK=0 (logger off, as in play), 1 or 2 (default: gameplay buckets, the archived audits' setting)
profclock=${PROFCLOCK:-2}
[[ $profclock =~ ^[012]$ ]] || { echo "PROFCLOCK must be 0, 1 or 2" >&2; exit 2; }
fixture=$(realpath "$2")
archive=$(realpath "$3")
if ! command -v arm-none-eabi-nm >/dev/null; then . "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"; fi
export TMPDIR="$PWD/build/tmp"
mkdir -p "$TMPDIR" build/speed-arm/runs
run=build/speed-arm/runs/$label
mkdir "$run"
echo "Continuous boot evidence: $run"

# Complete configuration and binding checks before starting either replay.
python3 tools/calib/boot.py preflight "$fixture" "$archive"
make_options=()
if [[ -n ${QEMU:-} ]]; then make_options+=(QEMU_PLUGIN_DIR="$(dirname "$QEMU")"); fi
make -s -j2 calib-model "${make_options[@]}" \
    >"$run/build.log" 2>&1 || { cat "$run/build.log" >&2; exit 1; }
export CORE_ARMBIN=build/calib-model/nds4nspire.elf CORE_PCBIN=build/calib-model/headless
pc_symbols=$(nm -D "$CORE_PCBIN")
for symbol in fopen fwrite fclose '(printf|__printf_chk)'; do
    if ! grep -Eq "[[:space:]]U ${symbol}(@|$)" <<<"$pc_symbols"; then
        echo "Unsupported PC runner: missing dynamic $symbol for frame PCM capture" >&2
        exit 2
    fi
done
# The PC WAV hook is private to this run and never replaces the stock plugin.
gcc -Wall -Wextra -Werror -O2 -shared -fPIC tools/calib/pcm_fwrite.c -o "$run/pcm_fwrite.so" -ldl
python3 tools/calib/boot.py bind "$CORE_ARMBIN" >"$run/observer-bindings.txt"
NDS_BOOT_PCM=$(cat "$run/observer-bindings.txt")
export NDS_BOOT_PCM
export NDS_BOOT_PCM_PRELOAD="$PWD/$run/pcm_fwrite.so"
export ENGINE=core NDS_BENCH_PREBUILT=1 NDS_BENCH_NDZ=1
export TIMINGS="$(cat tools/calib/stream_timings.txt)"
unset NDS_PRESENT_FULL NDS_PRESENT_WORLD NDS_PRESENT_EXACT_60 NDS_BENCH_CHECKPOINT
sha256sum "$CORE_ARMBIN" "$CORE_PCBIN" "${CORE_PLUGIN:-build/speed/arm926.so}" "$fixture" \
    tools/speed/games/plat-walk-long.keys tools/calib/stream_timings.txt "$archive" >"$run/inputs.sha256"

tools/speed/calc_speed.sh "$label" "$fixture" 20308 19091 \
    args=tools/speed/games/plat-walk-long.keys r3d=fast shown=top render=1 slices=1 jit=1 geomskip=1 \
    spusilent=0 audio=1 out565=1 sram=2 lcd=device devicehz=396 profclock=$profclock rom=stream cache=2304 \
    ${BOOT_SNDHLE:+sndhle=$BOOT_SNDHLE} \
    >"$run/launch.log" 2>&1 || { cat "$run/launch.log" >&2; exit 1; }
python3 -u tools/calib/boot.py audit "$run" "$archive" 2>&1 | tee "$run/boot-audit.txt"
