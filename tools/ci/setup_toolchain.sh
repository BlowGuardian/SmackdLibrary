#!/usr/bin/env bash
# tools/ci/setup_toolchain.sh
# Bash / Provision OpenOrbis v0.5.4 + libjbc + zlib + mbedTLS + libcurl + PkgTool.Core / Ubuntu 24.04 CI
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TC="${OO_PS4_TOOLCHAIN:-$ROOT/.oo-cache/openorbis}"
JOBS="${JOBS:-$(nproc)}"

OO_URL="https://github.com/OpenOrbis/OpenOrbis-PS4-Toolchain/releases/download/v0.5.4/toolchain-llvm-18.tar.gz"
OO_SHA256="3c7cd5bb593ca74fa1c13fd59f3938dc0fc07985167f7275063019e63abe4526"
LIBORBISPKG_COMMIT="92a4e7f8e5914cb06b52ba3ae6b0675da438a051"
JBC_COMMIT="835fe016ff0ae5dd89b9249f39cc0fe093fd07dd"
ZLIB_VER="1.3.1"
MBEDTLS_VER="2.28.8"
CURL_VER="7.88.1"

if [ -f "$TC/.smkd-ready" ]; then
    echo "Cached OpenOrbis toolchain ready at $TC"
    exit 0
fi

WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

echo "== 1/6 OpenOrbis v0.5.4 (llvm-18) =="
curl -fsSL --retry 3 -o "$WORK/oo.tar.gz" "$OO_URL"
echo "${OO_SHA256}  $WORK/oo.tar.gz" | sha256sum -c -
rm -rf "$TC"
mkdir -p "$TC"
tar -xzf "$WORK/oo.tar.gz" --strip-components=2 -C "$TC"
export OO_PS4_TOOLCHAIN="$TC"

echo "== 2/6 Build PkgTool.Core (.NET 8) =="
git init -q "$WORK/liborbispkg"
git -C "$WORK/liborbispkg" remote add origin https://github.com/OpenOrbis/LibOrbisPkg.git
git -C "$WORK/liborbispkg" fetch -q --depth 1 origin "$LIBORBISPKG_COMMIT"
git -C "$WORK/liborbispkg" checkout -q FETCH_HEAD
dotnet publish "$WORK/liborbispkg/PkgTool.Core/PkgTool.Core.csproj" -c Release \
    -r linux-x64 --self-contained true -p:PublishSingleFile=true -o "$WORK/pkgtool"
cp "$WORK/pkgtool/PkgTool.Core" "$TC/bin/linux/PkgTool.Core"
chmod +x "$TC/bin/linux/PkgTool.Core"

echo "== 3/6 Build ps4-libjbc =="
git init -q "$WORK/libjbc"
git -C "$WORK/libjbc" remote add origin https://github.com/bucanero/ps4-libjbc.git
git -C "$WORK/libjbc" fetch -q --depth 1 origin "$JBC_COMMIT"
git -C "$WORK/libjbc" checkout -q FETCH_HEAD
(
    cd "$WORK/libjbc"
    clang --target=x86_64-pc-freebsd12-elf -fPIC -ffreestanding -mno-red-zone \
        -isysroot "$TC" -isystem "$TC/include" -c jailbreak.c kernelrw.c utils.c
    llvm-ar rcs "$TC/lib/libjbc.a" jailbreak.o kernelrw.o utils.o
    cp libjbc.h "$TC/include/"
)

echo "== 4/6 Build zlib ${ZLIB_VER} =="
curl -fsSL --retry 3 -o "$WORK/zlib.tar.gz" "https://github.com/madler/zlib/releases/download/v${ZLIB_VER}/zlib-${ZLIB_VER}.tar.gz"
tar -xzf "$WORK/zlib.tar.gz" -C "$WORK"
cmake -S "$WORK/zlib-${ZLIB_VER}" -B "$WORK/zlib-build" \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/ci/openorbis.cmake" \
    -DBUILD_SHARED_LIBS=OFF -DZLIB_BUILD_EXAMPLES=OFF
cmake --build "$WORK/zlib-build" -j"$JOBS" --target zlibstatic
cp "$WORK/zlib-build/libz.a" "$TC/lib/libz.a"
cp "$WORK/zlib-${ZLIB_VER}/zlib.h" "$WORK/zlib-build/zconf.h" "$TC/include/"

