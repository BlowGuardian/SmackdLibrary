#!/usr/bin/env bash
# smackdthemeshell/build.sh
# Build SmackdThemeShell.prx (GoldHEN PRX loaded into SceShellUI) via OrbisTargets CMake.
set -euo pipefail
cd "$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if [ -z "${OO_PS4_TOOLCHAIN:-}" ]; then
    echo "OO_PS4_TOOLCHAIN environment variable is not set." >&2
    exit 1
fi

rm -rf build
cmake -B build -S . -DCMAKE_TOOLCHAIN_FILE=../smackdnotify/cmake/oo-ps4-toolchain.cmake
cmake --build build -j"$(nproc 2>/dev/null || echo 4)"

test -s build/SmackdThemeShell.prx
python3 - build/SmackdThemeShell.elf <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read()
phoff = struct.unpack('<Q', d[32:40])[0]
phent = struct.unpack('<H', d[54:56])[0]
phnum = struct.unpack('<H', d[56:58])[0]
loads = [
    struct.unpack('<IIQQQQQQ', d[phoff + i * phent : phoff + (i + 1) * phent])[3]
    for i in range(phnum)
    if struct.unpack('<I', d[phoff + i * phent : phoff + i * phent + 4])[0] == 1
]
print('LOAD vaddrs:', [hex(v) for v in loads])
assert loads and loads[0] == 0, f'Expected base vaddr 0, got {loads}'
PY
ls -lh build/SmackdThemeShell.prx
