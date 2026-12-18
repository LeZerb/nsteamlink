#!/usr/bin/env bash
# Renders assets/branding/webos/background.svg to background.bmp: the SVG is
# rasterised with float precision (cairo RGBA128F via librsvg), then dithered
# to 24 bit. Needs: gcc, libcairo2-dev, librsvg2-dev, python3-numpy, python3-pil.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
assets="$here/../../../assets/branding/webos"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
gcc -O2 "$here/svg_float.c" -o "$tmp/svg_float" $(pkg-config --cflags --libs cairo librsvg-2.0)
"$tmp/svg_float" "$assets/background.svg" 1920 1080 "$tmp/background.f32"
python3 "$here/dither.py" "$tmp/background.f32" 1920 1080 "$assets/background.bmp"
echo "wrote $assets/background.bmp"
