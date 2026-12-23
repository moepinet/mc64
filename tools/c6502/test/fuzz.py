"""fuzz.py - random C programs: clang for this computer against the 6502 code
usage: fuzz.py first last"""
import os
import random
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import build

OUT = os.path.join(HERE, "../../../build/c6502")
TYPES = ["uint8_t", "uint16_t", "int16_t", "uint32_t", "int8_t", "int32_t"]
WEIGHT = [6, 5, 3, 1, 1, 1]
BITS = {"uint8_t": 8, "uint16_t": 16, "int16_t": 16, "uint32_t": 32, "int8_t": 8, "int32_t": 32}


class Program:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.functions, self.globals, self.arrays, self.n, self.k = [], [], [], 0, 0
        self.calls = self.called = False
        self.lines = []

    def type(self):
        return self.r.choices(TYPES, WEIGHT)[0]

    def constant(self, t):
        r = self.r
        b = BITS[t]
        v = r.choice([0, 1, 2, 3, 7, 8, 15, 16, 127, 128, 255, 256, 1000, 32767, 65535, r.getrandbits(8), r.getrandbits(16)])
        v &= (1 << b) - 1
        if not t.startswith("u"):
            v &= (1 << b - 1) - 1
            if r.random() < 0.2:
                v = -v
        return f"(({t}){v}{'L' if b == 32 else ''})"

    def expr(self, t, depth, names):
        """an expression of type t"""
        r = self.r
        b = BITS[t]
        k = r.random()
        names = self.allowed(names)
        if depth <= 0 or k < 0.12:
            fit = [n for n, u in names if u == t]
            if fit and r.random() < 0.7:
                return r.choice(fit)
            if names and r.random() < 0.6:
                return f"({t})" + r.choice(names)[0]
            return self.constant(t)
        if k < 0.20 and self.arrays and not self.calls:
            a, u, n = r.choice(self.arrays)
            return f"({t}){a}[{self.index(n, depth - 1, names)}]"
        if k < 0.26:
            return f"({t})({self.cond(depth - 1, names)} ? {self.expr(t, depth - 1, names)} : {self.expr(t, depth - 1, names)})"
        if k < 0.32:
            return f"({t})({self.cond(depth - 1, names)})"
        if k < 0.38:
            u = self.type()
            return f"({t})({self.expr(u, depth - 1, names)})"
        if k < 0.46 and self.functions and self.calls and not self.called:
            self.called = True
            f, ret, params = r.choice(self.functions)
            return f"({t}){f}({', '.join(self.expr(p, depth - 2, names) for p in params)})"
        u = t if t.startswith("u") or b == 32 else "u" + t              # no signed overflow
        c = "uint16_t" if b < 32 else "uint32_t"
        x, y = self.expr(t, depth - 1, names), self.expr(t, depth - 1, names)
        op = r.choice(["+", "+", "-", "-", "&", "|", "^", "<<", ">>", "*", "/", "%", "~"])
        if op == "~":
            return f"({t})~{x}"
        if op == "<<":
            n = str(r.randrange(b)) if r.random() < 0.8 else f"({self.expr('uint8_t', 1, names)} & {b - 1})"
            return f"({t})(({c}){x} << {n})"
        if op == ">>":
            n = str(r.randrange(b)) if r.random() < 0.8 else f"({self.expr('uint8_t', 1, names)} & {b - 1})"
            return f"({t})({x} >> {n})"
        if op in "/%":
            if not t.startswith("u"):
                return f"({t})({x} {op} {r.choice([2, 3, 5, 8, 10, 100, -3])})"
            y = f"({t})({y} | 1)" if r.random() < 0.4 else f"({t}){r.choice([1, 2, 3, 5, 7, 8, 10, 16, 21, 40, 100, 200])}"
            return f"({t})({x} {op} {y})"
        if op in "+-*" and t in ("int32_t",):
            return f"({t})((uint32_t){x} {op} (uint32_t){y})"
        if b == 8 and op != "*" and r.random() < 0.5:                      # as usual in C: with int
            return f"({t})({x} {op} {y})"
        return f"({t})(({c}){x} {op} ({c}){y})"

    def allowed(self, names):
        return [n for n in names if n[0][0] != "g"] if self.calls else names

    def full(self):
        """a new full expression: either one call and otherwise only local variables, or no call,
        because C leaves the order open"""
        self.calls, self.called = self.r.random() < 0.35, False

    def index(self, n, depth, names):
        r = self.r
        if r.random() < 0.3:
            return str(r.randrange(n))
        if n & n - 1 == 0:
            return f"({self.expr('uint8_t' if n <= 256 else 'uint16_t', depth, names)} & {n - 1})"
        return f"({self.expr('uint8_t' if n <= 256 else 'uint16_t', depth, names)} % {n})"

    def cond(self, depth, names):
        r = self.r
        k = r.random()
        if k < 0.15 and depth > 0:
            return f"({self.cond(depth - 1, names)} {r.choice(['&&', '||'])} {self.cond(depth - 1, names)})"
        if k < 0.2 and depth > 0:
            return f"!({self.cond(depth - 1, names)})"
        t = self.type()
        x = self.expr(t, depth, names)
        if k < 0.35:
            return f"({x} & {self.constant(t)})"
        if k < 0.45:
            return f"({x} & {1 << r.randrange(min(BITS[t], 15) - 1)})"
        y = self.expr(t, depth, names) if r.random() < 0.5 else self.constant(t)
        return f"({x} {r.choice(['==', '!=', '<', '>', '<=', '>='])} {y})"

    def place(self, names, depth):
        r = self.r
        if self.arrays and r.random() < 0.35:
            a, u, n = r.choice(self.arrays)
            return f"{a}[{self.index(n, depth, names)}]", u
        return r.choice(names)

    def block(self, depth, names, loops, indent):
        r = self.r
        out = []
        pad = "    " * indent
        for _ in range(r.randint(1, 4)):
            k = r.random()
            self.full()
            writable = [n for n in names if not n[0].startswith("i")]
            if k < 0.42 or depth <= 0:
                p, t = self.place(writable, 1)
                out.append(f"{pad}{p} = {self.expr(t, 3, names)};")
                if not re.search(r"f\d\(", p):
                    self.k += 1
                    out.append(f"{pad}TRACE({self.k}, {p})")
            elif k < 0.52:
                p, t = self.place(writable, 0)
                if t.startswith("u"):
                    op = r.choice(["+", "-", "&", "|", "^"])
                    if t == "uint8_t" or op in "&|^":
                        out.append(f"{pad}{p} {op}= {self.expr(t, 2, names)};")
                    else:
                        out.append(f"{pad}{p} {op}= {self.expr(t, 2, names)};")
                else:
                    out.append(f"{pad}{p} ^= {self.expr(t, 2, names)};")
                self.k += 1
                out.append(f"{pad}TRACE({self.k}, {p})")
            elif k < 0.58:
                p, t = self.place(writable, 0)
                if t.startswith("u"):
                    out.append(f"{pad}{p}{r.choice(['++', '--'])};" if r.random() < 0.7 else f"{pad}{p} {r.choice(['<<=', '>>='])} {r.randrange(1, 6)};")
                if t.startswith("u"):
                    self.k += 1
                    out.append(f"{pad}TRACE({self.k}, {p})")
            elif k < 0.75:
                out.append(f"{pad}if ({self.cond(2, names)}) {{")
                out += self.block(depth - 1, names, loops, indent + 1)
                if r.random() < 0.5:
                    out.append(f"{pad}}} else {{")
                    out += self.block(depth - 1, names, loops, indent + 1)
                out.append(pad + "}")
            elif k < 0.88 and loops < 2:
                self.n += 1
                i = f"i{self.n}"
                t = r.choice(["uint8_t", "int16_t", "uint16_t"])
                n = r.randint(1, 9)
                if r.random() < 0.6:
                    head = f"for ({t} {i} = 0; {i} < {n}; {i}++) {{"
                else:
                    head = f"for (int16_t {i} = {n}; {i} >= 0; {i}--) {{"
                    t = "int16_t"
                out.append(pad + head)
                out += self.block(depth - 1, names + [(i, t)], loops + 1, indent + 1)
                if r.random() < 0.2:
                    self.full()
                    out.append(f"{pad}    if ({self.cond(1, names + [(i, t)])}) {r.choice(['break', 'continue'])};")
                out.append(pad + "}")
            elif k < 0.94:
                t = r.choice(["uint8_t", "uint16_t"])
                out.append(f"{pad}switch ({self.expr(t, 2, names)} & {r.choice([3, 7])}) {{")
                for c in r.sample(range(8), r.randint(1, 4)):
                    out.append(f"{pad}case {c}:")
                    out += self.block(depth - 1, names, loops, indent + 1)
                    if r.random() < 0.8:
                        out.append(pad + "    break;")
                if r.random() < 0.6:
                    out.append(pad + "default:")
                    out += self.block(depth - 1, names, loops, indent + 1)
                out.append(pad + "}")
            elif self.functions:
                f, ret, params = r.choice(self.functions)
                self.calls = self.called = True
                out.append(f"{pad}{f}({', '.join(self.expr(p, 2, names) for p in params)});")
        return out

    def text(self):
        r = self.r
        out = ["#include <stdint.h>", "#ifdef HOST", "#include <stdio.h>", '#define OUT(x) printf("%02x\\n", (unsigned)(uint8_t)(x))',
               "#else", "#define OUT(x) (*(volatile uint8_t *)0xDF00 = (uint8_t)(x))", "#endif", "#ifdef TRACING", "#define TRACE(k, x) { uint32_t t_ = (uint32_t)(x); OUT(k); OUT(k >> 8); OUT(t_); OUT(t_ >> 8); OUT(t_ >> 16); OUT(t_ >> 24); }",
               "#define PUT8(x) TRACE(10000 + __LINE__, x)", "#define PUT16(x) TRACE(10000 + __LINE__, x)", "#define PUT32(x) TRACE(10000 + __LINE__, x)",
               "#else", "#define TRACE(k, x)", "#define PUT8(x) OUT(x);", "#define PUT16(x) OUT(x); OUT(x >> 8);",
               "#define PUT32(x) OUT(x); OUT(x >> 8); OUT(x >> 16); OUT(x >> 24);", "#endif", ""]
        for i in range(r.randint(1, 4)):
            t = self.type()
            self.globals.append((f"g{i}", t))
            out.append(f"static {t} g{i};")
        for i in range(r.randint(1, 3)):
            t = self.type()
            n = r.choice([4, 8, 10, 16, 100, 256, 300] if BITS[t] < 32 else [4, 8, 10])
            self.arrays.append((f"a{i}", t, n))
            out.append(f"static {t} a{i}[{n}];")
        t = r.choice(["uint8_t", "uint16_t"])
        out.append(f"static const {t} table[8] = {{{', '.join(str(r.getrandbits(BITS[t])) for _ in range(8))}}};")
        for i in range(r.randint(1, 5)):
            ret = self.type()
            params = [(f"p{j}", self.type()) for j in range(r.randint(0, 4))]
            names = params + self.globals
            out.append("")
            out.append(f"static {ret} f{i}({', '.join(f'{t} {n}' for n, t in params) or 'void'})")
            out.append("{")
            for j in range(r.randint(0, 3)):
                t = self.type()
                self.full()
                out.append(f"    {t} v{j} = {self.expr(t, 2, names)};")
                names = names + [(f"v{j}", t)]
            for n, t in names:
                self.k += 1
                out.append(f"    TRACE({self.k}, {n})")
            out += self.block(2, names, 0, 1)
            self.full()
            out.append(f"    return {self.expr(ret, 3, names)};")
            out.append("}")
            self.functions.append((f"f{i}", ret, [t for _, t in params]))
        out += ["", "int main(void)", "{"]
        for f, ret, params in self.functions:
            for _ in range(3):
                out.append(f"    {{ {ret} x = {f}({', '.join(self.constant(p) for p in params)});")
                out.append(f"      PUT{BITS[ret]}(x)")
                out.append("    }")
        for g, t in self.globals:
            out.append(f"    PUT{BITS[t]}({g})")
        for a, t, n in self.arrays:
            out.append(f"    for (uint16_t i = 0; i < {n}; i++) {{ {t} x = {a}[i]; PUT{BITS[t]}(x) }}")
        out.append("    PUT8(table[g0 & 7])")
        out += ["#ifndef HOST", "    *(volatile uint8_t *)0xDF01 = 0;", "    for (;;);", "#endif", "    return 0;", "}", ""]
        return "\n".join(out)


