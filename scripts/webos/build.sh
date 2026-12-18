#!/usr/bin/env bash
# Cross-builds NSteamLink for LG webOS (armv7) and packages an IPK.
#
#   export WEBOS_NDK=/path/to/arm-webos-linux-gnueabi_sdk-buildroot
#   scripts/webos/build-deps.sh      # once
#   scripts/webos/build.sh           # -> build/webos/dist/<app-id>_<version>_arm.ipk
#
# Extra arguments are passed to CMake, e.g. -DNSL_WEBOS_AUTO_1080=ON.
# NSL_WEBOS_VERSION=x.y.z overrides the version from CMakeLists.txt.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
source "$ROOT/scripts/webos/env.sh"
BUILD_DIR="${NSL_BUILD_DIR:-$ROOT/build/webos}"

"$ROOT/scripts/webos/apply-hook.sh"

# All dependencies except SDL2 are static archives: always resolve their
# private link flags (mbedTLS behind curl, libm/pthread behind FFmpeg).
WRAPPER="$BUILD_DIR/pkg-config-static"
mkdir -p "$BUILD_DIR"
printf '#!/bin/sh\nexec "%s" --static "$@"\n' "$WEBOS_NDK/bin/pkg-config" > "$WRAPPER"
chmod +x "$WRAPPER"

# OPUS_DISABLE_INTRINSICS: Opus 1.5.2's CMake build on 32-bit ARM defines the
# NEON *assembly* macros without assembling the .s files (undefined
# celt_pitch_xcorr_neon at link time). Audio decoding cost is negligible.
cmake -S "$ROOT" -B "$BUILD_DIR" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$WEBOS_TOOLCHAIN" \
    -DCMAKE_BUILD_TYPE="${NSL_BUILD_TYPE:-Release}" \
    -DCMAKE_PREFIX_PATH="$DEPS_PREFIX" \
    -DPKG_CONFIG_EXECUTABLE="$WRAPPER" \
    -DNSL_PLATFORM_OVERRIDE=webos \
    -DCMAKE_PROJECT_nsteamlink_INCLUDE="$ROOT/cmake/webos-version.cmake" \
    -DNSL_WEBOS_VERSION="${NSL_WEBOS_VERSION:-}" \
    -DNSL_WEBOS_APP_ID="$(cat "$ROOT/packaging/webos/app-id")" \
    -DNSL_BUILD_SNS=OFF \
    -DOPUS_DISABLE_INTRINSICS=ON \
    "$@"
cmake --build "$BUILD_DIR" --target webos-package -j"${JOBS:-$(nproc)}"
