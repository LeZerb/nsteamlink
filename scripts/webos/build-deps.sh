#!/usr/bin/env bash
# Cross-builds the libraries the webOS NDK sysroot lacks and installs them into
# <sysroot>/opt/nsteamlink, so pkg-config/CMake find them through the NDK's own
# sysroot handling. Everything is static except the SDL2 webOS backport, which
# is shipped inside the IPK.
#
#   WEBOS_NDK=/path/to/arm-webos-linux-gnueabi_sdk-buildroot scripts/webos/build-deps.sh
#
# NDK: https://github.com/openlgtv/buildroot-nc4/releases (…_sdk-buildroot-x86_64.tar.gz),
# run its relocate-sdk.sh once after extracting.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
source "$ROOT/scripts/webos/env.sh"

SDL2_BACKPORT=release-2.30.12-webos.8
MBEDTLS=3.6.2
PROTOBUF_C=1.5.1
FFMPEG=n7.1
SDL2_TTF=2.22.0
CURL=8.11.1

WORK="$ROOT/build/webos-deps"
SRC="$WORK/src"
mkdir -p "$SRC" "$WORK/build" "$DEPS_SYSROOT_PREFIX"
JOBS="${JOBS:-$(nproc)}"

fetch() { # url dir -- download and unpack atomically (an interrupted run leaves nothing half-done)
    local url="$1" dir="$SRC/$2" archive="$SRC/$(basename "$1")"
    [ -d "$dir" ] && [ -n "$(ls -A "$dir")" ] && return
    rm -rf "$dir" "$dir.tmp"
    if [ ! -f "$archive" ]; then
        curl -fSL -o "$archive.part" "$url"
        mv "$archive.part" "$archive"
    fi
    mkdir -p "$dir.tmp"
    tar -xf "$archive" -C "$dir.tmp" --strip-components=1 || { rm -rf "$dir.tmp" "$archive"; exit 1; }
    mv "$dir.tmp" "$dir"
}
done_marker() { [ -f "$WORK/build/$1.done" ]; }
mark_done() { touch "$WORK/build/$1.done"; }

cmake_dep() { # name srcdir args...
    local name="$1" src="$2"
    shift 2
    cmake -S "$src" -B "$WORK/build/$name" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$WEBOS_TOOLCHAIN" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$DEPS_PREFIX" \
        -DCMAKE_PREFIX_PATH="$DEPS_PREFIX" \
        -DBUILD_SHARED_LIBS=OFF \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON "$@"
    cmake --build "$WORK/build/$name" -j"$JOBS"
    DESTDIR="$WEBOS_SYSROOT" cmake --install "$WORK/build/$name"
}

# 1. SDL2 webOS backport (prebuilt by webosbrew; webOS video/input/hints).
if ! done_marker sdl2; then
    url="https://github.com/webosbrew/SDL-webOS/releases/download/$SDL2_BACKPORT"
    url="$url/SDL2-$(sed -E 's/^release-([0-9.]+)-webos\.[0-9]+$/\1/' <<<"$SDL2_BACKPORT")-webos.tar.gz"
    rm -rf "$SRC/sdl2" && mkdir -p "$SRC/sdl2"
    curl -fsSL "$url" | tar -xz -C "$SRC/sdl2"
    cp -a "$SRC/sdl2/include" "$SRC/sdl2/lib" "$DEPS_SYSROOT_PREFIX/"
    # Ship/link the shared library only.
    # Their CMake target files must go too: SDL2Config includes them when present,
    # and a missing imported file makes find_package(SDL2) fail.
    rm -f "$DEPS_SYSROOT_PREFIX"/lib/libSDL2.a "$DEPS_SYSROOT_PREFIX"/lib/libSDL2_test.a \
        "$DEPS_SYSROOT_PREFIX"/lib/cmake/SDL2/SDL2staticTargets*.cmake \
        "$DEPS_SYSROOT_PREFIX"/lib/cmake/SDL2/SDL2testTargets*.cmake
    sed -i "s|^prefix=.*|prefix=$DEPS_PREFIX|" "$DEPS_SYSROOT_PREFIX/lib/pkgconfig/sdl2.pc"
    mark_done sdl2
fi

# 2. mbedTLS (ihslib crypto, updater, curl TLS backend).
if ! done_marker mbedtls; then
    fetch "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$MBEDTLS/mbedtls-$MBEDTLS.tar.bz2" mbedtls
    # Release builds must not fail on new-compiler warnings (-Werror is mbedTLS' default).
    cmake_dep mbedtls "$SRC/mbedtls" -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF \
        -DMBEDTLS_FATAL_WARNINGS=OFF -DGEN_FILES=OFF \
        -DUSE_SHARED_MBEDTLS_LIBRARY=OFF -DUSE_STATIC_MBEDTLS_LIBRARY=ON
    mark_done mbedtls
