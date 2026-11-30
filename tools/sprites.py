"""Decode FACE OFF! MCGA sprite banks (.PMS, after LZHUF) and write contact sheets.

Bank layout (see docs/formats.md):
  u8 1, u8 mode (0x13), u16 count, u32 data size,
  count x { char name[4], u32 offset (from the start of the data) }, data.
Sprite: u16 w, h, hot_x, hot_y, unk8, flags, length; then `length` bytes.
  flags & 0x8000: rows of (skip, count, pixels[count])..., each row ending with a
                  skip byte that brings the total to w. Skipped pixels are transparent.
  otherwise:      w*h raw bytes, colour 0 = transparent.

usage: python tools/sprites.py [unpacked_dir] [out_dir]
"""
import os
import struct
import sys

import picture

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def parse_bank(data):
    if data[0] != 1 or data[1] != 0x13:
        raise ValueError("not an MCGA sprite bank")
    count, size = struct.unpack_from("<HI", data, 2)
    base = 8 + count * 8
    assert base + size == len(data), (base, size, len(data))
    sprites = []
    for i in range(count):
        name = data[8 + i * 8:12 + i * 8].decode("latin-1")
        (off,) = struct.unpack_from("<I", data, 12 + i * 8)
        sprites.append((name, decode_sprite(data, base + off)))
    return sprites


def decode_sprite(data, p):
    """Return dict with w, h, hot, unk8, flags and pixels (list, None = transparent)."""
    w, h, hx, hy, unk8, flags, length = struct.unpack_from("<HHhhHHH", data, p)  # hotspot is signed
    s = p + 14
    end = s + length
    px = [None] * (w * h)
    if flags & 0x8000:
        for y in range(h):
            x = 0
            while True:
                x += data[s]
                s += 1
                if x >= w:
                    break
                n = data[s]
                s += 1
                for _ in range(n):
                    px[y * w + x] = data[s]
                    s += 1
                    x += 1
        # length is rounded up to even
        assert end - s in (0, 1), f"RLE sprite length mismatch {s - p - 14} != {length}"
    else:
        assert length == w * h, f"raw sprite {w}x{h} length {length}"
        for i in range(w * h):
            v = data[s + i]
            px[i] = v if v else None
    return {"w": w, "h": h, "hot": (hx, hy), "unk8": unk8, "flags": flags, "px": px}


def write_sheet(path, sprites, pal, scale=2, cols=10, bg=(255, 0, 255)):
    cell_w = max(s["w"] for _, s in sprites) + 2
    cell_h = max(s["h"] for _, s in sprites) + 2
    rows = (len(sprites) + cols - 1) // cols
    W, H = cols * cell_w, rows * cell_h
    rgb = bytearray(bytes((40, 40, 40)) * (W * H))
    for k, (_, s) in enumerate(sprites):
        ox, oy = (k % cols) * cell_w + 1, (k // cols) * cell_h + 1
        for y in range(s["h"]):
            for x in range(s["w"]):
                v = s["px"][y * s["w"] + x]
                c = bg if v is None else pal[v * 3:v * 3 + 3]
                i = ((oy + y) * W + ox + x) * 3
                rgb[i:i + 3] = bytes(c)
    # nearest-neighbour upscale
    big = bytearray()
    for y in range(H):
        row = bytearray()
        for x in range(W):
            row += rgb[(y * W + x) * 3:(y * W + x) * 3 + 3] * scale
        big += bytes(row) * scale
    picture.write_png_rgb(path, W * scale, H * scale, bytes(big))


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "unpacked")
    dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "build", "png")
    os.makedirs(dst, exist_ok=True)
    with open(os.path.join(src, "MAINRINK.PMC"), "rb") as f:
        _, _, pal, _ = picture.decode(f.read())
    for name in sorted(os.listdir(src)):
        if not name.upper().endswith(".PMS"):
            continue
        with open(os.path.join(src, name), "rb") as f:
            sprites = parse_bank(f.read())
        out = os.path.join(dst, os.path.splitext(name)[0] + "_sprites.png")
        write_sheet(out, sprites, pal)
        rle = sum(1 for _, s in sprites if s["flags"] & 0x8000)
        print(f"{name:12} {len(sprites):3} sprites ({rle} RLE) -> {out}")
        print("   " + " ".join(n for n, _ in sprites))


if __name__ == "__main__":
    main()
