#!/usr/bin/env bash
# launcher/build.sh
# Build the Smackd 1405 Launcher PKG. It opens https://1405.smackd.xyz in the PS4 system browser.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

: "${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to your OpenOrbis PS4 toolchain root}"
TC="$OO_PS4_TOOLCHAIN"
PKGTOOL="$TC/bin/linux/PkgTool.Core"

VERSION="01.00"
TITLE="Smackd 1405"
TITLE_ID="SMKD00002"
CONTENT_ID="IV0000-SMKD00002_00-SMACKD1405LAUNCH"
PKG_OUT="Smackd1405Launcher_v${VERSION}.pkg"
STAGE="build/launcher/pkg"

rm -rf build/launcher
mkdir -p build/launcher "$STAGE/sce_sys/about" "$STAGE/sce_module"

echo "== 1/3 Compile launcher eboot =="
clang --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wextra \
    -D__ORBIS__ -D__PS4__ -D_POSIX_C_SOURCE=200809L \
    -isysroot "$TC" -isystem "$TC/include" \
    -c launcher/main.c -o build/launcher/main.o
ld.lld build/launcher/main.o -o build/launcher/launcher.elf \
    -m elf_x86_64 -pie --script "$TC/link.x" --eh-frame-hdr \
    -L"$TC/lib" -lSceUserService -lSceSystemService -lc -lkernel -lSceLibcInternal \
    "$TC/lib/crt1.o"
"$TC/bin/linux/create-fself" -in=build/launcher/launcher.elf -out=build/launcher/launcher.oelf \
    --eboot "$STAGE/eboot.bin" --paid 0x3800000000000011

echo "== 2/3 Stage pkg files =="
cp sce_sys/icon0.png sce_sys/pic1.png "$STAGE/sce_sys/"
RIGHT_PATH="$(find "$TC" -name right.sprx 2>/dev/null | head -n1 || true)"
if [ -n "$RIGHT_PATH" ]; then
    cp "$RIGHT_PATH" "$STAGE/sce_sys/about/right.sprx"
fi
for mod in libc.prx libSceFios2.prx; do
    MOD_PATH="$(find "$TC" -name "$mod" 2>/dev/null | head -n1 || true)"
    if [ -n "$MOD_PATH" ]; then
        cp "$MOD_PATH" "$STAGE/sce_module/${mod}"
    fi
done

"$PKGTOOL" sfo_new "$STAGE/sce_sys/param.sfo"
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" APP_TYPE --type Integer --maxsize 4 --value 1
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" APP_VER --type Utf8 --maxsize 8 --value "$VERSION"
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" ATTRIBUTE --type Integer --maxsize 4 --value 0
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" CATEGORY --type Utf8 --maxsize 4 --value gd
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" CONTENT_ID --type Utf8 --maxsize 48 --value "$CONTENT_ID"
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" SYSTEM_VER --type Integer --maxsize 4 --value 0
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" TITLE --type Utf8 --maxsize 128 --value "$TITLE"
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" TITLE_ID --type Utf8 --maxsize 12 --value "$TITLE_ID"
"$PKGTOOL" sfo_setentry "$STAGE/sce_sys/param.sfo" VERSION --type Utf8 --maxsize 8 --value "$VERSION"

FILES=(eboot.bin sce_sys/param.sfo sce_sys/icon0.png sce_sys/pic1.png)
if [ -f "$STAGE/sce_sys/about/right.sprx" ]; then
    FILES+=(sce_sys/about/right.sprx)
fi
for prx in "$STAGE"/sce_module/*.prx; do
    if [ -f "$prx" ]; then
        FILES+=("sce_module/$(basename "$prx")")
    fi
done

(
    cd "$STAGE"
    python3 "$ROOT/tools/make_gp4.py" --out pkg.gp4 --content-id "$CONTENT_ID" "${FILES[@]}"

    echo "== 3/3 Build and validate ${PKG_OUT} =="
    "$PKGTOOL" pkg_build pkg.gp4 .
    mv -f "${CONTENT_ID}.pkg" "${PKG_OUT}"
    "$PKGTOOL" pkg_validate "${PKG_OUT}" | tee validate.log
    if grep -qiE "fail|error|invalid" validate.log; then
        echo "pkg_validate reported errors" >&2
        exit 1
    fi
)

mkdir -p dist
cp "$STAGE/${PKG_OUT}" "dist/${PKG_OUT}"
(cd dist && sha256sum "${PKG_OUT}" > "${PKG_OUT}.sha256" && cat "${PKG_OUT}.sha256")
