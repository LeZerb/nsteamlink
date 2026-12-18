# Shared environment of the webOS scripts (sourced, not executed).
: "${WEBOS_NDK:?Set WEBOS_NDK to the extracted arm-webos-linux-gnueabi_sdk-buildroot directory}"
WEBOS_NDK="$(cd "$WEBOS_NDK" && pwd)"
WEBOS_SYSROOT="$WEBOS_NDK/arm-webos-linux-gnueabi/sysroot"
WEBOS_TOOLCHAIN="$WEBOS_NDK/share/buildroot/toolchainfile.cmake"
WEBOS_CROSS="$WEBOS_NDK/bin/arm-webos-linux-gnueabi-"
[ -f "$WEBOS_TOOLCHAIN" ] || { echo "error: $WEBOS_TOOLCHAIN not found" >&2; exit 1; }
if [ "$(cat "$WEBOS_NDK/share/buildroot/sdk-location")" != "$WEBOS_NDK" ]; then
    echo "error: run $WEBOS_NDK/relocate-sdk.sh once after extracting the NDK" >&2
    exit 1
fi
# Sysroot-relative prefix of the port's own dependencies.
DEPS_PREFIX=/opt/nsteamlink
DEPS_SYSROOT_PREFIX="$WEBOS_SYSROOT$DEPS_PREFIX"
export PATH="$WEBOS_NDK/bin:$PATH"
# The NDK wrapper adds the sysroot to every path; this puts our .pc files first.
export PKG_CONFIG_PATH="$DEPS_SYSROOT_PREFIX/lib/pkgconfig:$DEPS_SYSROOT_PREFIX/share/pkgconfig"