echo "== 5/6 Build mbedTLS ${MBEDTLS_VER} =="
curl -fsSL --retry 3 -o "$WORK/mbedtls.tar.gz" "https://github.com/Mbed-TLS/mbedtls/archive/refs/tags/v${MBEDTLS_VER}.tar.gz"
tar -xzf "$WORK/mbedtls.tar.gz" -C "$WORK"
# Use /dev/urandom + clock fallback hardware poll instead of FreeBSD sysctl KERN_ARND
cat >> "$WORK/mbedtls-${MBEDTLS_VER}/include/mbedtls/config.h" <<'EOF'
#define MBEDTLS_NO_PLATFORM_ENTROPY
#define MBEDTLS_ENTROPY_HARDWARE_ALT
#undef MBEDTLS_TIMING_C
EOF
cmake -S "$WORK/mbedtls-${MBEDTLS_VER}" -B "$WORK/mbed-build" \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/ci/openorbis.cmake" \
    -DENABLE_PROGRAMS=OFF -DENABLE_TESTING=OFF -DUSE_SHARED_MBEDTLS_LIBRARY=OFF -DUSE_STATIC_MBEDTLS_LIBRARY=ON
cmake --build "$WORK/mbed-build" -j"$JOBS"
cp "$WORK/mbed-build/library/libmbedtls.a" "$WORK/mbed-build/library/libmbedx509.a" "$WORK/mbed-build/library/libmbedcrypto.a" "$TC/lib/"
cp -R "$WORK/mbedtls-${MBEDTLS_VER}/include/mbedtls" "$TC/include/"

echo "== 6/6 Build libcurl ${CURL_VER} (mbedTLS) =="
cat > "$TC/include/osreldate.h" <<'EOF'
#pragma once
#ifndef __FreeBSD_version
#define __FreeBSD_version 1200086
#endif
EOF
curl -fsSL --retry 3 -o "$WORK/curl.tar.gz" "https://curl.se/download/curl-${CURL_VER}.tar.gz"
tar -xzf "$WORK/curl.tar.gz" -C "$WORK"
# OpenOrbis musl headers expose Linux IP_BIND_ADDRESS_NO_PORT without SOL_IP; disable that Linux-only setsockopt.
sed -i 's/#ifdef IP_BIND_ADDRESS_NO_PORT/#if 0/' "$WORK/curl-${CURL_VER}/lib/cf-socket.c"
cmake -S "$WORK/curl-${CURL_VER}" -B "$WORK/curl-build" \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/tools/ci/openorbis.cmake" \
    -DBUILD_SHARED_LIBS=OFF -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF \
    -DCURL_USE_MBEDTLS=ON -DCURL_USE_OPENSSL=OFF \
    -DMBEDTLS_INCLUDE_DIRS="$TC/include" \
    -DMBEDTLS_LIBRARY="$TC/lib/libmbedtls.a" \
    -DMBEDX509_LIBRARY="$TC/lib/libmbedx509.a" \
    -DMBEDCRYPTO_LIBRARY="$TC/lib/libmbedcrypto.a" \
    -DCURL_ZLIB=ON -DZLIB_INCLUDE_DIR="$TC/include" -DZLIB_LIBRARY="$TC/lib/libz.a" \
    -DUSE_UNIX_SOCKETS=OFF -DENABLE_THREADED_RESOLVER=OFF -DENABLE_IPV6=OFF \
    -DHTTP_ONLY=ON -DCURL_DISABLE_LDAP=ON -DCURL_DISABLE_LDAPS=ON \
    -DHAVE_POLL_FINE=OFF -DHAVE_SOCKETPAIR=OFF
cmake --build "$WORK/curl-build" -j"$JOBS" --target libcurl
cp "$WORK/curl-build/lib/libcurl.a" "$TC/lib/libcurl.a"
cp -R "$WORK/curl-${CURL_VER}/include/curl" "$TC/include/"

for req in lib/libjbc.a lib/libz.a lib/libmbedtls.a lib/libmbedx509.a lib/libmbedcrypto.a lib/libcurl.a \
           include/libjbc.h include/curl/curl.h include/mbedtls/ssl.h bin/linux/PkgTool.Core bin/linux/create-fself; do
    [ -s "$TC/$req" ] || { echo "Missing $TC/$req" >&2; exit 1; }
done
touch "$TC/.smkd-ready"
echo "OpenOrbis toolchain prepared at $TC"