def check(name, text, defines=()):
    """"ok" with size and cycles, or what is wrong"""
    base = f"{OUT}/{name}"
    open(base + ".c", "w").write(text)
    x = subprocess.run(["clang", "-Wno-everything", "-O1", "-fwrapv", "-DHOST", "-Werror=return-type", "-Werror=uninitialized", *(f"-D{d}" for d in defines), "-o", base, base + ".c"], capture_output=True, text=True)
    if x.returncode:
        return "host"
    try:
        want = subprocess.run([base], capture_output=True, text=True, timeout=10).stdout
    except subprocess.TimeoutExpired:
        return "host"
    build.reset()
    t = build.Target(["main"], range(2, 144), range(0x200, 0x4000), [(0x4000, 0xBFFF)], volatile=[(0xD000, 0xDFFF)])
    linker = build.compile_c([base + ".c"], t, defines)
    image = bytearray(65536)
    for a, b in linker.memory.items():
        image[a] = b
    open(base + ".bin", "wb").write(image)
    open(base + ".asm", "w").write(linker.listing)
    got = subprocess.run([f"{OUT}/run", base + ".bin", f"{linker.where['main']:x}", "400000000"], capture_output=True, text=True)
    if got.stdout != want:
        a, b = want.split("\n"), got.stdout.split("\n")
        check.first = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b))), a, b
        return "NOT FINISHED" if "NOT" in got.stdout and len(b) < len(a) else "DIFFERENT"
    return "ok", sum(linker.code_bytes.values()), int(got.stderr.split()[0])


