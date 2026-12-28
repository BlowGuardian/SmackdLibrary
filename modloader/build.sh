#!/usr/bin/env bash
# modloader/build.sh
# Build the Smackd Mod Loader PKG. It lists installed games and local mods, then writes GoldHEN plugins.ini.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"

: "${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to your OpenOrbis PS4 toolchain root}"
TC="$OO_PS4_TOOLCHAIN"
PKGTOOL="$TC/bin/linux/PkgTool.Core"

VERSION="01.36"
TITLE="#GetSmackd Mods"
TITLE_ID="SMKD00003"
CONTENT_ID="IV0000-SMKD00003_00-SMACKDMODLOADER0"
PKG_OUT="SmackdModLoader_v${VERSION}.pkg"
BUILD_DIR="build/modloader"
OBJ="$BUILD_DIR/obj"
STAGE="$BUILD_DIR/pkg"

rm -rf "$BUILD_DIR"
mkdir -p "$OBJ" "$STAGE/sce_sys/about" "$STAGE/sce_module" "$STAGE/assets/fonts"

echo "== 1/4 Compile mod loader objects =="
CFLAGS=(
    --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wextra
    -D__ORBIS__ -D__PS4__ -D_POSIX_C_SOURCE=200809L
    -isysroot "$TC" -isystem "$TC/include" -Ithird_party/cjson
)
CXXFLAGS=(
    --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -Wall -Wextra
    -D__ORBIS__ -D__PS4__ -D_POSIX_C_SOURCE=200809L
    -isysroot "$TC" -isystem "$TC/include" -isystem "$TC/include/c++/v1"
    -std=c++17 -Isrc -Imodloader -Ithird_party/stb -Ithird_party/cjson
)

compile_one() {
    local src="$1"
    local out="$2"
    clang++ "${CXXFLAGS[@]}" -c "$src" -o "$OBJ/$out"
}

clang "${CFLAGS[@]}" -c third_party/cjson/cJSON.c -o "$OBJ/cJSON.o"
compile_one modloader/main.cpp main.o
compile_one modloader/logic.cpp logic.o
compile_one modloader/update.cpp update.o
compile_one modloader/sync.cpp sync.o
compile_one src/installer.cpp installer.o
compile_one src/canvas.cpp canvas.o
compile_one src/system.cpp system.o
compile_one src/log.cpp log.o
compile_one src/sha256.cpp sha256.o
compile_one src/platform_ps4.cpp platform_ps4.o
compile_one src/libc_locks.cpp libc_locks.o

echo "== 2/4 Link eboot =="
ld.lld "$OBJ/main.o" "$OBJ/logic.o" "$OBJ/update.o" "$OBJ/sync.o" "$OBJ/installer.o" \
    "$OBJ/cJSON.o" "$OBJ/canvas.o" "$OBJ/system.o" "$OBJ/log.o" "$OBJ/sha256.o" \
    "$OBJ/platform_ps4.o" "$OBJ/libc_locks.o" \
    -o "$BUILD_DIR/modloader.elf" \
    --wrap=malloc --wrap=free --wrap=calloc --wrap=realloc --wrap=posix_memalign --wrap=memalign \
    --wrap=fopen --wrap=fdopen --wrap=fclose --wrap=fflush --wrap=__cxa_atexit \
    -m elf_x86_64 -pie --script "$TC/link.x" --eh-frame-hdr \
    -L"$TC/lib" \
    -ljbc -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz \
    -lSceVideoOut -lSceSysmodule -lSceFreeType -lScePad -lSceUserService -lSceLncUtil -lSceSystemService \
    -lSceNet -lSceNetCtl \
    -lc -lkernel -lc++ -lSceLibcInternal \
    "$TC/lib/crt1.o"

"$TC/bin/linux/create-fself" -in="$BUILD_DIR/modloader.elf" -out="$BUILD_DIR/modloader.oelf" \
    --eboot "$STAGE/eboot.bin" --paid 0x3800000000000011

echo "== Undefined imports in modloader.elf =="
if command -v llvm-nm-18 >/dev/null 2>&1; then NM="llvm-nm-18"; else NM="llvm-nm"; fi
"$NM" -u "$BUILD_DIR/modloader.elf" | tee "$BUILD_DIR/undef.txt"

echo "== 3/4 Stage pkg files =="
cp modloader/icon0.png "$STAGE/sce_sys/icon0.png"
cp launcher/pic1.png "$STAGE/sce_sys/pic1.png"
cp assets/fonts/NotoSans-Regular.ttf "$STAGE/assets/fonts/NotoSans-Regular.ttf"

