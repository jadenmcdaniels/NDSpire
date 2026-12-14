#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")/.."
if [ -z "${CAPMEM_IN:-}" ]; then exec tools/capmem.sh "$0" "$@"; fi
. "${NSPIRE_TOOLS:-$HOME/nspire/build/env.sh}"
export TMPDIR="$PWD/build/tmp"
mkdir -p "$TMPDIR"
build=$(mktemp -d build/tmp/gpu-deps.XXXXXX)
memory=src/noods/core/memory/memory
# Use the spelling GCC records for this transitive include in memory.d.
header=src/noods/core/memory/../gpu/gpu.h
objects=()
for target in pc arm-qemu tns; do
    objects+=("$build/$target/obj-block/$memory.o")
done
make -s -j2 BUILD="$build" "${objects[@]}"

failures=0
for object in "${objects[@]}"; do
    dep=${object%.o}.d
    make -s -q BUILD="$build" "$object"
    status=0
    make -s -q -W "$header" BUILD="$build" "$object" || status=$?
    if (( status != 1 )); then
        echo "Expected the gpu.h edit to invalidate $object (make status $status)" >&2
        exit 1
    fi

    # Simulate an object cache that retained the object but lost its depfile.
    mv "$dep" "$dep.saved"
    make -s BUILD="$build" "$object"
    if ! cmp -s "$dep.saved" "$dep"; then
        echo "Failed to regenerate $dep" >&2
        failures=$((failures + 1))
        continue
    fi
    make -s -q BUILD="$build" "$object"
    echo "Recovered absent dependency file for $object"
done
(( failures == 0 ))
