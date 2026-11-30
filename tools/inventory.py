"""List the original game's files with a first guess at each one's format.

Most data files start with a 4-byte little-endian size (the size after
unpacking) followed by LZHUF data; tools/unpack.py decodes them (see
docs/formats.md). .MUS files are standard MIDI.

usage: python tools/inventory.py [game_dir]
"""
import os
import struct
import sys

# Graphics files come in one variant per video card.
VIDEO_SUFFIX = {
    "PCG": "CGA", "PEG": "EGA", "PMC": "MCGA/VGA",
    "PCS": "CGA sprites", "PES": "EGA sprites", "PMS": "MCGA/VGA sprites",
}


def describe(path):
    with open(path, "rb") as f:
        data = f.read()
    ext = os.path.splitext(path)[1][1:].upper()
    if data[:4] == b"MThd":
        return "MIDI"
    if data[:2] == b"MZ":
        return "DOS MZ executable"
    if len(data) >= 4:
        unpacked = struct.unpack_from("<I", data)[0]
        if len(data) < unpacked < len(data) * 20:
            kind = VIDEO_SUFFIX.get(ext, ext)
            return f"{kind}: packed, {unpacked} bytes unpacked ({unpacked / len(data):.2f}x), next byte {data[4]:#04x}"
    return VIDEO_SUFFIX.get(ext, "raw / unknown")


def main():
    root = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "game")
    for name in sorted(os.listdir(root)):
        path = os.path.join(root, name)
        if os.path.isfile(path):
            print(f"{name:14} {os.path.getsize(path):8}  {describe(path)}")


if __name__ == "__main__":
    main()
