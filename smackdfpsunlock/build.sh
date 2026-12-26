#!/bin/bash
# smackdfpsunlock/build.sh - build SmackdFPSUnlock.prx (GoldHEN universal FPS unlocker plugin)
set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [ -z "${OO_PS4_TOOLCHAIN:-}" ]; then
    echo "OO_PS4_TOOLCHAIN environment variable is not set." >&2
    exit 1
fi

if [ "${1:-}" = "clean" ]; then
    rm -rf build
    echo "Cleaned."
    exit 0
fi

cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=cmake/oo-ps4-toolchain.cmake
cmake --build build -j"$(nproc 2>/dev/null || echo 4)"

test -s build/SmackdFPSUnlock.prx
ls -l build/SmackdFPSUnlock.prx
