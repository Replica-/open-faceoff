"""Decode FACE OFF! MCGA pictures (.PMC, after LZHUF) and write PNGs.

Layout of an unpacked .PMC (see docs/formats.md):
  u8 0, u8 mode (0x13), u8 0, u24 palette length (768), palette (6-bit RGB),
  u8 type (2), u24 length, u16 width, u16 height,
  u16 column offsets[width] (relative to this table), column data.
Each column is PackBits top to bottom: n < 0x80 -> n+1 literal bytes;
n >= 0x80 -> next byte repeated 257-n times.

usage: python tools/picture.py [unpacked_dir] [out_dir]
default: build/unpacked/*.PMC -> build/png/
"""
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def u24(b, p):
    return b[p] | b[p + 1] << 8 | b[p + 2] << 16


def decode(data):
    """Return (width, height, palette[256*3] 8-bit, pixels bytes) for an unpacked .PMC."""
    if data[0] != 0 or data[1] != 0x13 or data[2] != 0:
        raise ValueError("not an MCGA picture")
    plen = u24(data, 3)
    pal6 = data[6:6 + plen]
    pal = bytes((v << 2) | (v >> 4) for v in pal6)
    p = 6 + plen
    typ = data[p]
    if typ != 2:
        raise ValueError(f"picture type {typ} not handled")
    w, h = struct.unpack_from("<HH", data, p + 4)
    table = p + 8
    pixels = bytearray(w * h)
    for x in range(w):
        (off,) = struct.unpack_from("<H", data, table + 2 * x)
        s = table + off
        y = 0
        while y < h:
            n = data[s]
            s += 1
            if n < 0x80:
                for _ in range(n + 1):
                    pixels[y * w + x] = data[s]
                    s += 1
                    y += 1
            else:
                v = data[s]
                s += 1
                for _ in range(257 - n):
                    pixels[y * w + x] = v
                    y += 1
    return w, h, pal, bytes(pixels)


def _chunk(t, b):
    return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)


def write_png(path, w, h, pal, pixels):
    """8-bit palettised PNG."""
    raw = b"".join(b"\0" + pixels[y * w:(y + 1) * w] for y in range(h))
    png = (b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 3, 0, 0, 0))
           + _chunk(b"PLTE", pal.ljust(768, b"\0")) + _chunk(b"IDAT", zlib.compress(raw, 9)) + _chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def write_png_rgb(path, w, h, rgb):
    """24-bit RGB PNG."""
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))
    png = (b"\x89PNG\r\n\x1a\n" + _chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
           + _chunk(b"IDAT", zlib.compress(raw, 9)) + _chunk(b"IEND", b""))
    with open(path, "wb") as f:
        f.write(png)


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "unpacked")
    dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "build", "png")
    os.makedirs(dst, exist_ok=True)
    for name in sorted(os.listdir(src)):
        if not name.upper().endswith(".PMC"):
            continue
        with open(os.path.join(src, name), "rb") as f:
            w, h, pal, px = decode(f.read())
        out = os.path.join(dst, os.path.splitext(name)[0] + ".png")
        write_png(out, w, h, pal, px)
        print(f"{name:14} {w}x{h} -> {out}")


if __name__ == "__main__":
    main()
