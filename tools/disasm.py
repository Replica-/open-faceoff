"""Recursive-descent disassembler for the unpacked FACEOFF.EXE.

Splits the program into functions starting from main() and every call found,
annotates string references (DS offsets that start a C string) and known
names from tools/names.txt, and writes:

  build/re/funcs/<seg>_<off>.asm   one listing per function
  build/re/index.txt               every function: size, callers, callees, strings used
  build/re/calls.txt               call tree from main (depth-limited)

usage: python tools/disasm.py [--tree-depth N]
       python tools/disasm.py --show SEG:OFF     # print one function listing
"""
import os
import re
import struct
import sys

import capstone

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)
import mz  # noqa: E402

OUT = os.path.join(ROOT, "build", "re")
DS_SEG = 0x2016
CODE_SEGS = (0x0000, 0x0DFE, 0x1C26)
MAIN = (0x0000, 0xC45E)


def load_names():
    names = {}
    path = os.path.join(HERE, "names.txt")
    if os.path.exists(path):
        for line in open(path, encoding="utf-8"):
            line = line.split("#", 1)[0].strip()
            if not line:
                continue
            addr, name = line.split(None, 1)
            if addr.lower().startswith("ds:"):
                names[("ds", int(addr[3:], 16))] = name.strip()
            else:
                s, o = addr.split(":")
                names[(int(s, 16), int(o, 16))] = name.strip()
    return names


class Program:
    def __init__(self):
        self.m = mz.MZ()
        self.img = self.m.image
        self.md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_16)
        self.md.detail = False
        self.names = load_names()
        self.ds = DS_SEG * 16
        self.funcs = {}  # (seg, off) -> dict

    def seg_limit(self, seg):
        later = [s for s in CODE_SEGS if s > seg]
        return (later[0] if later else DS_SEG) * 16

    def string_at(self, off):
        p = self.ds + off
        if not (0 <= p < len(self.img)):
            return None
        end = self.img.find(b"\0", p, p + 120)
        if end < 0 or end - p < 3:
            return None
        s = self.img[p:end]
        if all(32 <= c < 127 or c in (9, 10, 13) for c in s):
            return s.decode("latin-1")
        return None

    def name(self, seg, off):
        return self.names.get((seg, off), f"sub_{seg:04x}_{off:04x}")

    def disasm_func(self, seg, off):
        """Return (instructions sorted, callees set)."""
        base = seg * 16
        limit = self.seg_limit(seg)
        todo = [off]
        seen = {}
        callees = set()
        while todo:
            o = todo.pop()
            while True:
                lin = base + o
                if o in seen or lin >= limit:
                    break
                ins = next(self.md.disasm(self.img[lin:lin + 16], o), None)
                if ins is None:
                    break
                seen[o] = ins
                mn, op = ins.mnemonic, ins.op_str
                nxt = o + ins.size
                if mn == "lcall" and ins.bytes[0] == 0x9A:
                    t_off, t_seg = struct.unpack_from("<HH", ins.bytes, 1)
                    callees.add((t_seg, t_off))
                elif mn == "call" and ins.bytes[0] == 0xE8:
                    t = int(op, 16) & 0xFFFF
                    callees.add((seg, t))
                if mn in ("ret", "retf", "iret") or (mn == "jmp" and not op.startswith("0x")):
                    break
                if mn.startswith("j") or mn in ("loop", "loope", "loopne", "jcxz"):
                    if op.startswith("0x"):
                        t = int(op, 16) & 0xFFFF
                        if mn == "jmp":
                            if ins.bytes[0] == 0xEA:  # far jmp
                                break
                            o = t
                            continue
                        todo.append(t)
                o = nxt
        return [seen[k] for k in sorted(seen)], callees

    def analyse(self, roots):
        work = list(roots)
        while work:
            f = work.pop()
            if f in self.funcs or f[0] not in CODE_SEGS:
                continue
            ins, callees = self.disasm_func(*f)
            self.funcs[f] = {"ins": ins, "callees": callees, "callers": set()}
            work.extend(callees)
        for f, d in self.funcs.items():
            for c in d["callees"]:
                if c in self.funcs:
                    self.funcs[c]["callers"].add(f)

    def annotate(self, seg, ins):
        op = ins.op_str
        notes = []
        if ins.mnemonic == "lcall" and ins.bytes[0] == 0x9A:
            t_off, t_seg = struct.unpack_from("<HH", ins.bytes, 1)
            notes.append(self.name(t_seg, t_off))
        elif ins.mnemonic == "call" and ins.bytes[0] == 0xE8:
            notes.append(self.name(seg, int(op, 16) & 0xFFFF))
        for m_ in re.finditer(r"0x([0-9a-f]{3,4})\b", op):
            v = int(m_.group(1), 16)
            if ("ds", v) in self.names:
                notes.append(self.names[("ds", v)])
            elif ins.mnemonic in ("mov", "push") and "ptr" not in op:
                s = self.string_at(v)
                if s:
                    notes.append(repr(s[:50]))
        for m_ in re.finditer(r"\[0x([0-9a-f]+)\]", op):
            v = int(m_.group(1), 16)
            if ("ds", v) in self.names:
                notes.append(self.names[("ds", v)])
        return "  ; " + ", ".join(notes) if notes else ""

    def listing(self, f):
        seg, off = f
        d = self.funcs[f]
        lines = [f"; {self.name(seg, off)}  ({seg:04x}:{off:04x})",
                 "; callers: " + " ".join(self.name(*c) for c in sorted(d["callers"]))]
        prev_end = None
        for ins in d["ins"]:
            if prev_end is not None and ins.address != prev_end:
                lines.append("        ...")
            lines.append(f"{seg:04x}:{ins.address:04x}  {ins.bytes.hex():14} {ins.mnemonic} {ins.op_str}"
                         + self.annotate(seg, ins))
            prev_end = ins.address + ins.size
        return "\n".join(lines)

    def strings_used(self, f):
        out = []
        for ins in self.funcs[f]["ins"]:
            if ins.mnemonic in ("mov", "push") and "ptr" not in ins.op_str:
                for m_ in re.finditer(r"0x([0-9a-f]{3,4})\b", ins.op_str):
                    s = self.string_at(int(m_.group(1), 16))
                    if s:
                        out.append(s[:30])
        return out