def attempt(name, text, defines=()):
    try:
        return check(name, text, defines)
    except Exception as e:
        return f"{type(e).__name__}: {str(e)[:150]}"


def kind(x):
    return x if x in ("DIFFERENT", "host") else x[0] if isinstance(x, tuple) else " ".join(x.split()[:4])


def smaller(name, text, want, seconds=50):
    """takes lines and parts of expressions out as long as the mistake stays"""
    lines = text.split("\n")
    end = time.time() + seconds

    def good(l):
        t = "\n".join(l)
        return time.time() < end and kind(attempt(name, t)) == want
    n = len(lines) // 2
    while n:
        i = 0
        while i < len(lines):
            block = lines[i:i + n]
            rest = lines[:i] + lines[i + n:]
            if "main" not in "".join(block) and sum(x.count("{") - x.count("}") for x in block) == 0 and good(rest):
                lines = rest
            else:
                i += n
        n //= 2
    again = True
    while again:                                        # a bracket with something in it becomes a number
        again = False
        for i, x in enumerate(lines):
            if x.startswith("#") or "OUT" in x or "main" in x:
                continue
            j = 0
            while j < len(x):
                if x[j] == "(":
                    d, k = 0, j
                    while k < len(x):
                        d += (x[k] == "(") - (x[k] == ")")
                        if not d:
                            break
                        k += 1
                    inner = x[j + 1:k]
                    if len(inner) > 3 and not inner.endswith("_t"):
                        for new in ("1", "0"):
                            y = x[:j] + new + x[k + 1:]
                            if good(lines[:i] + [y] + lines[i + 1:]):
                                lines[i] = x = y
                                again = True
                                break
                j += 1
    return "\n".join(lines)


