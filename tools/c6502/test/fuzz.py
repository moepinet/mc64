"""fuzz.py - random C programs: clang for this computer against the 6502 code
usage: fuzz.py first last          the seeds first to last, both included
       fuzz.py trace seed ...      where the first difference is
       fuzz.py small seed          a small program with the same mistake

It ends with 1 if a program differs or cannot be compiled, and counts the programs that say
nothing about the compiler: clang refuses them, or they run too long."""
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
POINTERS = ["uint8_t *", "uint16_t *", "rec *"]        # parameters that point to something of the caller
FIELDS = [("a", "uint8_t"), ("b", "uint16_t"), ("d", "int16_t")]
RECORD = "typedef struct { uint8_t a; uint16_t b; uint8_t c[4]; int16_t d; } rec;"


def runner():
    """the program that runs the 6502 code: built when it is missing or older than its source"""
    out, core = f"{OUT}/run", os.path.join(HERE, "../../../core")
    sources = [f"{HERE}/run.c", f"{core}/cpu6510.c"]
    os.makedirs(OUT, exist_ok=True)
    if not os.path.exists(out) or any(os.path.getmtime(s) > os.path.getmtime(out) for s in sources + [f"{core}/cpu6510.h"]):
        subprocess.run(["clang", "-O2", "-o", out, *sources], check=True)
    return out


def image(linker, base):
    """writes the 64 KB and the listing"""
    m = bytearray(65536)
    for a, b in linker.memory.items():
        m[a] = b
    open(base + ".bin", "wb").write(m)
    open(base + ".asm", "w").write(linker.listing)
    return base + ".bin"