fi

# 3. protobuf-c runtime (ihslib protocol messages).
if ! done_marker protobuf-c; then
    fetch "https://github.com/protobuf-c/protobuf-c/releases/download/v$PROTOBUF_C/protobuf-c-$PROTOBUF_C.tar.gz" protobuf-c
    (cd "$SRC/protobuf-c" &&
        ./configure --host=arm-webos-linux-gnueabi --prefix="$DEPS_PREFIX" \
            --with-sysroot="$WEBOS_SYSROOT" --disable-protoc --enable-static --disable-shared \
            CFLAGS="-O2 -fPIC" &&
        make -j"$JOBS" && make install DESTDIR="$WEBOS_SYSROOT")
    mark_done protobuf-c
fi

# 4. FFmpeg, H.264 decoder only (software decoding through the shared pipeline).
if ! done_marker ffmpeg; then
    fetch "https://github.com/FFmpeg/FFmpeg/archive/refs/tags/$FFMPEG.tar.gz" ffmpeg
    mkdir -p "$WORK/build/ffmpeg"
    (cd "$WORK/build/ffmpeg" &&
        "$SRC/ffmpeg/configure" --prefix="$DEPS_PREFIX" --enable-cross-compile \
            --cross-prefix="$WEBOS_CROSS" --arch=arm --cpu=armv7-a --target-os=linux \
            --sysroot="$WEBOS_SYSROOT" --pkg-config="$WEBOS_NDK/bin/pkg-config" \
            --enable-static --disable-shared --enable-pic --enable-neon --enable-pthreads \
            --disable-autodetect --disable-everything --disable-programs --disable-doc \
            --disable-avdevice --disable-avformat --disable-avfilter --disable-swresample \
            --disable-network --enable-avcodec --enable-avutil --enable-swscale \
            --enable-decoder=h264 --enable-parser=h264 &&
        make -j"$JOBS" && make install DESTDIR="$WEBOS_SYSROOT")
    mark_done ffmpeg
fi

# 5. SDL2_ttf against the backport, system freetype (present on every webOS TV).
if ! done_marker sdl2_ttf; then
    fetch "https://github.com/libsdl-org/SDL_ttf/releases/download/release-$SDL2_TTF/SDL2_ttf-$SDL2_TTF.tar.gz" sdl2_ttf
    cmake_dep sdl2_ttf "$SRC/sdl2_ttf" -DSDL2TTF_VENDORED=OFF -DSDL2TTF_HARFBUZZ=OFF \
        -DSDL2TTF_SAMPLES=OFF -DSDL2TTF_INSTALL=ON
    mark_done sdl2_ttf
fi

# 6. libcurl, static with mbedTLS: avoids the libcurl.so.4/.so.5 soname split
#    between webOS releases. CA location is the TV's (only HTTPS features use it).
if ! done_marker curl; then
    fetch "https://github.com/curl/curl/releases/download/curl-${CURL//./_}/curl-$CURL.tar.xz" curl
    cmake_dep curl "$SRC/curl" -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF -DBUILD_LIBCURL_DOCS=OFF \
        -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF \
        -DCURL_USE_MBEDTLS=ON -DCURL_USE_OPENSSL=OFF -DCURL_USE_LIBPSL=OFF \
        -DCURL_USE_LIBSSH2=OFF -DUSE_NGHTTP2=OFF -DUSE_LIBIDN2=OFF -DCURL_BROTLI=OFF \
        -DCURL_ZSTD=OFF -DCURL_ZLIB=OFF -DENABLE_ARES=OFF -DCURL_DISABLE_LDAP=ON \
        -DCURL_CA_BUNDLE=/etc/ssl/certs/ca-certificates.crt -DCURL_CA_PATH=/etc/ssl/certs
    mark_done curl
fi

# License texts of the statically linked libraries, shipped in the IPK (package.sh).
LICENSES="$DEPS_SYSROOT_PREFIX/share/licenses"
mkdir -p "$LICENSES"
cp "$SRC/mbedtls/LICENSE" "$LICENSES/mbedtls.txt"
cp "$SRC/protobuf-c/LICENSE" "$LICENSES/protobuf-c.txt"
cp "$SRC/ffmpeg/COPYING.LGPLv2.1" "$LICENSES/ffmpeg.txt"
cp "$SRC/sdl2_ttf/LICENSE.txt" "$LICENSES/sdl2_ttf.txt"
cp "$SRC/curl/COPYING" "$LICENSES/curl.txt"

echo "webOS dependencies installed in $DEPS_SYSROOT_PREFIX"
