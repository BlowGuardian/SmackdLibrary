#!/usr/bin/env bash
# smackdthemeshell/build.sh
# Build SmackdThemeShell.prx (GoldHEN PRX loaded into SceShellUI) with 16KB LOAD alignment and EH_FRAME.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

: "${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to your OpenOrbis PS4 toolchain root}"
TC="$OO_PS4_TOOLCHAIN"

if [ ! -s "$TC/lib/crtprx.o" ] || [ ! -s "$TC/lib/libGoldHEN_Hook.a" ]; then
    echo "GoldHEN Plugin SDK not found in $TC (run tools/ci/setup_goldhen_sdk.sh)" >&2
    exit 1
fi

OUT="smackdthemeshell/build"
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

echo "== 1/3 Compile SmackdThemeShell =="
clang++ "${CXXFLAGS[@]}" -c smackdthemeshell/src/main.cpp -o "$OUT/main.o"

echo "== 2/3 Link SmackdThemeShell.elf (16KB pages, single-segment vaddr 0) =="
ld.lld -m elf_x86_64 -pie --script "$TC/link.x" --eh-frame-hdr -e _init \
    -z max-page-size=0x4000 -z common-page-size=0x4000 --no-rosegment \
    "$OUT/main.o" \
    -L"$TC/lib" -lGoldHEN_Hook -lSceSysmodule -lSceLibcInternal -lkernel \
    "$TC/lib/crtprx.o" \
    -o "$OUT/SmackdThemeShell.elf"

echo "== 3/3 Package SmackdThemeShell.prx =="
"$TC/bin/linux/create-fself" -in="$OUT/SmackdThemeShell.elf" -out="$OUT/SmackdThemeShell.oelf" \
    --lib "$OUT/SmackdThemeShell.prx" --paid 0x3800000000000011

python3 - "$OUT/SmackdThemeShell.elf" <<'PY'
import struct, sys
d = open(sys.argv[1], 'rb').read()
phoff = struct.unpack('<Q', d[32:40])[0]
phent = struct.unpack('<H', d[54:56])[0]
phnum = struct.unpack('<H', d[56:58])[0]
loads = []
has_eh = False
for i in range(phnum):
    p_type, p_flags, p_off, p_vaddr, p_paddr, p_filesz, p_memsz, p_align = struct.unpack(
        '<IIQQQQQQ', d[phoff + i * phent : phoff + (i + 1) * phent]
    )
    if p_type == 1:
        loads.append((p_vaddr, p_align))
    elif p_type == 0x6474E550: # PT_GNU_EH_FRAME
        has_eh = True
print('LOAD segments:', [(hex(v), hex(a)) for v, a in loads], 'EH_FRAME:', has_eh)
assert loads and loads[0][0] == 0, f'Expected base vaddr 0, got {loads}'
assert all(a == 0x4000 for _, a in loads), f'Expected 16KB page align, got {loads}'
assert has_eh, 'Missing PT_GNU_EH_FRAME'
PY

ls -lh "$OUT/SmackdThemeShell.prx"
