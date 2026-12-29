#!/usr/bin/env bash
# smackdthemehook/build.sh
# Build SmackdThemeHook.prx (GoldHEN [default] plugin: in-game custom notifications + SceShellUI auto-boot)
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

: "${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to your OpenOrbis PS4 toolchain root}"
TC="$OO_PS4_TOOLCHAIN"

if [ ! -s "$TC/lib/crtprx.o" ] || [ ! -s "$TC/lib/libGoldHEN_Hook.a" ]; then
    echo "GoldHEN Plugin SDK not found in $TC (run tools/ci/setup_goldhen_sdk.sh)" >&2
    exit 1
fi

OUT="smackdthemehook/build"
rm -rf "$OUT"
mkdir -p "$OUT"

CXXFLAGS=(
    --target=x86_64-pc-freebsd12-elf
    -std=c++17
    -O2
    -Wall -Wextra -Wno-unused-parameter -Wno-unused-function
    -fPIC
    -funwind-tables -fasynchronous-unwind-tables
    -fno-exceptions -fno-rtti -fno-threadsafe-statics
    -D__ORBIS__ -D__PS4__ -D_POSIX_C_SOURCE=200809L
    -isysroot "$TC"
    -isystem "$TC/include"
    -I"$TC/include/GoldHEN"
    -Ithememanager
)

echo "== 1/3 Compile SmackdThemeHook =="
clang++ "${CXXFLAGS[@]}" -c smackdthemehook/src/main.cpp -o "$OUT/main.o"

echo "== 2/3 Link SmackdThemeHook.elf (vaddr 0 single-segment) =="
ld.lld -m elf_x86_64 -pie --script "$TC/link.x" --eh-frame-hdr -e _init \
    -z max-page-size=0x4000 -z common-page-size=0x4000 --no-rosegment \
    "$OUT/main.o" \
    -L"$TC/lib" -lGoldHEN_Hook -lSceSysmodule -lScePad -lSceLibcInternal -lkernel \
    "$TC/lib/crtprx.o" \
    -o "$OUT/SmackdThemeHook.elf"

echo "== 3/3 Package SmackdThemeHook.prx =="
"$TC/bin/linux/create-fself" -in="$OUT/SmackdThemeHook.elf" -out="$OUT/SmackdThemeHook.oelf" \
    --lib "$OUT/SmackdThemeHook.prx" --paid 0x3800000000000011

python3 - "$OUT/SmackdThemeHook.elf" <<'PY'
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

ls -lh "$OUT/SmackdThemeHook.prx"
