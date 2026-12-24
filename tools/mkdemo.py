#!/usr/bin/env python3
"""mkdemo.py - builds core/demo_rom.c from demo/demo.asm and demo/font.txt.

A small 6502 assembler (official opcodes, labels, a few directives) for the
built-in demo, so that nothing has to be installed. "make demo" runs it.

Syntax: "label:", "name = expr", "* = expr", "mnemonic operand", "; comment",
.byte and .word (expressions), .text "ABC" (screen codes), .bits X..X (8 cells
per byte), .list (a Python expression that gives a list of bytes).
Expressions: $hex, %binary, + - * / & |, "<" low byte and ">" high byte.
"""
import math
import re
import sys

MODES = "imp acc imm zp zpx zpy abs abx aby inx iny ind rel".split()
OPS = {}


def ops(text):
    for line in text.strip().splitlines():
        name, *pairs = line.split()
        OPS[name] = {p.split(":")[0]: int(p.split(":")[1], 16) for p in pairs}


ops("""
adc imm:69 zp:65 zpx:75 abs:6D abx:7D aby:79 inx:61 iny:71
and imm:29 zp:25 zpx:35 abs:2D abx:3D aby:39 inx:21 iny:31
asl acc:0A zp:06 zpx:16 abs:0E abx:1E
bcc rel:90
bcs rel:B0
beq rel:F0
bit zp:24 abs:2C
bmi rel:30
bne rel:D0
bpl rel:10
brk imp:00
bvc rel:50
bvs rel:70
clc imp:18
cld imp:D8
cli imp:58
clv imp:B8
cmp imm:C9 zp:C5 zpx:D5 abs:CD abx:DD aby:D9 inx:C1 iny:D1
cpx imm:E0 zp:E4 abs:EC
cpy imm:C0 zp:C4 abs:CC
dec zp:C6 zpx:D6 abs:CE abx:DE
dex imp:CA
dey imp:88
eor imm:49 zp:45 zpx:55 abs:4D abx:5D aby:59 inx:41 iny:51
inc zp:E6 zpx:F6 abs:EE abx:FE
inx imp:E8
iny imp:C8
jmp abs:4C ind:6C
jsr abs:20
lda imm:A9 zp:A5 zpx:B5 abs:AD abx:BD aby:B9 inx:A1 iny:B1
ldx imm:A2 zp:A6 zpy:B6 abs:AE aby:BE
ldy imm:A0 zp:A4 zpx:B4 abs:AC abx:BC
lsr acc:4A zp:46 zpx:56 abs:4E abx:5E
nop imp:EA
ora imm:09 zp:05 zpx:15 abs:0D abx:1D aby:19 inx:01 iny:11
pha imp:48
php imp:08
pla imp:68
plp imp:28
rol acc:2A zp:26 zpx:36 abs:2E abx:3E
ror acc:6A zp:66 zpx:76 abs:6E abx:7E
rti imp:40
rts imp:60
sbc imm:E9 zp:E5 zpx:F5 abs:ED abx:FD aby:F9 inx:E1 iny:F1
sec imp:38
sed imp:F8
sei imp:78
sta zp:85 zpx:95 abs:8D abx:9D aby:99 inx:81 iny:91
stx zp:86 zpy:96 abs:8E
sty zp:84 zpx:94 abs:8C
tax imp:AA
tay imp:A8
tsx imp:BA
txa imp:8A
txs imp:9A
tya imp:98
""")


def screen_code(ch):
    if "A" <= ch <= "Z":
        return ord(ch) - 64
    if ch == "@":
        return 0
    if " " <= ch <= "?":
        return ord(ch)
    raise ValueError(f"no screen code for {ch!r}")


