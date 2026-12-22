#!/bin/bash
# tools/calib/memprobe.sh [TIMINGS]: the memory kernels of src/fe/autotest_probe.c under the speed model (after make
# arm-autotest plugin). TIMINGS: the plugin's, default tools/calib/measured_timings.txt. tools/calib/memprobe.py compares
# its output with the calculator's (the job "memprobe 1").
set -eu
cd "$(dirname "$0")/../.."
T=${1:-$(cat tools/calib/measured_timings.txt)}
Q=${QEMU:-$HOME/nspire/build/tools/qemu-plugins/qemu-10.2.1/build/qemu-arm}
E=build/arm-autotest/nds4nspire.elf
[ -x "$(command -v arm-none-eabi-nm)" ] || { echo "no arm-none-eabi-nm: source the SDK environment" >&2; exit 1; }
sym() { arm-none-eabi-nm "$E" | awk -v s="$1" '$3 == s { print "0x" $1 }'; }
O=$(mktemp); trap 'rm -f "$O"' EXIT
tools/speed/qemu_guest.sh "$Q" -cpu arm926 -plugin "$PWD/build/speed/arm926.so,mark=$(sym timing_frame_mark),profclock=$(sym prof_model_clock_hook),out=$O,$T" -- "$E" memprobe 1
