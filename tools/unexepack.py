"""Undo Microsoft EXEPACK on FACEOFF.EXE and write a plain MZ file with relocations.

usage: python tools/unexepack.py [in.exe] [out.exe]
default: game/FACEOFF.EXE -> build/exe/FACEOFF.EXE
"""
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)


def unexepack(data):
    (sig, last, pages, nrel, hdr_par, minalloc, maxalloc, ss, sp, csum, ip, cs, reloff) = struct.unpack_from(
        "<2s12H", data)
    assert sig == b"MZ"
    size = pages * 512 - ((512 - last) if last else 0)
    image = data[hdr_par * 16:size]

    hoff = cs * 16
    fields = struct.unpack_from("<8H", image, hoff)
    if image[hoff + 16:hoff + 18] == b"RB":
        real_ip, real_cs, _mem, exepack_size, real_sp, real_ss, dest_len, skip_len = fields
    elif image[hoff + 14:hoff + 16] == b"RB":
        real_ip, real_cs, _mem, exepack_size, real_sp, real_ss, dest_len = fields[:7]
        skip_len = 1
    else:
        raise ValueError("no EXEPACK signature")
    block = image[hoff:hoff + exepack_size]

    # Decompress backwards, in place.
    packed = image[:hoff - (skip_len - 1) * 16]
    out = bytearray(dest_len * 16)
    out[:len(packed)] = packed
    i = len(packed)
    for _ in range(16):  # padding
        if packed[i - 1] != 0xFF:
            break
        i -= 1
    j = len(out)
    while True:
        cmd = packed[i - 1]
        length = packed[i - 3] | packed[i - 2] << 8
        i -= 3
        op = cmd & 0xFE
        if op == 0xB0:
            val = packed[i - 1]
            i -= 1
            out[j - length:j] = bytes([val]) * length
        elif op == 0xB2:
            out[j - length:j] = packed[i - length:i]
            i -= length
        else:
            raise ValueError(f"bad EXEPACK command {cmd:#x} at {i}")
        j -= length
        if cmd & 1:
            break
    out[:i] = packed[:i]  # the untouched prefix stays as it was

    # Relocation table: 16 groups of (count, offsets...) for segments 0x0000, 0x1000, ...
    marker = block.find(b"Packed file is corrupt")
    assert marker >= 0
    p = marker + len(b"Packed file is corrupt")
    relocs = []
    for group in range(16):
        (count,) = struct.unpack_from("<H", block, p)
        p += 2
        for _ in range(count):
            (off,) = struct.unpack_from("<H", block, p)
            p += 2
            relocs.append((off, group * 0x1000))

    # Trim to the real program size (EXEPACK pads dest_len up).
    hdr_len = 0x20 + 4 * len(relocs)
    hdr_len = (hdr_len + 511) // 512 * 512
    total = hdr_len + len(out)
    extra_par = max(0, minalloc - (dest_len * 16 - len(image)) // 16)
    hdr = bytearray(hdr_len)
    struct.pack_into("<2s13H", hdr, 0, b"MZ", total % 512, (total + 511) // 512, len(relocs), hdr_len // 16,
                     extra_par, maxalloc, real_ss, real_sp, 0, real_ip, real_cs, 0x20, 0)
    for k, (off, seg) in enumerate(relocs):
        struct.pack_into("<HH", hdr, 0x20 + 4 * k, off, seg)
    return bytes(hdr) + bytes(out), (real_cs, real_ip), len(relocs)


def main():
    src = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "game", "FACEOFF.EXE")
    dst = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "build", "exe", "FACEOFF.EXE")
    with open(src, "rb") as f:
        data = f.read()
    result, entry, nrel = unexepack(data)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    with open(dst, "wb") as f:
        f.write(result)
    print(f"{dst}: {len(result)} bytes, entry {entry[0]:04x}:{entry[1]:04x}, {nrel} relocations")


if __name__ == "__main__":
    main()
