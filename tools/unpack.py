"""Decompress FACE OFF! packed data files (LZHUF).

The game's decoder (FACEOFF.EXE 0dfe:e257, after un-EXEPACKing) is the classic
LZHUF by Haruyasu Yoshizaki / Haruhiko Okumura (1988): LZSS with a 4096-byte
ring buffer and 60-byte lookahead, an adaptive Huffman tree over 314 symbols
(256 literals + 58 match lengths), and position high bits from a static code
table. The file is a uint32 LE unpacked size followed by the bitstream (MSB first).
One deviation: the tree is never rebuilt (no MAX_FREQ check); see _Huff.update.

usage:
  python tools/unpack.py <file> [out]       # unpack one file
  python tools/unpack.py --all [game_dir] [out_dir]
                                            # unpack every packed file (default game/ -> build/unpacked/)
  python tools/unpack.py --verify [game_dir]
                                            # check the .PAK/.BIN pairs decode byte-exact
"""
import os
import struct
import sys

N = 4096          # ring buffer size
F = 60            # lookahead size
THRESHOLD = 2
N_CHAR = 256 - THRESHOLD + F   # 314 symbols
T = N_CHAR * 2 - 1             # 627 tree nodes
R = T - 1                      # root


def _make_tables():
    # Upper 6 bits of a match position: (count of byte values, code length) per group.
    d_code, d_len = [], []
    code = 0
    for count, per, length in ((32, 32, 3), (48, 16, 4), (64, 8, 5), (48, 4, 6), (48, 2, 7), (16, 1, 8)):
        for k in range(count):
            d_code.append(code + k // per)
            d_len.append(length)
        code += count // per
    return bytes(d_code), bytes(d_len)


D_CODE, D_LEN = _make_tables()


class _Bits:
    def __init__(self, data, pos):
        self.data = data
        self.pos = pos
        self.buf = 0
        self.n = 0

    def _fill(self):
        while self.n <= 8:
            b = self.data[self.pos] if self.pos < len(self.data) else 0
            self.pos += 1
            self.buf |= b << (8 - self.n)
            self.n += 8

    def bit(self):
        self._fill()
        v = (self.buf >> 15) & 1
        self.buf = (self.buf << 1) & 0xFFFF
        self.n -= 1
        return v

    def byte(self):
        self._fill()
        v = self.buf >> 8
        self.buf = (self.buf << 8) & 0xFFFF
        self.n -= 8
        return v


class _Huff:
    def __init__(self):
        self.freq = [0] * (T + 1)
        self.prnt = [0] * (T + N_CHAR)
        self.son = [0] * T
        for i in range(N_CHAR):
            self.freq[i] = 1
            self.son[i] = i + T
            self.prnt[i + T] = i
        i, j = 0, N_CHAR
        while j <= R:
            self.freq[j] = self.freq[i] + self.freq[i + 1]
            self.son[j] = i
            self.prnt[i] = self.prnt[i + 1] = j
            i += 2
            j += 1
        self.freq[T] = 0xFFFF
        self.prnt[R] = 0

    def update(self, c):
        # Unlike stock LZHUF, the game never rebuilds the tree (no MAX_FREQ /
        # reconst): frequencies are 16-bit words that simply wrap.
        freq, son, prnt = self.freq, self.son, self.prnt
        c = prnt[c + T]
        while True:
            k = (freq[c] + 1) & 0xFFFF
            freq[c] = k
            l = c + 1
            if k > freq[l]:
                l += 1
                while k > freq[l]:
                    l += 1
                l -= 1
                freq[c] = freq[l]
                freq[l] = k
                i = son[c]
                prnt[i] = l
                if i < T:
                    prnt[i + 1] = l
                j = son[l]
                son[l] = i
                prnt[j] = c
                if j < T:
                    prnt[j + 1] = c
                son[c] = j
                c = l
            c = prnt[c]
            if c == 0:
                break


def is_packed(data):
    """True if the file has the 4-byte size header of a packed file."""
    if len(data) < 5:
        return False
    size = struct.unpack_from("<I", data)[0]
    return len(data) - 4 <= size * 9 // 8 + 16 and size < 0x100000


def unpack(data):
    size = struct.unpack_from("<I", data)[0]
    bits = _Bits(data, 4)
    huff = _Huff()
    son = huff.son
    ring = bytearray(b" " * N)
    r = N - F
    out = bytearray()
    while len(out) < size:
        c = son[R]
        while c < T:
            c = son[c + bits.bit()]
        c -= T
        huff.update(c)
        if c < 256:
            out.append(c)
            ring[r] = c
            r = (r + 1) & (N - 1)
        else:
            i = bits.byte()
            hi = D_CODE[i] << 6
            for _ in range(D_LEN[i] - 2):
                i = (i << 1) + bits.bit()
            pos = hi | (i & 0x3F)
            src = (r - pos - 1) & (N - 1)
            for k in range(c - 255 + THRESHOLD):
                b = ring[(src + k) & (N - 1)]
                out.append(b)
                ring[r] = b
                r = (r + 1) & (N - 1)
    del out[size:]
    return bytes(out)


HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
GAME = os.path.join(ROOT, "game")

# Files without the packed header (plain data, scripts, MIDI, the program itself).
NOT_PACKED_EXT = {"MUS", "EXE", "BAT", "BA", "BIN"}


def _read(path):
    with open(path, "rb") as f:
        return f.read()


def verify(game_dir):
    ok = True
    for packed, plain in (("GPLAYERS.PAK", "GPLAYERS.BIN"), ("GTEAMS.PAK", "GTEAMS.BIN")):
        got = unpack(_read(os.path.join(game_dir, packed)))
        want = _read(os.path.join(game_dir, plain))
        same = got == want
        ok &= same
        print(f"{packed} -> {plain}: {'OK' if same else 'MISMATCH'} ({len(got)} / {len(want)} bytes)")
    return ok


def unpack_all(game_dir, out_dir):
    results = {}
    for name in sorted(os.listdir(game_dir)):
        path = os.path.join(game_dir, name)
        ext = os.path.splitext(name)[1][1:].upper()
        if not os.path.isfile(path) or ext in NOT_PACKED_EXT:
            continue
        data = _read(path)
        if not is_packed(data):
            print(f"{name:14} skipped (no packed header)")
            continue
        results[name] = unpack(data)
        print(f"{name:14} {len(data):7} -> {len(results[name]):7}")
    os.makedirs(out_dir, exist_ok=True)
    for name, data in results.items():
        with open(os.path.join(out_dir, name), "wb") as f:
            f.write(data)
    print(f"{len(results)} files written to {out_dir}")


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 1
    if args[0] == "--verify":
        return 0 if verify(args[1] if len(args) > 1 else GAME) else 1
    if args[0] == "--all":
        unpack_all(args[1] if len(args) > 1 else GAME,
                   args[2] if len(args) > 2 else os.path.join(ROOT, "build", "unpacked"))
        return 0
    data = unpack(_read(args[0]))
    out = args[1] if len(args) > 1 else os.path.join(ROOT, "build", "unpacked", os.path.basename(args[0]))
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    with open(out, "wb") as f:
        f.write(data)
    print(f"{out}: {len(data)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
