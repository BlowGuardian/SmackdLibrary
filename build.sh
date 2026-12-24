#!/usr/bin/env bash
# build.sh
# Bash / Local & CI package build / Linux host / OpenOrbis PS4 target
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
cd "$ROOT"

VERSION="$(sed -n 's/^VERSION[[:space:]]*:=[[:space:]]*\(.*\)/\1/p' Makefile | head -n1 | tr -d '[:space:]')"
CONTENT_ID="$(sed -n 's/^CONTENT_ID[[:space:]]*:=[[:space:]]*\(.*\)/\1/p' Makefile | head -n1 | tr -d '[:space:]')"
PKG_OUT="SmackdLibrary_v${VERSION}.pkg"

if [ "${1:-}" = "clean" ]; then
    make clean
    exit 0
fi

: "${OO_PS4_TOOLCHAIN:?Set OO_PS4_TOOLCHAIN to your OpenOrbis PS4 toolchain root}"
PKGTOOL="${OO_PS4_TOOLCHAIN}/bin/linux/PkgTool.Core"

echo "== 1/4 Generate branding assets =="
python3 tools/gen_assets.py

echo "== 2/4 Stage right.sprx and libc/fios modules if present =="
mkdir -p sce_sys/about sce_module
RIGHT_PATH="$(find "${OO_PS4_TOOLCHAIN}" -name right.sprx 2>/dev/null | head -n1 || true)"
if [ -n "$RIGHT_PATH" ]; then
    cp "$RIGHT_PATH" sce_sys/about/right.sprx
fi
for mod in libc.prx libSceFios2.prx; do
    MOD_PATH="$(find "${OO_PS4_TOOLCHAIN}" -name "${mod}" 2>/dev/null | head -n1 || true)"
    if [ -n "$MOD_PATH" ]; then
        cp "$MOD_PATH" "sce_module/${mod}"
    fi
done

echo "== 3/4 Compile eboot.bin and build ${PKG_OUT} =="
make -j"$(nproc)" all

if [ ! -f "${PKG_OUT}" ]; then
    echo "Expected ${PKG_OUT} was not produced" >&2
    exit 1
fi

echo "== 4/4 Validate ${PKG_OUT} =="
mkdir -p build
"$PKGTOOL" pkg_validate "${PKG_OUT}" | tee build/pkg_validate.log
if grep -qiE "fail|error|invalid" build/pkg_validate.log; then
    echo "pkg_validate reported errors" >&2
    exit 1
fi

mkdir -p dist
cp "${PKG_OUT}" "dist/${PKG_OUT}"
(cd dist && sha256sum "${PKG_OUT}" > "${PKG_OUT}.sha256" && cat "${PKG_OUT}.sha256")
