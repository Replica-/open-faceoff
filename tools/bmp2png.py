"""Convert the port's 24-bit BMP screenshots to PNG, optionally scaled up with
the 4:3 pixel aspect (each pixel 1.2x taller). Handy for viewing headless output.

usage: python tools/bmp2png.py IN.bmp [OUT.png] [--scale N]
"""
import struct
import sys

import picture


def read_bmp(path):
    d = open(path, "rb").read()
    assert d[:2] == b"BM"
    off, = struct.unpack_from("<I", d, 10)
    w, h = struct.unpack_from("<ii", d, 18)
    bpp, = struct.unpack_from("<H", d, 28)
    assert bpp == 24
    stride = (w * 3 + 3) & ~3
    rows = []
    for y in range(abs(h)):
        src = y if h < 0 else abs(h) - 1 - y
        r = d[off + src * stride: off + src * stride + w * 3]
        rows.append(b"".join(bytes((r[x * 3 + 2], r[x * 3 + 1], r[x * 3])) for x in range(w)))  # BGR -> RGB
    return w, abs(h), rows


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    scale = 3
    if "--scale" in sys.argv:
        scale = int(sys.argv[sys.argv.index("--scale") + 1])
        args = [a for a in args if a != str(scale)]
    src = args[0]
    dst = args[1] if len(args) > 1 else src.rsplit(".", 1)[0] + ".png"
    w, h, rows = read_bmp(src)
    out_h = round(h * 1.2 * scale)
    big = bytearray()
    for oy in range(out_h):
        r = rows[min(h - 1, int(oy / (1.2 * scale)))]
        big += b"".join(r[x * 3:x * 3 + 3] * scale for x in range(w))
    picture.write_png_rgb(dst, w * scale, out_h, bytes(big))
    print(f"{src} {w}x{h} -> {dst} {w * scale}x{out_h}")


if __name__ == "__main__":
    main()
