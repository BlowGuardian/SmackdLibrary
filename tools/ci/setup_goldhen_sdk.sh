#!/usr/bin/env bash
# tools/ci/setup_goldhen_sdk.sh
# Builds the GoldHEN Plugin SDK (pinned commit) and installs it into the OpenOrbis toolchain.
# Caches the built files under .oo-cache/goldhen-sdk so the big toolchain cache stays valid.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TC="${OO_PS4_TOOLCHAIN:-$ROOT/.oo-cache/openorbis}"
CACHE="$ROOT/.oo-cache/goldhen-sdk"
SDK_COMMIT="bcea3c7ef01dac6d7f9f49ebf9e90fe66d86f5f7"
SDK_URL="https://github.com/GoldHEN/GoldHEN_Plugins_SDK.git"

install_from() {
    local src="$1"
    mkdir -p "$TC/lib" "$TC/include/GoldHEN"
    cp "$src/libGoldHEN_Hook.a" "$TC/lib/libGoldHEN_Hook.a"
    cp "$src/crtprx.o" "$TC/lib/crtprx.o"
    cp -R "$src/include/." "$TC/include/GoldHEN/"
}

if [ -f "$CACHE/.ready" ] && [ -s "$CACHE/libGoldHEN_Hook.a" ] && [ -s "$CACHE/crtprx.o" ]; then
    install_from "$CACHE"
    echo "GoldHEN Plugin SDK restored from cache"
    exit 0
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "== Build GoldHEN Plugin SDK (${SDK_COMMIT:0:8}) =="
git init -q "$WORK/sdk"
git -C "$WORK/sdk" remote add origin "$SDK_URL"
git -C "$WORK/sdk" fetch -q --depth 1 origin "$SDK_COMMIT"
git -C "$WORK/sdk" checkout -q FETCH_HEAD
(
    cd "$WORK/sdk"
    make OO_PS4_TOOLCHAIN="$TC"
    test -s libGoldHEN_Hook.a
    test -s build/crtprx.o
)

rm -rf "$CACHE"
mkdir -p "$CACHE/include"
cp "$WORK/sdk/libGoldHEN_Hook.a" "$CACHE/libGoldHEN_Hook.a"
cp "$WORK/sdk/build/crtprx.o" "$CACHE/crtprx.o"
cp -R "$WORK/sdk/include/." "$CACHE/include/"
touch "$CACHE/.ready"
install_from "$CACHE"
echo "GoldHEN Plugin SDK installed into $TC"
