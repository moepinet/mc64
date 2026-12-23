#!/usr/bin/env python3
"""macro10.py - assembler for Microsoft's 6502 BASIC source of 1978, which was
written for MACRO-10, the assembler of the PDP-10. Knows just what that source
uses: conditions and macros in <angle brackets>, REPEAT, octal numbers, names
with six significant characters, "LDAI 5" for immediate and "LDADY P" for
indirect operands, DC"TEXT" with the top bit set in the last character.
Added: "$FFD2" for hex numbers and "AT address", which fills up with NOP.

usage: macro10.py source [NAME=value ...]      prints a listing
"""
import re
import sys

OPS = {}
for line in """
ADC 69 65 75 -- 6D 7D 79 61 71|AND 29 25 35 -- 2D 3D 39 21 31|ASL -- 06 16 -- 0E 1E -- -- --
BIT -- 24 -- -- 2C -- -- -- --|CMP C9 C5 D5 -- CD DD D9 C1 D1|CPX E0 E4 -- -- EC -- -- -- --
CPY C0 C4 -- -- CC -- -- -- --|DEC -- C6 D6 -- CE DE -- -- --|EOR 49 45 55 -- 4D 5D 59 41 51
INC -- E6 F6 -- EE FE -- -- --|JMP -- -- -- -- 4C -- -- -- --|JSR -- -- -- -- 20 -- -- -- --
LDA A9 A5 B5 -- AD BD B9 A1 B1|LDX A2 A6 -- B6 AE -- BE -- --|LDY A0 A4 B4 -- AC BC -- -- --
LSR -- 46 56 -- 4E 5E -- -- --|ORA 09 05 15 -- 0D 1D 19 01 11|ROL -- 26 36 -- 2E 3E -- -- --
ROR -- 66 76 -- 6E 7E -- -- --|SBC E9 E5 F5 -- ED FD F9 E1 F1|STA -- 85 95 -- 8D 9D 99 81 91
STX -- 86 -- 96 8E -- -- -- --|STY -- 84 94 -- 8C -- -- -- --""".strip().replace("\n", "|").split("|"):
    f = line.split()
    OPS[f[0]] = [None if c == "--" else int(c, 16) for c in f[1:]]
IMM, ZP, ZPX, ZPY, ABS, ABSX, ABSY, INDX, INDY = range(9)
PLAIN = dict(zip("BRK CLC CLD CLI CLV DEX DEY INX INY NOP PHA PHP PLA PLP RTI RTS SEC SED SEI TAX TAY TSX TXA TXS TYA".split(),
                 bytes.fromhex("00 18 D8 58 B8 CA 88 E8 C8 EA 48 08 68 28 40 60 38 F8 78 AA A8 BA 8A 9A 98")))
SHIFT = {"ASL": 0x0A, "LSR": 0x4A, "ROL": 0x2A, "ROR": 0x6A}
BRANCH = dict(zip("BPL BMI BVC BVS BCC BCS BNE BEQ".split(), range(0x10, 0x100, 0x20)))
IGNORE = {"TITLE", "SEARCH", "SALL", "SUBTTL", "PAGE", "PRINTX", "PURGE", "XLIST", "LIST", ".CREF", ".XCREF", "END"}
NAME = r"[A-Za-z.$%][\w.$%]*"


def short(name):
    return name.upper()[:6]


class Error(Exception):
    pass