class Program:
    def __init__(self, seed):
        self.r = random.Random(seed)
        self.functions, self.globals, self.arrays, self.n, self.k = [], [], [], 0, 0
        self.tables = []                # (name, functions with the same parameters, result, parameters)
        self.records = []               # structures that can be copied here
        self.pointers = {}              # type -> addresses that can be passed here
        self.inner = []                 # functions that main() does not call, and those of them without a call so far
        self.waiting = []
        self.alone = []                 # a pair of functions for one pattern, see text(); nobody else calls them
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
        if k < 0.46 and self.free() and self.calls and not self.called:
            self.called = True
            f, ret, params = self.callee(names)
            return f"({t}){f}({', '.join(self.argument(p, depth - 2, names) for p in params)})"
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
        """Everything that a called function can change begins with "g": global variables, and
        local ones whose address is passed. It stays out of an expression with a call."""
        return [n for n in names if n[0][0] != "g"] if self.calls else names

    def argument(self, p, depth, names):
        if not p.endswith("*"):
            return self.expr(p, depth, names) if names is not None else self.constant(p)
        known = self.pointers[p[:-2]]
        return known[0] if self.r.random() < 0.5 else self.r.choice(known)      # often the same one: the first

    def callee(self, names, result=None):
        """a function, one out of a table, or one of two"""
        r = self.r
        tables = [t for t in self.tables if result in (None, t[2])]
        if tables and r.random() < 0.4:
            t, members, ret, params = r.choice(tables)
            if r.random() < 0.25:
                x, y = r.sample(members, 2)
                return f"({self.cond(0, names)} ? {x} : {y})", ret, params
            return f"{t}[{self.index(len(members), 1, names)}]", ret, params
        f = r.choice(self.free(result))
        if f[0] in self.waiting:
            self.waiting.remove(f[0])
        return f

    def free(self, result=None):
        """functions that can be called anywhere"""
        return [f for f in self.functions if result in (None, f[1]) and f[0] not in self.alone]

    def record(self, names):
        r = self.r
        return f"gt[{self.index(3, 1, names)}]" if r.random() < 0.25 else r.choice(self.records)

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
            if k < 0.05 and len(self.records) > 1:
                self.calls = False
                a, b = self.record(names), self.record(names)
                if r.random() < 0.5:
                    out.append(f"{pad}{a} = {b};")
                else:
                    out.append(f"{pad}{{ rec t_ = {a}; {a} = {b}; {b} = t_; }}")
            elif k < 0.42 or depth <= 0:
                p, t = self.place(writable, 1)
                out.append(f"{pad}{p} = {self.expr(t, 3, names)};")
                if not re.search(r"f\d\(", p):
                    self.k += 1
                    out.append(f"{pad}TRACE({self.k}, {p})")
            elif k < 0.52:
                p, t = self.place(writable, 0)
                if p[0] == "g" and (p, t) not in self.globals:      # a call could change it: C leaves open what is read first
                    self.calls = False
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
            elif self.free():
                self.calls = self.called = True
                f, ret, params = self.callee(names)
                out.append(f"{pad}{f}({', '.join(self.argument(p, 2, names) for p in params)});")
        return out

    def text(self):
        r = self.r
        out = ["#include <stdint.h>", "#ifdef HOST", "#include <stdio.h>", '#define OUT(x) printf("%02x\\n", (unsigned)(uint8_t)(x))',
               "#else", "#define OUT(x) (*(volatile uint8_t *)0xDF00 = (uint8_t)(x))", "#endif", "#ifdef TRACING", "#define TRACE(k, x) { uint32_t t_ = (uint32_t)(x); OUT(k); OUT(k >> 8); OUT(t_); OUT(t_ >> 8); OUT(t_ >> 16); OUT(t_ >> 24); }",
               "#define PUT8(x) TRACE(10000 + __LINE__, x)", "#define PUT16(x) TRACE(10000 + __LINE__, x)", "#define PUT32(x) TRACE(10000 + __LINE__, x)",
               "#else", "#define TRACE(k, x)", "#define PUT8(x) OUT(x);", "#define PUT16(x) OUT(x); OUT(x >> 8);",
               "#define PUT32(x) OUT(x); OUT(x >> 8); OUT(x >> 16); OUT(x >> 24);", "#endif", ""]
        out += [RECORD, "static rec gr, gt[3];", "static uint8_t ab[8];", "static uint16_t aw[8];"]
        for i in range(r.randint(1, 4)):
            t = self.type()
            self.globals.append((f"g{i}", t))
            out.append(f"static {t} g{i};")
        fields = lambda s: [(f"{s}.{f}", t) for f, t in FIELDS]
        shared = self.globals + fields("gr")
        self.arrays += [("ab", "uint8_t", 8), ("aw", "uint16_t", 8), ("gr.c", "uint8_t", 4)]
        for i in range(r.randint(1, 3)):
            t = self.type()
            n = r.choice([4, 8, 10, 16, 100, 256, 300] if BITS[t] < 32 else [4, 8, 10])
            self.arrays.append((f"a{i}", t, n))
            out.append(f"static {t} a{i}[{n}];")
        t = r.choice(["uint8_t", "uint16_t"])
        out.append(f"static const {t} table[8] = {{{', '.join(str(r.getrandbits(BITS[t])) for _ in range(8))}}};")
        records = ["gr", "gt[0]", "gt[1]", "gt[2]"]
        pointers = {"uint8_t": ["&ab[1]", "&ab[6]", "&gr.a", "gr.c", "&gt[2].c[3]"], "uint16_t": ["&aw[0]", "&aw[5]", "&gr.b", "&gt[1].b"],
                    "rec": ["&gr", "&gt[0]", "&gt[2]"]}
        for t in ("uint8_t", "uint16_t"):
            pointers[t] += [f"&{g}" for g, u in self.globals if u == t]
        count = r.randint(2, 6)
        # In half of the programs two more functions: the first is called only by the second, twice
        # with the address of the same local variable, and the second is called once. So the second
        # is put in place of its call, and the first is not.
        pair = r.random() < 0.5
        for i in range(count + 2 * pair):
            first, second = pair and i == count, pair and i == count + 1
            if self.free() and not first and not second and r.random() < 0.35:     # the same parameters as another one: they can be in one table
                _, ret, params = r.choice(self.free())
            else:
                ret = self.type()
                params = [self.type() for j in range(r.randint(0, 4))]
                for _ in range(r.choice([0, 0, 1, 1, 2])):
                    params.insert(r.randint(0, len(params)), r.choice(POINTERS))
                if first and not any(p in POINTERS[:2] for p in params):
                    params.append(r.choice(POINTERS[:2]))
            names, arrays = list(shared), len(self.arrays)
            self.records, self.pointers = list(records), {t: list(x) for t, x in pointers.items()}
            head = []
            for j, t in enumerate(params):
                if t == "rec *":
                    head.append(f"rec *gq{j}")
                    names += [(f"gq{j}->{f}", u) for f, u in FIELDS]
                    self.arrays.append((f"gq{j}->c", "uint8_t", 4))
                    self.records.append(f"(*gq{j})")
                    self.pointers["rec"].insert(0, f"gq{j}")
                elif t.endswith("*"):
                    head.append(f"{t}gp{j}")
                    names.append((f"gp{j}[0]", t[:-2]))
                    self.pointers[t[:-2]].append(f"gp{j}")
                else:
                    head.append(f"{t} p{j}")
                    names.insert(0, (f"p{j}", t))
            out.append("")
            out.append(f"static {ret} f{i}({', '.join(head) or 'void'})")
            out.append("{")
            for j in range(r.randint(0, 3)):
                t = self.type()
                self.full()
                out.append(f"    {t} v{j} = {self.expr(t, 2, names)};")
                names = names + [(f"v{j}", t)]
            passed = [r.choice(["uint8_t", "uint16_t"]) for _ in range(r.choice([0, 0, 1, 1, 2]))]
            passed += [p[:-2] for p in self.functions[-1][2] if p in POINTERS[:2]] if second else []
            for j, t in enumerate(passed):              # local variables whose address is passed on
                self.full()
                out.append(f"    {t} gl{j} = {self.expr(t, 2, names)};")
                names = names + [(f"gl{j}", t)]
                self.pointers[t].insert(0, f"&gl{j}")
            if r.random() < 0.35:
                t = r.choice(["uint8_t", "uint16_t"])
                out.append(f"    {t} gb[4] = {{{', '.join(self.constant(t) for _ in range(r.randint(1, 4)))}}};")
                self.arrays.append(("gb", t, 4))
                self.pointers[t] += ["gb", "&gb[2]"]
            if r.random() < 0.35:
                out.append(f"    rec gs = {r.choice(self.records)};")
                names = names + fields("gs")
                self.arrays.append(("gs.c", "uint8_t", 4))
                self.records.append("gs")
                self.pointers["rec"].insert(0, "&gs")
                self.pointers["uint8_t"] += ["&gs.a", "&gs.c[1]"]
                self.pointers["uint16_t"].append("&gs.b")
            if r.random() < 0.3:
                t = r.choice(["uint8_t", "uint16_t"])
                out.append(f"    {t} *gw = {self.argument(t + ' *', 0, names)};")
                names = names + [("gw[0]", t)]
            for n, t in names:
                self.k += 1
                out.append(f"    TRACE({self.k}, {n})")
            twice = [f for f in self.functions if f[0] in self.waiting and any(p.endswith("*") for p in f[2])]
            if second or twice and r.random() < 0.7:    # all its calls are here, with the same addresses
                f, _, ps = self.functions[-1] if second else r.choice(twice)
                if not second:
                    self.waiting.remove(f)
                self.calls = self.called = True
                same = {p: self.pointers[p[:-2]][0] for p in ps if p.endswith("*")}
                for _ in range(2):
                    out.append(f"    {f}({', '.join(same[p] if p in same else self.expr(p, 1, names) for p in ps)});")
            out += self.block(2, names, 0, 1)
            self.full()
            if r.random() < 0.2 and self.free(ret):     # a call as the last thing
                self.calls = self.called = True
                f, _, ps = self.callee(names, ret)
                out.append(f"    return {f}({', '.join(self.argument(p, 2, names) for p in ps)});")
            else:
                out.append(f"    return {self.expr(ret, 3, names)};")
            out.append("}")
            self.functions.append((f"f{i}", ret, params))
            del self.arrays[arrays:]
            if first or second:
                self.alone.append(f"f{i}")
            elif i < count - 1 and r.random() < 0.4:
                self.inner.append(f"f{i}")
                self.waiting.append(f"f{i}")
            same = [f for f, a, b in self.free() if (a, b) == (ret, params)]
            if len(same) > 1 and not first and not second:
                name = f"t{len(self.tables)}"
                out.append(f"static {ret} (*const {name}[{len(same)}])({', '.join(params) or 'void'}) = {{{', '.join(same)}}};")
                self.tables.append((name, same, ret, params))
        out += ["", "int main(void)", "{", "    uint8_t m8 = 5;", "    uint16_t m16 = 600;"]
        self.pointers = {t: list(x) for t, x in pointers.items()}
        self.pointers["uint8_t"].insert(0, "&m8")
        self.pointers["uint16_t"].insert(0, "&m16")
        for f, ret, params in self.functions:
            for _ in range(0 if f in self.inner + self.alone[:1] else 1 if f in self.alone else r.choice([1, 1, 2, 3])):
                out.append(f"    {{ {ret} x = {f}({', '.join(self.argument(p, 0, None) for p in params)});")
                out.append(f"      PUT{BITS[ret]}(x)")
                out.append("    }")
        for name, same, ret, params in self.tables:
            out.append(f"    {{ {ret} x = {name}[{r.randrange(len(same))}]({', '.join(self.argument(p, 0, None) for p in params)});")
            out.append(f"      PUT{BITS[ret]}(x)")
            out.append("    }")
        for g, t in self.globals + [("m8", "uint8_t"), ("m16", "uint16_t")]:
            out.append(f"    PUT{BITS[t]}({g})")
        for s in records:
            out.append(f"    {{ rec x = {s}; PUT8(x.a) PUT16(x.b) PUT16(x.d) PUT8(x.c[0]) PUT8(x.c[1]) PUT8(x.c[2]) PUT8(x.c[3]) }}")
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
        check.refused = x.stderr
        return "refused"
    try:
        want = subprocess.run([base], capture_output=True, text=True, timeout=10).stdout
    except subprocess.TimeoutExpired:
        return "too long"
    build.reset()
    t = build.Target(["main"], range(2, 144), range(0x200, 0x4000), [(0x4000, 0xBFFF)], volatile=[(0xD000, 0xDFFF)])
    linker = build.compile_c([base + ".c", f"{HERE}/../lib.c"], t, defines)
    got = subprocess.run([runner(), image(linker, base), f"{linker.where['main']:x}", "400000000"], capture_output=True, text=True)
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
    return x if x in ("DIFFERENT", "refused", "too long") else x[0] if isinstance(x, tuple) else " ".join(x.split()[:4])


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
            if "main" not in "".join(block) and "0xDF01" not in "".join(block) and sum(x.count("{") - x.count("}") for x in block) == 0 and good(rest):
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
    other = {"refused": [], "too long": []}
    bad = []
    for seed in range(int(sys.argv[1]), int(sys.argv[2]) + 1):
        name = f"fuzz{seed}"
        x = attempt(name, Program(seed).text())
        if x[0] == "ok":
            good, size, cycles = good + 1, size + x[1], cycles + x[2]
            for e in ("", ".c", ".bin", ".asm"):
                os.remove(f"{OUT}/{name}{e}")
        elif x in other:
            other[x].append(seed)
        else:
            bad.append(seed)
            print(seed, x, flush=True)
    print("ok", good, "bytes", size, "cycles", cycles)
    print("different", len(bad), *bad)
    for k, seeds in other.items():                      # they say nothing about the compiler
        print(f"not compared, {k}:", len(seeds), *seeds)
    sys.exit(1 if bad else 0)
