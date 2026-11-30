"""Measure the intro logo slices in DOSBox captures: the x extent of the logo's
orange-brown colour per frame, to compare the original's timing with the port.

usage: python tools/measure_logo.py DIR
"""
import glob
import os
import sys

import numpy as np
from PIL import Image


def logo_mask(img):
    a = np.asarray(img.convert("RGB")).astype(int)
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    # the logo's brown: R 150..200, G 80..120, B 20..70 (FACE picture skin is lighter/pinker)
    return (r > 140) & (r < 210) & (g > 70) & (g < 125) & (b > 15) & (b < 75)


def main():
    d = sys.argv[1]
    for f in sorted(glob.glob(os.path.join(d, "*.png"))):
        img = Image.open(f)
        m = logo_mask(img)
        # look only at the logo band rows (original y 72..128 -> scaled x3.6 in 720 px)
        band = m[200:480, :]
        cols = np.where(band.sum(axis=0) > 20)[0]
        s = "none" if len(cols) == 0 else f"x {cols.min():4d}..{cols.max():4d}  n={band.sum()}"
        print(os.path.basename(f), s)


if __name__ == "__main__":
    main()
