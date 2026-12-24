#!/usr/bin/env python3
"""mkroms.py - builds our own C64 ROMs from rom/: core/builtin_rom.c, which is
part of the program, and the same as files in build/free.

rom/basic.mac is Microsoft's BASIC (MIT license) with changes for the C64, see
tools/macro10.py. rom/kernal.asm goes through the assembler of tools/mkdemo.py
with these additions:
.block / .end      code without a fixed address; it goes into a free gap
.region a, b       where the following blocks may go
.asc "TEXT"        PETSCII (upper case), .asc+ sets bit 7 of the last one
.call NAME         function KC_NAME of our own KERNAL (core/kernal.c)
.keys              keyboard tables from rom/keys.py
Programs call the C64's ROMs at well-known addresses. Those entries are fixed
("* = ..."). Free places of the KERNAL ROM contain RTS.
"""
import os
import re
import sys

import macro10
from mkdemo import Assembler, c_array, read_font

sys.path.insert(0, "rom")
import keys                                     # noqa: E402


def kernal_constants():
    """KC_... numbers and KERNAL_... addresses from core/kernal.h"""
    text = re.sub(r"/\*.*?\*/", "", open("core/kernal.h").read(), flags=re.S)
    names = [n for block in re.findall(r"enum \{(.*?)\}", text, re.S) for n in re.findall(r"\bKC_\w+", block)]
    found = {n: i for i, n in enumerate(names)}
    found.update((n, int(v, 16)) for n, v in re.findall(r"(KERNAL_\w+) = (0x\w+)", text))
    found["KERNAL_OPCODE"] = int(re.search(r"KERNAL_OPCODE (0x\w+)", text)[1], 16)
    return found


class RomAssembler(Assembler):
    def __init__(self, source, name):
        super().__init__(source, 0xA000, 0x6000, name)
        self.place, self.blocks = {}, []
        self.known = kernal_constants()

    def line(self, text):
        t = text.split(";")[0].strip() if '"' not in text else text.strip()
        m = re.match(r"([A-Za-z_]\w*:)\s*(\.asc.*)", t)
        if m:
            super().line(m[1])
            t = m[2]
        if t.startswith(".region"):
            self.region = tuple(self.value(x) for x in t[7:].split(","))
        elif t.startswith(".call") or re.match(r"\w+:\s*\.call", t):
            if t[0] != ".":
                super().line(t[:t.index(":") + 1])
            self.emit(self.known["KERNAL_OPCODE"], self.known["KC_" + t.split()[-1]])
        elif t.startswith("* = KERNAL_"):
            self.pc = self.known[t[4:].strip()]
        elif t == ".keys":
            for self.pc, data in keys.tables(self.pc):
                self.emit(*data)
        elif t == ".block":
            self.back, self.no = self.pc, len(self.blocks)
            self.pc = self.start = self.place.get(self.no, 0x10000 + 0x1000 * self.no)
        elif t == ".end":
            self.blocks.append((self.start, self.pc - self.start, self.region))
            self.pc, self.start = self.back, None
        elif t.startswith(".asc"):
            data = [ord(c) for c in re.search(r'"(.*)"', t)[1]]
            if t.startswith(".asc+"):
                data[-1] |= 128
            self.emit(*data)
        else:
            super().line(text)

    def emit(self, *data):
        if self.pc >= 0x10000 and not self.final:       # first pass: only the length counts
            self.pc += len(data)
        else:
            super().emit(*data)

    def run(self):
        for n in range(12):
            self.final = n > 2 and not self.changed
            self.rom, self.used, self.blocks = bytearray(self.size), set(), []
            self.pc, self.changed, self.defined, self.region = self.base, False, set(), None
            overlaps = []
            for no, text in enumerate(self.lines, 1):
                try:
                    self.line(text)
                except ValueError as e:
                    if self.final or "used twice" not in str(e):
                        sys.exit(f"{self.name}:{no}: {e}\n  {text.strip()}")
                    overlaps.append(no)
                except Exception as e:
                    sys.exit(f"{self.name}:{no}: {e}\n  {text.strip()}")
            if self.final and not self.changed:
                return self.rom
            if n == 0:
                self.allocate()
                self.changed = True
        sys.exit(f"{self.name}: addresses do not settle")

    def allocate(self):
        """largest block first into the smallest gap that fits"""
        busy = set(self.used)
        for no in sorted(range(len(self.blocks)), key=lambda i: -self.blocks[i][1]):
            size, (lo, hi) = self.blocks[no][1], self.blocks[no][2]
            gaps, a = [], lo
            while a <= hi:
                b = a
                while b <= hi and b not in busy:
                    b += 1
                if b - a >= size:
                    gaps.append((b - a, a))
                a = b + 1
            if not gaps:
                sys.exit(f"{self.name}: no room for a block of {size} bytes")
            self.place[no] = min(gaps)[1]
            busy.update(range(self.place[no], self.place[no] + size))


HEADER = """/*
 * builtin_rom.c - our own ROMs of the C64 (generated by tools/mkroms.py from
 * rom/, do not edit; see rom/README.md).
 *
 * BASIC is Microsoft's 6502 BASIC of 1978 with our changes for the C64:
 * Copyright (c) Microsoft Corporation, MIT License (rom/LICENSE-MICROSOFT.txt).
 * KERNAL and characters are our own.
 */
#include "builtin_rom.h"

"""


def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "build/free"
    asm = RomAssembler(open("rom/kernal.asm").read(), "rom/kernal.asm")
    rom = asm.run()
    try:
        basic = macro10.Assembler(open("rom/basic.mac").read(), file="rom/basic.mac")
    except macro10.Error as e:
        sys.exit(str(e))
    code = {a: b for a, b in basic.memory.items() if a >= 0xA000}
    if asm.used & code.keys():
        sys.exit(f"${min(asm.used & code.keys()):04X} is used by BASIC and KERNAL")
    for a, b in code.items():
        rom[a - 0xA000] = b
    for a in range(0xE500, 0xFFFA):
        if a not in asm.used:
            rom[a - 0xA000] = 0x60
    os.makedirs(out, exist_ok=True)
    font = read_font(open("demo/font.txt").read())
    if os.path.exists("rom/chargen.py"):
        import runpy
        font = runpy.run_path("rom/chargen.py")["chargen"](open("demo/font.txt").read())
    for name, data in (("basic", rom[:8192]), ("kernal", rom[0x4000:]), ("chargen", font)):
        with open(f"{out}/{name}.rom", "wb") as f:
            f.write(data)
    with open("core/builtin_rom.c", "w") as f:
        f.write(HEADER + "\n".join(c_array(f"builtin_{name}[{len(data)}]", bytes(data)) for name, data in
                                   (("basic", rom[:8192]), ("kernal", rom[0x4000:]), ("chargen", font))))
    with open(f"{out}/symbols.txt", "w") as f:
        names = [(v, k) for k, v in list(asm.sym.items()) + list(basic.labels.items()) if v and v >= 0xA000]
        f.writelines(f"{v:04X} {k}\n" for v, k in sorted(names))
    print(f"{out}: KERNAL {len(asm.used)} bytes of {0x1B00}, BASIC {len(code)} bytes")


if __name__ == "__main__":
    main()
