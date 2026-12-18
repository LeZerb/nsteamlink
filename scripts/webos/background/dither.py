#!/usr/bin/env python3
"""Dither a float RGBA render (svg_float output) to a 24-bit BMP.

TPDF noise of +-1 LSB, the same for all three channels, before rounding to
8 bit: smooth gradients without banding, no visible grain on the TV.
usage: dither.py <in.f32> <width> <height> <out.bmp>"""
import sys
import numpy as np
from PIL import Image

src, w, h, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), sys.argv[4]
rgb = np.fromfile(src, np.float32).reshape(h, w, 4)[:, :, :3] * 255.0  # opaque: premultiplied == straight
rng = np.random.default_rng(1)  # fixed seed: reproducible output
noise = rng.random((h, w, 1), dtype=np.float32) - rng.random((h, w, 1), dtype=np.float32)
Image.fromarray(np.clip(np.floor(rgb + 0.5 + noise), 0, 255).astype(np.uint8)).save(out)