if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    if sys.argv[1] == "trace":
        for seed in sys.argv[2:]:
            name = f"trace{seed}"
            text = Program(int(seed)).text()
            x = attempt(name, text, ["TRACING"])
            print(seed, x)
            if isinstance(x, str) and x[0] in "DN":
                i, a, b = check.first
                j, lines = i - i % 6, text.split("\n")
                for n in range(max(0, j - 12), min(j + 6, len(a) - 6), 6):
                    k = int(a[n + 1] + a[n], 16)
                    at = [k - 10000] if k > 10000 else [m for m, l in enumerate(lines) if f"TRACE({k}," in l]
                    print("".join(reversed(a[n + 2:n + 6])), "".join(reversed(b[n + 2:n + 6])), lines[at[0] - 1].strip() if at else "?", "|", lines[at[0] - 2].strip() if k > 10000 else lines[at[0]].strip() if at else "")
        sys.exit()
    if sys.argv[1] == "small":
        name = f"small{sys.argv[2]}"
        text = Program(int(sys.argv[2])).text()
        t = smaller(name, text, kind(attempt(name, text)))
        print(t[t.index("#endif") + 7:].replace("\n\n", "\n"), attempt(name, t))
        sys.exit()
    good = size = cycles = 0
    for seed in range(int(sys.argv[1]), int(sys.argv[2])):
        name = f"fuzz{seed}"
        x = attempt(name, Program(seed).text())
        if x[0] == "ok":
            good, size, cycles = good + 1, size + x[1], cycles + x[2]
            for e in ("", ".c", ".bin", ".asm"):
                os.remove(f"{OUT}/{name}{e}")
        elif x != "host":
            print(seed, x, flush=True)
    print("ok", good, "bytes", size, "cycles", cycles)
