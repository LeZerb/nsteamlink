#!/usr/bin/env bash
# Stages the webOS app directory and builds the IPK with ares-package.
# Called by the CMake target `webos-package` (see cmake/platform-webos.cmake).
#
# Fonts (UI + CJK) are bundled; override with NSL_WEBOS_FONT_UI / NSL_WEBOS_FONT_CJK.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
source "$ROOT/scripts/webos/env.sh"

while [ $# -gt 0 ]; do
    case "$1" in
    --binary) BINARY="$2"; shift 2 ;;
    --build-dir) BUILD_DIR="$2"; shift 2 ;;
    --app-id) APP_ID="$2"; shift 2 ;;
    --version) VERSION="$2"; shift 2 ;;
    *) echo "unknown argument: $1" >&2; exit 2 ;;
    esac
done
: "${BINARY:?}" "${BUILD_DIR:?}" "${APP_ID:?}" "${VERSION:?}"

STAGE="$BUILD_DIR/ipk"
DIST="$BUILD_DIR/dist"
rm -rf "$STAGE"
mkdir -p "$STAGE/bin" "$STAGE/lib" "$STAGE/fonts" "$STAGE/licenses" "$DIST"

# Executable. It must find the bundled SDL2 before the TV's older system copy,
# also under the launcher's own LD_LIBRARY_PATH: a classic DT_RPATH (which,
# unlike DT_RUNPATH, beats LD_LIBRARY_PATH) with only the package directory.
command -v patchelf >/dev/null || { echo "error: patchelf missing (sudo apt install patchelf)" >&2; exit 1; }
"${WEBOS_CROSS}strip" -o "$STAGE/bin/nsteamlink" "$BINARY"
patchelf --remove-rpath "$STAGE/bin/nsteamlink"
patchelf --force-rpath --set-rpath '$ORIGIN/../lib' "$STAGE/bin/nsteamlink"
RPATHS="$("${WEBOS_CROSS}readelf" -d "$STAGE/bin/nsteamlink" | grep -E '\((RPATH|RUNPATH)\)' || true)"
if [ "$RPATHS" != "$(printf '%s' "$RPATHS" | grep -F '(RPATH)' | grep -F '[$ORIGIN/../lib]')" ] || [ -z "$RPATHS" ]; then
    echo "error: unexpected library search path in bin/nsteamlink:" >&2
    echo "$RPATHS" >&2
    exit 1
fi

# Shared libraries the binary needs that come from the port's own dependency
# prefix (in practice the SDL2 backport). System libraries stay on the TV.
copy_needed() {
    local file="$1" lib
    for lib in $("${WEBOS_CROSS}readelf" -d "$file" | sed -n 's/.*(NEEDED).*\[\(.*\)\]/\1/p'); do
        [ -e "$STAGE/lib/$lib" ] && continue
        if [ -e "$DEPS_SYSROOT_PREFIX/lib/$lib" ]; then
            cp -L "$DEPS_SYSROOT_PREFIX/lib/$lib" "$STAGE/lib/$lib"
            copy_needed "$STAGE/lib/$lib"
        fi
    done
}
copy_needed "$STAGE/bin/nsteamlink"

# Self-contained NDK libraries that not every webOS release ships (or ships
# with another soname). Bundled from the sysroot only if actually NEEDED.
for lib in libatomic.so.1 libjpeg.so.8; do
    "${WEBOS_CROSS}readelf" -d "$STAGE/bin/nsteamlink" | grep -q "\[$lib\]" || continue
    for dir in "$WEBOS_SYSROOT/usr/lib" "$WEBOS_SYSROOT/lib"; do
        if [ -e "$dir/$lib" ]; then
            cp -L "$dir/$lib" "$STAGE/lib/$lib"
            break
        fi
    done
done

# Fonts: index 0 Latin UI, index 1 CJK (see app/platforms/webos/system.c).
UI_FONT="${NSL_WEBOS_FONT_UI:-/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf}"
CJK_FONT="${NSL_WEBOS_FONT_CJK:-/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc}"
[ -f "$UI_FONT" ] && cp "$UI_FONT" "$STAGE/fonts/ui.${UI_FONT##*.}" ||
    echo "warning: UI font $UI_FONT missing; set NSL_WEBOS_FONT_UI" >&2
[ -f "$CJK_FONT" ] && cp "$CJK_FONT" "$STAGE/fonts/cjk.${CJK_FONT##*.}" ||
    echo "warning: CJK font $CJK_FONT missing (Chinese UI text will not render)" >&2

# License texts of the app, the linked libraries and the fonts.
cp "$ROOT/LICENSE" "$STAGE/licenses/nsteamlink.txt"
cp "$ROOT/third_party/ihslib/LICENSE" "$STAGE/licenses/ihslib.txt"
cp "$ROOT/third_party/jsmn/LICENSE" "$STAGE/licenses/jsmn.txt"
cp "$ROOT/third_party/opus-LICENSE.txt" "$STAGE/licenses/opus.txt"
cp "$ROOT/third_party/sdl-rumble-LICENSE.txt" "$STAGE/licenses/sdl-rumble.txt"
cp "$ROOT/app/platforms/common/LLVM-LICENSE.txt" "$STAGE/licenses/llvm.txt"
for file in "$DEPS_SYSROOT_PREFIX"/share/licenses/*.txt; do
    [ -f "$file" ] || { echo "error: dependency licenses missing; run scripts/webos/build-deps.sh again" >&2; exit 1; }
    cp "$file" "$STAGE/licenses/"
done
for font in "$UI_FONT" "$CJK_FONT"; do # Debian/Ubuntu font packages
    package="$(dpkg -S "$font" 2>/dev/null | cut -d: -f1 || true)"
    if [ -n "$package" ] && [ -f "/usr/share/doc/$package/copyright" ]; then
        cp "/usr/share/doc/$package/copyright" "$STAGE/licenses/$package.txt"
    else
        echo "warning: no license text found for $font" >&2
    fi
done

# Metadata and icons.
sed -e "s|@APP_ID@|$APP_ID|g" -e "s|@VERSION@|$VERSION|g" \
    "$ROOT/packaging/webos/appinfo.json.in" > "$STAGE/appinfo.json"
cp "$ROOT/packaging/webos/icon.png" "$ROOT/packaging/webos/icon_large.png" "$STAGE/"

if command -v ares-package >/dev/null; then
    ares-package --no-minify "$STAGE" -o "$DIST"
    echo "IPK: $DIST/${APP_ID}_${VERSION}_arm.ipk"
    echo "Install (rooted TV, SSH): scripts/webos/deploy.sh --tv <address>"
else
    echo "ares-package not found (npm install -g @webos-tools/cli); staged app: $STAGE" >&2
fi
