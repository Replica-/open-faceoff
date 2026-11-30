"""Load FACEOFF.EXE (16-bit MZ) and disassemble parts of it with capstone.

usage:
  python tools/mz.py info
  python tools/mz.py find <text>             # find a string in the load image
  python tools/mz.py dis <seg:off|imgoff> [n] # disassemble n instructions (seg is relative to load image)
  python tools/mz.py xref <word-hex>         # find code that uses a 16-bit immediate/displacement
"""
import os
import struct
import sys

import capstone

# The shipped EXE is EXEPACKed; run tools/unexepack.py first to make this file.
EXE = os.environ.get("FACEOFF_EXE") or os.path.join(os.path.dirname(__file__), "..", "build", "exe", "FACEOFF.EXE")


class MZ:
    def __init__(self, path=EXE):
        data = open(path, "rb").read()
        (sig, last, pages, nrel, hdr_par, minalloc, maxalloc, ss, sp, csum, ip, cs, reloff) = struct.unpack_from(
            "<2s12H", data)
        size = pages * 512 - (512 - last if last else 0)
        self.hdr = hdr_par * 16
        self.image = data[self.hdr:size]
        self.entry = (cs, ip)
        self.stack = (ss, sp)
        self.relocs = [struct.unpack_from("<HH", data, reloff + 4 * i)[::-1] for i in range(nrel)]
        # relocs as (seg, off) -> list of segment values found there
        self.segs = sorted({struct.unpack_from("<H", self.image, s * 16 + o)[0] for o, s in
                            [(r[1], r[0]) for r in self.relocs]} | {cs})
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_16)

    def lin(self, seg, off):
        return seg * 16 + off

    def dis(self, lin, n=40):
        out = []
        for ins in self.md.disasm(self.image[lin:lin + n * 8], lin):
            out.append(ins)
            if len(out) >= n:
                break
        return out


def parse_addr(s):
    if ":" in s:
        a, b = s.split(":")
        return int(a, 16) * 16 + int(b, 16)
    return int(s, 16)


def main():
    m = MZ()
    cmd = sys.argv[1]
    if cmd == "info":
        print(f"image {len(m.image):#x} bytes, entry {m.entry[0]:04x}:{m.entry[1]:04x}, stack {m.stack[0]:04x}:{m.stack[1]:04x}")
        print(f"{len(m.relocs)} relocs; segments: {' '.join(f'{s:04x}' for s in m.segs)}")
    elif cmd == "find":
        t = sys.argv[2].encode()
        i = m.image.find(t)
        while i >= 0:
            print(f"{i:#07x}")
            i = m.image.find(t, i + 1)
    elif cmd == "dis":
        lin = parse_addr(sys.argv[2])
        n = int(sys.argv[3]) if len(sys.argv) > 3 else 40
        for ins in m.dis(lin, n):
            seg = max([s for s in m.segs if s * 16 <= ins.address] or [0])
            print(f"{seg:04x}:{ins.address - seg * 16:04x}  {ins.bytes.hex():16} {ins.mnemonic} {ins.op_str}")
    elif cmd == "xref":
        w = struct.pack("<H", int(sys.argv[2], 16))
        i = m.image.find(w)
        while i >= 0:
            print(f"{i:#07x}  {m.image[max(0, i - 3):i + 2].hex()}")
            i = m.image.find(w, i + 1)


if __name__ == "__main__":
    main()