# Bundle the #Get Smackd menu when its PRX was built (smackdmenu job / CI modloader job).
BUNDLED_DST="$STAGE/assets/mods/default/GetSmackd"
BUNDLED_PRX="$ROOT/smackdmenu/build/GetSmackd.prx"
EXTRA_FILES=()
if [ -f "$BUNDLED_PRX" ]; then
    echo "== Bundling #Get Smackd v6.9.420 menu PRX =="
    mkdir -p "$BUNDLED_DST"
    cp "$BUNDLED_PRX" "$BUNDLED_DST/GetSmackd.prx"
    cp "$ROOT/modloader/bundled/default/GetSmackd/meta.ini" "$BUNDLED_DST/meta.ini"
    cp "$ROOT/modloader/bundled/default/GetSmackd/controls.txt" "$BUNDLED_DST/controls.txt"
    EXTRA_FILES+=(assets/mods/default/GetSmackd/GetSmackd.prx assets/mods/default/GetSmackd/meta.ini assets/mods/default/GetSmackd/controls.txt)
else
    echo "NOTE: smackdmenu/build/GetSmackd.prx not found; PKG will not bundle the custom menu"
fi

# Bundle the SmackdNotify helper: shows the PS4 notification when GTA starts.
NOTIFY_PRX="$ROOT/smackdnotify/build/SmackdNotify.prx"
if [ -f "$NOTIFY_PRX" ]; then
    echo "== Bundling SmackdNotify.prx helper =="
    mkdir -p "$STAGE/assets/notify"
    cp "$NOTIFY_PRX" "$STAGE/assets/notify/SmackdNotify.prx"
    EXTRA_FILES+=(assets/notify/SmackdNotify.prx)
else
    echo "NOTE: smackdnotify/build/SmackdNotify.prx not found; PKG will not bundle the notify helper"
fi

# Bundle the SmackdFPSUnlock universal plugin ([default] section for all PS4 games).
FPS_DST="$STAGE/assets/mods/default/SmackdFPSUnlock"
FPS_PRX="$ROOT/smackdfpsunlock/build/SmackdFPSUnlock.prx"
if [ -f "$FPS_PRX" ]; then
    echo "== Bundling SmackdFPSUnlock.prx global FPS unlocker =="
    mkdir -p "$FPS_DST"
    cp "$FPS_PRX" "$FPS_DST/SmackdFPSUnlock.prx"
    cp "$ROOT/modloader/bundled/default/SmackdFPSUnlock/meta.ini" "$FPS_DST/meta.ini"
    cp "$ROOT/modloader/bundled/default/SmackdFPSUnlock/controls.txt" "$FPS_DST/controls.txt"
    EXTRA_FILES+=(assets/mods/default/SmackdFPSUnlock/SmackdFPSUnlock.prx assets/mods/default/SmackdFPSUnlock/meta.ini assets/mods/default/SmackdFPSUnlock/controls.txt)
else
    echo "NOTE: smackdfpsunlock/build/SmackdFPSUnlock.prx not found; PKG will not bundle FPS unlocker"
fi

# Pack checksum manifest (sha256 per plugin file name). Used to refuse old/broken menu files.
mkdir -p "$STAGE/assets"
cp "$ROOT/modloader/bundled/plugin_hashes.txt" "$STAGE/assets/plugin_hashes.txt"
EXTRA_FILES+=(assets/plugin_hashes.txt)

# Relaunch helper ELF (built by `make -C modloader/relaunch`, sent to GoldHEN PayLoader).
if [ ! -s "$ROOT/modloader/relaunch/relaunch.elf" ]; then
    echo "modloader/relaunch/relaunch.elf missing: build the relaunch helper first (make -C modloader/relaunch)" >&2
    exit 1
fi
cp "$ROOT/modloader/relaunch/relaunch.elf" "$STAGE/assets/relaunch.elf"
EXTRA_FILES+=(assets/relaunch.elf)

RIGHT_PATH="$(find "$TC" -name right.sprx 2>/dev/null | head -n1 || true)"
if [ -z "$RIGHT_PATH" ]; then
    echo "right.sprx not found in toolchain" >&2
    exit 1
fi
cp "$RIGHT_PATH" "$STAGE/sce_sys/about/right.sprx"

LIBC_PRX="$(find "$TC" -name libc.prx 2>/dev/null | head -n1 || true)"
FIOS_PRX="$(find "$TC" -name libSceFios2.prx 2>/dev/null | head -n1 || true)"
if [ -z "$LIBC_PRX" ] || [ -z "$FIOS_PRX" ]; then
    echo "libc.prx or libSceFios2.prx not found in toolchain" >&2
    exit 1
fi
cp "$LIBC_PRX" "$STAGE/sce_module/libc.prx"
cp "$FIOS_PRX" "$STAGE/sce_module/libSceFios2.prx"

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

FILES=(eboot.bin sce_sys/param.sfo sce_sys/icon0.png sce_sys/pic1.png \
    sce_sys/about/right.sprx sce_module/libc.prx sce_module/libSceFios2.prx \
    assets/fonts/NotoSans-Regular.ttf "${EXTRA_FILES[@]}")

(
    cd "$STAGE"
    python3 "$ROOT/tools/make_gp4.py" --out pkg.gp4 --content-id "$CONTENT_ID" "${FILES[@]}"

    echo "== 4/4 Build and validate ${PKG_OUT} =="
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