class Assembler:
    def __init__(self, source, base, size, name="demo.asm"):
        self.lines, self.name = source.splitlines(), name
        self.base, self.size = base, size
        self.sym = {}

    def value(self, expr):
        """number, or None while a label is still unknown"""
        e = expr.strip()
        part = None
        if e[:1] in "<>":
            part, e = e[0], e[1:]
        e = re.sub(r"\$([0-9A-Fa-f]+)", r"0x\1", e)
        e = re.sub(r"%([01]+)", r"0b\1", e)
        e = e.replace("/", "//")
        names = set(re.findall(r"(?<![0-9A-Za-z_])[A-Za-z_]\w*", e))
        if names - self.sym.keys():
            if self.final:
                raise NameError(", ".join(sorted(names - self.sym.keys())))
            return None
        v = int(eval(e, {"__builtins__": {}}, self.sym))
        return v & 255 if part == "<" else v >> 8 & 255 if part == ">" else v

    def emit(self, *data):
        for b in data:
            if not self.base <= self.pc < self.base + self.size:
                raise ValueError(f"address ${self.pc:04X} outside the ROM")
            if self.pc in self.used:
                raise ValueError(f"address ${self.pc:04X} used twice")
            self.used.add(self.pc)
            self.rom[self.pc - self.base] = b & 255
            self.pc += 1

    def instruction(self, op, arg):
        modes, a = OPS[op], arg.strip()
        if a in ("", "a"):
            self.emit(modes["acc"] if "acc" in modes else modes["imp"])
            return
        if a[0] == "#":
            self.emit(modes["imm"], self.check(self.value(a[1:]), 255))
            return
        if "rel" in modes:
            target = self.value(a)
            d = 0 if target is None else target - (self.pc + 2)
            if self.final and not -128 <= d <= 127:
                raise ValueError(f"branch too far ({d})")
            self.emit(modes["rel"], d)
            return
        for pattern, mode in ((r"\((.*),x\)$", "inx"), (r"\((.*)\),y$", "iny"), (r"\((.*)\)$", "ind")):
            m = re.match(pattern, a)
            if m:
                v = self.value(m[1]) or 0
                self.emit(modes[mode], v, *([v >> 8] if mode == "ind" else []))
                return
        index = ""
        if a[-2:] in (",x", ",y"):
            a, index = a[:-2], a[-1]
        v = self.value(a)
        short, long = {"": ("zp", "abs"), "x": ("zpx", "abx"), "y": ("zpy", "aby")}[index]
        if v is not None and v < 256 and short in modes:
            self.emit(modes[short], v)
        else:
            self.emit(modes[long], (v or 0), (v or 0) >> 8)

    def check(self, v, top):
        if v is None:
            return 0
        if not -128 <= v <= top:
            raise ValueError(f"value {v} too large")
        return v

    def line(self, text):
        text = re.sub(r';(?=(?:[^"]*"[^"]*")*[^"]*$).*', "", text).strip()
        m = re.match(r"([A-Za-z_]\w*):\s*(.*)", text)
        if m:
            name, text = m[1], m[2]
            if name in self.defined:
                raise ValueError(f"label {name} defined twice")
            self.defined.add(name)
            if self.sym.get(name) != self.pc:
                self.changed = True
            self.sym[name] = self.pc
        if not text:
            return
        m = re.match(r"(\*|[A-Za-z_]\w*)\s*=\s*(.+)", text)
        if m:
            v = self.value(m[2])
            if m[1] == "*":
                self.pc = v
            else:
                self.sym[m[1]] = v
            return
        op, _, arg = text.partition(" ")
        op = op.lower()
        if op == ".byte":
            self.emit(*(self.check(self.value(x), 255) for x in arg.split(",")))
        elif op == ".word":
            for x in arg.split(","):
                v = self.value(x) or 0
                self.emit(v, v >> 8)
        elif op == ".text":
            self.emit(*map(screen_code, re.fullmatch(r'\s*"(.*)"\s*', arg)[1]))
        elif op == ".bits":
            cells = arg.strip()
            if len(cells) % 8 or set(cells) - set("X."):
                raise ValueError(f"{len(cells)} cells")
            self.emit(*(int(cells[i:i + 8].replace("X", "1").replace(".", "0"), 2) for i in range(0, len(cells), 8)))
        elif op == ".list":
            self.emit(*eval(arg, {"sin": math.sin, "pi": math.pi, "range": range, "round": round}))
        else:
            self.instruction(op, arg.lower() if arg.strip().lower() == "a" else arg)

    def run(self):
        for n in range(8):
            self.final = n == 7 or (n > 0 and not self.changed)
            self.rom, self.used = bytearray(self.size), set()
            self.pc, self.changed, self.defined = self.base, False, set()
            for no, text in enumerate(self.lines, 1):
                try:
                    self.line(text)
                except Exception as e:
                    sys.exit(f"{self.name}:{no}: {e}\n  {text.strip()}")
            if self.final and not self.changed:
                return self.rom
        sys.exit(f"{self.name}: addresses do not settle")


def read_font(text):
    """Character set: 128 characters and their inverse, twice (4 KB)"""
    chars = bytearray(1024)
    blocks = re.split(r"\n\s*\n", re.sub(r"(?m)^; .*\n", "", text).strip("\n"))
    for block in blocks:
        name, *rows = block.splitlines()
        code = int(name[1:], 16) if re.fullmatch(r"\$[0-9A-F]{2}", name) else screen_code(name)
        if len(rows) > 8 or any(len(r) != 8 or set(r) - set("X.") for r in rows):
            sys.exit(f"font.txt: character {name}")
        for y, r in enumerate(rows):
            chars[code * 8 + y] = int(r.replace("X", "1").replace(".", "0"), 2)
    half = chars + bytes(b ^ 255 for b in chars)
    return half + half


def c_array(name, data):
    while data and data[-1] == 0:
        data = data[:-1]
    rows = (", ".join(f"0x{b:02X}" for b in data[i:i + 16]) for i in range(0, len(data), 16))
    return f"const uint8_t {name} = {{\n    " + ",\n    ".join(rows) + "\n};\n"


def main():
    asm = Assembler(open("demo/demo.asm").read(), 0xE000, 8192)
    rom = asm.run()
    font = read_font(open("demo/font.txt").read())
    with open("core/demo_rom.c", "w") as f:
        f.write("/*\n * demo_rom.c - the built-in demo (generated by tools/mkdemo.py from\n"
                " * demo/demo.asm and demo/font.txt, do not edit).\n"
                " * Own code, own characters, own music: no part of the C64's ROMs.\n */\n"
                '#include "demo_rom.h"\n\n')
        f.write(c_array("demo_kernal[8192]", rom) + "\n" + c_array("demo_chargen[4096]", font))
    code = max(a for a in asm.used if a < 0xFFFA) - 0xE000 + 1
    print(f"core/demo_rom.c: {code} bytes of code and data, {8186 - code} free")


if __name__ == "__main__":
    main()