class Assembler:
    """Runs over the text until all addresses are settled."""

    def __init__(self, text, given=None, file="source"):
        self.text, self.given, self.file = text, given or {}, file
        self.symbols, self.modes, self.labels = {}, {}, {}
        for self.last in (False, False, True):
            self.defined, self.memory, self.listing, self.missing = set(), {}, [], set()
            self.pc, self.radix, self.macros, self.count, self.made, self.ended = 0, 10, {}, 0, 0, False
            self.source, self.gaps = {}, []
            self.run(text, 1)
        if self.missing:
            raise Error("not defined: " + " ".join(sorted(self.missing)))

    # --- text -------------------------------------------------------------

    def closing(self, s, i, line):
        """position of the > that belongs to the < before s[i]"""
        depth, start = 1, line
        while i < len(s):
            c = s[i]
            if c == ";":
                i = s.find("\n", i)
                if i < 0:
                    break
                continue
            if c == '"' and s[i + 2:i + 3] == '"':          # one character
                i += 3
                continue
            if c == "<":
                depth += 1
            elif c == ">":
                depth -= 1
                if not depth:
                    return i
            i += 1
        raise Error(f"{self.file}:{start}: < without >")

    def run(self, s, line, macro=None):
        i = 0
        while i < len(s) and not self.ended:
            c = s[i]
            if c == "\n":
                line += 1
                i += 1
            elif c in " \t\r\f,":
                i += 1
            elif c == ";":
                i = s.find("\n", i)
                if i < 0:
                    return
            else:
                j = self.statement(s, i, line)
                line += s.count("\n", i, j)
                i = j

    def block(self, s, i, line):
        """,<...> after a condition: text, its line, position behind it"""
        m = re.compile(r"[\s,]*<").match(s, i)
        if not m:
            raise Error(f"{self.file}:{line}: < expected")
        end = self.closing(s, m.end(), line)
        return s[m.end():end], line + s.count("\n", i, m.end()), end + 1

    def statement(self, s, i, line):
        m = re.compile(rf"({NAME})::?!?(?!:)").match(s, i)
        if m:
            self.define(m.group(1), self.pc, line, True)
            return m.end()
        m = re.compile(rf"({NAME})[ \t]*==?:?[ \t]*").match(s, i)
        if m:
            end = self.end_of(s, m.end())
            name = short(m.group(1))
            self.define(name, self.given.get(name, self.value(s[m.end():end], line)), line)
            return end
        m = re.compile(NAME).match(s, i)
        word = m.group(0).upper() if m else ""
        j = m.end() if m else i
        if word == "COMMENT":
            m = re.compile(r"\s*(\S)").match(s, j)
            return s.index(m.group(1), m.end()) + 1
        if word in ("IFE", "IFN", "IFNDEF", "REPEAT"):
            k = s.index(",", j)
            what = s[j:k].strip()
            body, at, end = self.block(s, k, line)
            if word == "REPEAT":
                times = self.value(what, line)
            elif word == "IFNDEF":
                times = short(what) not in self.defined
            else:
                times = (self.value(what, line) == 0) == (word == "IFE")
            for _ in range(times):
                self.run(body, at)
            return end
        if word in ("IF1", "IF2"):
            body, at, end = self.block(s, j, line)
            if (word == "IF2") == self.last:
                self.run(body, at)
            return end
        if word == "DEFINE":
            m = re.compile(rf"\s*({NAME})[ \t]*(?:\(([^)]*)\))?").match(s, j)
            body, _, end = self.block(s, m.end(), line)
            self.macros[m.group(1).upper()] = ([a.strip() for a in (m.group(2) or "").split(",") if a.strip()], body)
            return end
        end = self.end_of(s, j)
        if word in self.macros:
            self.expand(word, s[j:end], line)
        elif word not in IGNORE:
            self.emit(word, s[i:end].strip(), s[j:end].strip().rstrip(",").strip(), line)
        elif word == "END":
            self.ended = True
        return end

    def end_of(self, s, i):
        while i < len(s) and s[i] not in "\n;":
            if s[i] == '"':
                k = s.find('"', i + 1, (s.find("\n", i) + len(s) + 1) % (len(s) + 1) or len(s))
                i = k if k > 0 else i
            i += 1
        return i

    def expand(self, word, args, line):
        names, body = self.macros[word]
        args = args.strip()
        if args.startswith("(") and args.endswith(")"):
            args = args[1:-1]
        parts, depth, quoted = [""], 0, False
        for c in args:
            quoted ^= c == '"'
            depth += 0 if quoted else (c == "<") - (c == ">")
            if c == "," and not depth and not quoted and len(parts) < len(names):
                parts.append("")
            else:
                parts[-1] += c
        parts = [p.strip() for p in parts]
        parts = [p[1:-1] if p[:1] == "<" and p[-1:] == ">" else p for p in parts]
        given = dict(zip(names, parts))
        self.made += 1
        made = f"%{self.made}"
        body = re.sub(NAME, lambda m: given.get(m.group(0), made if m.group(0)[0] == "%" else m.group(0)), body)
        if word == "DT":
            return self.bytes([ord(c) for c in parts[0].strip('"')], line)
        self.run(body, line)

    # --- values -----------------------------------------------------------

    def define(self, name, value, line, label=False):
        name = short(name)
        if label:
            if self.last and self.symbols.get(name) != value:
                raise Error(f"{self.file}:{line}: {name} moves")
            if name in self.defined:
                raise Error(f"{self.file}:{line}: {name} twice")
            self.labels[name] = value
        self.symbols[name] = value
        self.defined.add(name)

    def value(self, s, line):
        tokens = re.findall(rf'\^[ODB]\d+|"[^"]*"|\d+|\$[0-9A-F]+\b|{NAME}|\S', s)
        pos = 0

        def atom():
            nonlocal pos
            if pos >= len(tokens):
                raise Error(f"{self.file}:{line}: value expected in {s!r}")
            t = tokens[pos]
            pos += 1
            if t == "-":
                return -atom()
            if t == "+":
                return atom()
            if t in "<(":
                v = total()
                if pos >= len(tokens) or tokens[pos] not in ">)":
                    raise Error(f"{self.file}:{line}: bracket in {s!r}")
                pos += 1
                return v
            if t[0] == "^":
                return int(t[2:], {"O": 8, "D": 10, "B": 2}[t[1]])
            if re.fullmatch(r"\$[0-9A-F]+", t):
                return int(t[1:], 16)
            if t[0] == '"':
                v = 0
                for c in t[1:-1]:
                    v = v << 7 | ord(c)
                return v
            if t[0].isdigit():
                v = 0
                for c in t:                                 # the source has an 8 among octal numbers
                    v = v * self.radix + int(c)
                return v
            if t == ".":
                return self.pc
            n = short(t)
            if n not in self.symbols or (self.last and n not in self.symbols):
                self.missing.add(n)
                return 0x7FFF
            return self.symbols[n]

        def level(names, inner):
            def f():
                nonlocal pos
                v = inner()
                while pos < len(tokens) and tokens[pos] in names:
                    t = tokens[pos]
                    pos += 1
                    w = inner()
                    v = {"&": v & w, "!": v | w, "*": v * w, "/": v // w if w else 0, "+": v + w, "-": v - w}[t]
                return v
            return f

        total = level("+-", level("*/", level("&!", atom)))
        v = total()
        if pos != len(tokens):
            raise Error(f"{self.file}:{line}: {s!r} not understood")
        return v

    # --- code -------------------------------------------------------------

    def bytes(self, data, line):
        if self.last:
            self.listing.append((self.pc, bytes(b & 255 for b in data), line))
            for k, b in enumerate(data):
                if self.pc + k in self.memory:
                    raise Error(f"{self.file}:{line}: ${self.pc + k:04X} used twice (line {self.source[self.pc + k]})")
                self.memory[self.pc + k], self.source[self.pc + k] = b & 255, line
        self.pc += len(data)

    def emit(self, word, whole, rest, line):
        if word == "ORG":
            self.pc = self.value(rest, line)
        elif word == "AT":
            v = self.value(rest, line)
            if self.last and self.pc > v:
                raise Error(f"{self.file}:{line}: ${self.pc:04X} is behind ${v:04X}")
            if self.last:
                self.gaps.append((self.pc, v))
            self.bytes([0xEA] * (v - self.pc), line)
        elif word == "BLOCK":
            self.pc += self.value(rest, line)
        elif word == "RADIX":
            self.radix = int(rest)
        elif word == "DC":
            t = rest.strip("()").strip('"').encode()
            self.bytes(t[:-1] + bytes([t[-1] | 0x80]), line)
        elif word == "ADR":
            v = self.value(rest, line)
            self.bytes([v, v >> 8], line)
        elif word == "EXP" and rest:
            self.bytes([self.value(x, line) for x in self.split(rest)], line)
        elif word == "XWD":
            self.bytes([self.value(self.split(rest)[1], line)], line)
        elif word in PLAIN and not rest:
            self.bytes([PLAIN[word]], line)
        elif word in SHIFT and rest in ("A", ""):
            self.bytes([SHIFT[word]], line)
        elif word in BRANCH:
            d = self.value(rest, line) - self.pc - 2
            if self.last and not -128 <= d <= 127:
                raise Error(f"{self.file}:{line}: {whole} is {d} bytes away")
            self.bytes([BRANCH[word], d], line)
        elif word == "JMPD":
            v = self.value(rest, line)
            self.bytes([0x6C, v, v >> 8], line)
        elif word in OPS:
            self.operation(word, rest, line)
        elif word[:3] in OPS and word[3:] == "I":
            self.bytes([OPS[word[:3]][IMM], self.value(rest, line)], line)
        elif word[:3] in OPS and word[3:] == "DY":
            self.bytes([OPS[word[:3]][INDY], self.value(rest, line)], line)
        else:                                               # just a number
            self.bytes([self.value(whole.rstrip(", \t"), line)], line)

    @staticmethod
    def split(s):
        return [x.strip() for x in re.findall(r'(?:"[^"]*"|[^,"])+', s)]

    def operation(self, word, rest, line):
        codes, parts = OPS[word], self.split(rest)
        index = {"X": 1, "Y": 2}[parts[1].upper()] if len(parts) > 1 else 0
        before = len(self.missing)
        v = self.value(parts[0], line)
        self.count += 1
        if self.count not in self.modes:                    # decided once, so that nothing moves later
            self.modes[self.count] = 0 <= v < 256 and len(self.missing) == before and codes[ZP + index] is not None
        if self.modes[self.count]:
            self.bytes([codes[ZP + index], v], line)
        elif codes[ABS + index] is None:
            raise Error(f"{self.file}:{line}: {word} {rest} does not exist")
        else:
            self.bytes([codes[ABS + index], v, v >> 8], line)


def main():
    given = {k.upper(): int(v, 0) for k, v in (a.split("=") for a in sys.argv[2:])}
    text = open(sys.argv[1]).read()
    try:
        a = Assembler(text, given, sys.argv[1])
    except Error as e:
        sys.exit(str(e))
    lines = text.split("\n")
    names = {}
    for n, v in a.labels.items():
        names.setdefault(v, []).append(n)
    for at, data, line in a.listing:
        for n in names.pop(at, []):
            print(f"{at:04X}            {n}:")
        print(f"{at:04X} {data[:3].hex(' '):9} {line:5} {lines[line - 1].strip()[:80]}")


if __name__ == "__main__":
    main()