def main():
    p = Program()
    p.analyse([MAIN])
    if "--show" in sys.argv:
        s, o = (int(x, 16) for x in sys.argv[sys.argv.index("--show") + 1].split(":"))
        if (s, o) not in p.funcs:
            p.analyse([(s, o)])
        print(p.listing((s, o)))
        return
    depth = int(sys.argv[sys.argv.index("--tree-depth") + 1]) if "--tree-depth" in sys.argv else 3
    os.makedirs(os.path.join(OUT, "funcs"), exist_ok=True)
    for f in p.funcs:
        with open(os.path.join(OUT, "funcs", f"{f[0]:04x}_{f[1]:04x}.asm"), "w", encoding="utf-8") as fh:
            fh.write(p.listing(f) + "\n")
    with open(os.path.join(OUT, "index.txt"), "w", encoding="utf-8") as fh:
        for f in sorted(p.funcs):
            d = p.funcs[f]
            strs = p.strings_used(f)
            fh.write(f"{f[0]:04x}:{f[1]:04x} {p.name(*f):28} ins={len(d['ins']):4} "
                     f"callers={len(d['callers']):3} callees={len(d['callees']):3}"
                     + (f"  strings: {strs[:6]}" if strs else "") + "\n")
    with open(os.path.join(OUT, "calls.txt"), "w", encoding="utf-8") as fh:
        done = set()

        def walk(f, lvl):
            d = p.funcs.get(f)
            tag = "" if f not in done else "  (see above)"
            strs = p.strings_used(f)[:3] if d else []
            fh.write("  " * lvl + f"{p.name(*f)} [{f[0]:04x}:{f[1]:04x}]" + (f" {strs}" if strs else "") + tag + "\n")
            if f in done or not d or lvl >= depth:
                return
            done.add(f)
            for c in sorted(d["callees"]):
                walk(c, lvl + 1)

        walk(MAIN, 0)
    print(f"{len(p.funcs)} functions -> {OUT}")


if __name__ == "__main__":
    main()
