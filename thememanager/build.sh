#!/usr/bin/env bash
# thememanager/build.sh
# Build SmackdThemes_v01.06.pkg (SMKD00005) bundling SmackdThemeShell.prx + SmackdThemeHook.prx + real Xbox 360 / NiNJA PNGs.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

: "${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to your OpenOrbis PS4 toolchain root}"
TC="$OO_PS4_TOOLCHAIN"
PKGTOOL="$TC/bin/linux/PkgTool.Core"

VERSION="01.06"
TITLE="#GetSmackd Themes"
TITLE_ID="SMKD00005"
CONTENT_ID="IV0000-SMKD00005_00-SMACKDTHEMES0000"
PKG_OUT="SmackdThemes_v${VERSION}.pkg"
BUILD_DIR="build/thememanager"
OBJ="$BUILD_DIR/obj"
STAGE="$BUILD_DIR/pkg"

rm -rf "$BUILD_DIR"
mkdir -p "$OBJ" "$STAGE/sce_sys/about" "$STAGE/sce_module" "$STAGE/assets/fonts" "$STAGE/assets/x360"

echo "== 1/4 Generate branding & verify real Xbox 360 / NiNJA PNG assets =="
python3 thememanager/gen_branding.py

REQUIRED_X360_ASSETS=(
    x360_orb.png
    x360_trophy.png
    bg_nxe.png
    bg_blades.png
    bg_ninja.png
    crest_ninja.png
    orb_ninja.png
)
for asset in "${REQUIRED_X360_ASSETS[@]}"; do
    if [ ! -s "assets/x360/${asset}" ]; then
        echo "Missing required real asset: assets/x360/${asset}" >&2
        exit 1
    fi
done

echo "== 2/4 Compile SmackdThemes objects =="
CXXFLAGS=(
    --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wextra
    -D__ORBIS__ -D__PS4__ -D_POSIX_C_SOURCE=200809L
    -isysroot "$TC" -isystem "$TC/include" -isystem "$TC/include/c++/v1"
    -std=c++17 -Isrc -Ithememanager -Ithird_party/stb
)

compile_one() {
    clang++ "${CXXFLAGS[@]}" -c "$1" -o "$OBJ/$2"
}

compile_one thememanager/main.cpp main.o
compile_one thememanager/theme_config.cpp theme_config.o
compile_one thememanager/update.cpp update.o
compile_one src/installer.cpp installer.o
compile_one src/sha256.cpp sha256.o
compile_one src/canvas.cpp canvas.o
compile_one src/ime.cpp ime.o
compile_one src/system.cpp system.o
compile_one src/log.cpp log.o
compile_one src/platform_ps4.cpp platform_ps4.o
compile_one src/libc_locks.cpp libc_locks.o

echo "== 3/4 Link eboot.bin =="
ld.lld "$OBJ/main.o" "$OBJ/theme_config.o" "$OBJ/update.o" "$OBJ/installer.o" "$OBJ/sha256.o" \
    "$OBJ/canvas.o" "$OBJ/ime.o" "$OBJ/system.o" "$OBJ/log.o" "$OBJ/platform_ps4.o" "$OBJ/libc_locks.o" \
    -o "$BUILD_DIR/thememanager.elf" \
    --wrap=malloc --wrap=free --wrap=calloc --wrap=realloc --wrap=posix_memalign --wrap=memalign \
    --wrap=fopen --wrap=fdopen --wrap=fclose --wrap=fflush --wrap=__cxa_atexit \
    -m elf_x86_64 -pie --script "$TC/link.x" --eh-frame-hdr \
    -L"$TC/lib" \
    -ljbc -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz \
    -lSceVideoOut -lSceSysmodule -lSceFreeType -lScePad -lSceUserService \
    -lSceLncUtil -lSceSystemService -lSceNet -lSceNetCtl -lSceImeDialog \
    -lc -lkernel -lc++ -lSceLibcInternal \
    "$TC/lib/crt1.o"

"$TC/bin/linux/create-fself" -in="$BUILD_DIR/thememanager.elf" -out="$BUILD_DIR/thememanager.oelf" \
    --eboot "$STAGE/eboot.bin" --paid 0x3800000000000011

if command -v llvm-nm-18 >/dev/null 2>&1; then NM="llvm-nm-18"; else NM="llvm-nm"; fi
"$NM" -u "$BUILD_DIR/thememanager.elf" | tee "$BUILD_DIR/undef.txt"

echo "== 4/4 Stage & package ${PKG_OUT} =="
cp thememanager/icon0.png "$STAGE/sce_sys/icon0.png"
cp thememanager/pic1.png  "$STAGE/sce_sys/pic1.png"
cp assets/fonts/NotoSans-Regular.ttf "$STAGE/assets/fonts/NotoSans-Regular.ttf"

SHELL_PRX="$ROOT/smackdthemeshell/build/SmackdThemeShell.prx"
HOOK_PRX="$ROOT/smackdthemehook/build/SmackdThemeHook.prx"
if [ ! -s "$SHELL_PRX" ] || [ ! -s "$HOOK_PRX" ]; then
    echo "Missing SmackdThemeShell.prx or SmackdThemeHook.prx; build PRXs first" >&2
    exit 1
fi
cp "$SHELL_PRX" "$STAGE/assets/SmackdThemeShell.prx"
cp "$HOOK_PRX"  "$STAGE/assets/SmackdThemeHook.prx"

UPDATER_ELF="$ROOT/thememanager/updater/updater.elf"
if [ ! -s "$UPDATER_ELF" ]; then
    echo "Missing $UPDATER_ELF; build thememanager/updater first (make -C thememanager/updater)" >&2
    exit 1
fi
cp "$UPDATER_ELF" "$STAGE/assets/updater.elf"

RIGHT_PATH="$(find "$TC" -name right.sprx 2>/dev/null | head -n1 || true)"
LIBC_PRX="$(find "$TC" -name libc.prx 2>/dev/null | head -n1 || true)"
FIOS_PRX="$(find "$TC" -name libSceFios2.prx 2>/dev/null | head -n1 || true)"
if [ -z "$RIGHT_PATH" ] || [ -z "$LIBC_PRX" ] || [ -z "$FIOS_PRX" ]; then
    echo "Missing right.sprx, libc.prx or libSceFios2.prx in toolchain" >&2
    exit 1
fi
cp "$RIGHT_PATH" "$STAGE/sce_sys/about/right.sprx"
cp "$LIBC_PRX"   "$STAGE/sce_module/libc.prx"
cp "$FIOS_PRX"   "$STAGE/sce_module/libSceFios2.prx"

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

FILES=(eboot.bin sce_sys/param.sfo sce_sys/icon0.png sce_sys/pic1.png
    sce_sys/about/right.sprx sce_module/libc.prx sce_module/libSceFios2.prx
    assets/fonts/NotoSans-Regular.ttf assets/SmackdThemeShell.prx assets/SmackdThemeHook.prx assets/updater.elf)

for asset in "${REQUIRED_X360_ASSETS[@]}"; do
    cp "assets/x360/${asset}" "$STAGE/assets/x360/${asset}"
    FILES+=("assets/x360/${asset}")
done

(
    cd "$STAGE"
    python3 "$ROOT/tools/make_gp4.py" --out pkg.gp4 --content-id "$CONTENT_ID" "${FILES[@]}"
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
