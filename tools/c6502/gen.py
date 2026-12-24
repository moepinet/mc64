"""gen.py - 6502 instructions for the trees

An instruction is (mnemonic, mode, base, offset), a label ("label", name).
Modes: imp acc imm lo hi mem x y iny ind lab abs; base: a number or the name of a variable.
("start", name) says that an array gets its first value here."""
import re

import ir
from ir import (FUNCS, S16, U8, U16, VARS, Error, Var, binary, cast, compare, limits, need, num, pure, range_of,
                subtrees, type_of)

INV = {"beq": "bne", "bne": "beq", "bcc": "bcs", "bcs": "bcc", "bmi": "bpl", "bpl": "bmi", "bvc": "bvs", "bvs": "bvc"}
HELPERS = {"mul": ("R", "S"), "div": ("R", "S")}


def strip(e):
    while e[0] == "cast" and ir.within(range_of(e[2]), limits(e[1])):
        e = e[2]
    return e


def simple(e):
    """one byte that an instruction can use directly"""
    return e[0] in ("num", "vb", "symb") or e[0] == "var" or \
        e[0] == "mem" and e[2][0] == 1 and strip(e[1])[0] in ("num", "sym")


def split(a):
    """an address: constant, symbol, 16-bit parts, 8-bit parts"""
    c, sym, ptr, index = 0, None, [], []

    def walk(x, sign=1):
        nonlocal c, sym
        x = strip(x)
        if x[0] == "bin" and x[1] == "+" and sign > 0:
            walk(x[2])
            walk(x[3])
        elif x[0] == "bin" and x[1] == "-" and x[3][0] == "num" and sign > 0:
            walk(x[2])
            c -= x[3][1]
        elif x[0] == "num":
            c += x[1]
        elif x[0] == "sym" and sym is None:
            sym = x[1]
            c += x[2]
        else:
            lo, hi = range_of(x)
            (index if lo >= 0 and hi <= 255 else ptr).append(x)
    walk(a)
    i = None
    for x in index:
        i = x if i is None else ("bin", "+", i, x, U16)
    if ptr and i is not None and c < 0 and range_of(i)[0] + c >= 0:
        i, c = ("bin", "-", i, num(-c), U16), 0
    return c, sym, ptr, i


def zero_page(p):
    """can it be the pointer of (p),y?"""
    return p[0] == "var" and VARS[p[1]].size() == 2 and not VARS[p[1]].area or \
        p[0] == "mem" and p[3] == 1 and p[2][0] == 2 and strip(p[1])[0] == "num" and strip(p[1])[1] < 255


def assign_registers(params):
    free, out = ["a", "x", "y"], []
    for v in reversed(params):
        n = VARS[v].size()
        if n == 2 and free == ["a", "x", "y"]:
            out.append("ax")
            free = ["y"]
        elif n == 1 and free:
            out.append(free.pop(0))
        else:
            out.append(None)
    return out[::-1]


class Gen:
    def __init__(self, f, target):
        self.f, self.name, self.target = f, f.name, target
        self.code, self.labels, self.temps, self.loops = [], 0, {}, []
        self.context = "_i" if f.interrupt else ""
        self.o("label", self.name)
        self.saves = target.recursive and self.name in target.recursive
        regs = assign_registers(f.params) if not self.saves else [None] * len(f.params)
        for p, r in zip(f.params, regs):
            if r == "ax":
                self.i("sta", "mem", p)
                self.i("stx", "mem", p, 1)
            elif r:
                self.i("st" + r, "mem", p)
        self.statement(f.body)
        if not ir.ends(f.body):
            self.i("rts")

    # ---------- helpers ----------

    def o(self, *x):
        self.code.append(x)

    def i(self, mn, mode="imp", base=None, off=0):
        self.code.append((mn, mode, base, off))

    def lab(self):
        self.labels += 1
        return f"{self.name}.L{self.labels}"

    def L(self, name):
        self.o("label", name)

    def b(self, mn, name):
        self.i(mn, "lab", name)

    def helper(self, name):
        self.i("jsr", "lab", name + self.context)
        self.target.helpers.add((name, self.context))

    def cell(self, name):
        """a cell of the runtime routines, one set for each context"""
        n = name + self.context
        if n not in VARS:
            VARS[n] = Var(n, (4, 0), "cell", self.name)
            VARS[n].interrupt = bool(self.context)
        return ("var", n)

    def tmp(self, n=1):
        for k in range(99):
            name = f"{self.name}.t{k}" + ("" if n == 1 else f"w{n}")
            if name not in self.temps:
                self.temps[name] = 1
                if name not in VARS:
                    v = VARS[name] = Var(name, {1: U8, 2: U16}.get(n, (4, 0)), "local", self.name)
                    v.range = limits(v.T)
                    v.interrupt = self.f.interrupt
                return ("var", name)

    def free(self, *vs):
        for v in vs:
            if v:
                self.temps.pop(v[1], None)

    def operand(self, e):
        """a simple e as (mode, base, offset)"""
        k = e[0]
        if k == "num":
            return "imm", e[1] & 255, 0
        if k == "var":
            return "mem", e[1], 0
        if k == "vb":
            return "mem", e[1], e[2]
        if k == "symb":
            return "hi" if e[3] else "lo", e[1], e[2]
        a = strip(e[1])
        if a[0] == "num":
            return "mem", a[1] & 0xFFFF, 0
        return "mem", a[1], a[2]

    def op(self, mn, e):
        self.i(mn, *self.operand(e))

    # ---------- memory ----------

    def easy_index(self, i):
        return i is None or simple(i) or i[0] == "bin" and i[1] in "+-" and i[3][0] == "num" and i[3][1] <= 2 and simple(i[2])

    def easy_address(self, a):
        c, sym, ptr, i = split(a)
        if len(ptr) > 1 or ptr and (sym or not zero_page(ptr[0])):
            return False
        if i is not None and range_of(i)[1] > 255:
            return False
        if ptr:
            if not 0 <= c <= 255 - (range_of(i)[1] if i is not None else 0):
                return False
            if c:
                i = num(c) if i is None else ("bin", "+", i, num(c), U16)
        return self.easy_index(strip(i) if i is not None else None)

    def easy(self, e):
        """can be an operand while A and the carry are in use"""
        return simple(e) or e[0] == "mem" and e[2][0] == 1 and self.easy_address(e[1])

    def index(self, r, e, keep):
        e = strip(e)
        if simple(e):
            self.op("ld" + r, e)
        elif self.easy_index(e):
            self.op("ld" + r, e[2])
            for _ in range(e[3][1]):
                self.i(("in" if e[1] == "+" else "de") + r)
        else:
            if keep:
                raise Error("index needs A")
            self.a(e)
            self.i("ta" + r)

    def prep(self, a, keep=False):
        """loads X or Y for address a; returns the operand"""
        c, sym, ptr, i = split(a)
        wide = i is not None and range_of(i)[1] > 255
        if not ptr and not wide:
            if i is None:
                return "mem", sym if sym else c & 0xFFFF, c if sym else 0
            self.index("x", i, keep)
            return "x", sym if sym else c & 0xFFFF, c if sym else 0
        if len(ptr) == 1 and not sym and not wide and zero_page(ptr[0]) and 0 <= c <= 255 - (range_of(i)[1] if i is not None else 0):
            if c:
                i = num(c) if i is None else ("bin", "+", i, num(c), U16)
            self.index("y", i if i is not None else num(0), keep)
            return self.through(ptr[0])
        if keep:
            raise Error("address needs A")
        t = self.tmp(2)
        VARS[t[1]].pointer = True
        rest = a
        if i is not None and not wide and ptr and simple(i):  # the index stays in Y
            rest = None
            for x in ptr + ([("sym", sym, c)] if sym else [num(c)] if c else []):
                rest = x if rest is None else binary("+", rest, x, U16)
        self.to(rest, 2, t)
        self.free(t)
        if rest is a:
            i = num(0)
        self.index("y", i, False)
        return "iny", t[1], 0

    def through(self, p):
        if p[0] == "var":
            VARS[p[1]].pointer = True
            return "iny", p[1], 0
        return "iny", strip(p[1])[1], 0

    def fixed(self, lv):
        """a place that can be used several times: (place, temporary variable to free)"""
        if lv[0] == "var" or self.easy_address(lv[1]) and pure(lv[1]) and (lv[3] == 1 or True):
            if lv[0] == "var" or lv[2][0] == 1 or self.easy_address(binary("+", lv[1], num((lv[2][0] - 1) * lv[3]), U16)):
                return lv, None
        c, sym, ptr, i = split(lv[1])
        if not ptr and i is not None and range_of(i)[1] <= 255:
            t = self.tmp()
            self.a(i)
            self.op("sta", t)
            v = VARS[t[1]]
            v.range = (0, 255)
            base = ("sym", sym, c) if sym else num(c)
            return ("mem", ("bin", "+", base, t, U16), lv[2], lv[3]), t
        t = self.tmp(2)
        VARS[t[1]].pointer = True
        self.to(lv[1], 2, t)
        if lv[3] > 1 and (lv[2][0] - 1) * lv[3] > 255:
            raise Error("array is too large for a split one")
        return ("mem", t, lv[2], lv[3]), t

    # ---------- single bytes ----------

    def byte(self, e, i):
        """byte i of e as a tree of one byte, or None"""
        e = strip(e)
        k = e[0]
        if k == "num":
            return num(e[1] >> 8 * i & 255)
        lo, hi = range_of(e)
        if i and lo >= 0 and hi < 1 << 8 * i:
            return num(0)
        if k == "sym":
            return ("symb", e[1], e[2], i) if i < 2 else num(0)
        if k == "var":
            return ("vb", e[1], i) if i < min(VARS[e[1]].size(), 4) else None
        if k == "mem":
            if i >= e[2][0]:
                return None
            x = ("mem", binary("+", e[1], num(i * e[3]), U16), U8, 1)
            return x if e[2][0] == 1 or pure(e) and self.easy_address(x[1]) else None
        if i == 0 and need((lo, hi)) == 1:
            return e
        if k == "cast":
            return self.byte(e[2], i) if i < e[1][0] else None
        if k == "inv":
            x = self.byte(e[1], i)
            return None if x is None else num(~x[1] & 255) if x[0] == "num" else ("inv", x, U8)
        if k == "bin":
            _, op, a, b, T = e
            if i >= T[0]:
                return None
            if op in "|&^":
                x, y = self.byte(a, i), self.byte(b, i)
                if op == "&" and (x == num(0) and pure(b) or y == num(0) and pure(a)):
                    return num(0)
                if x is None or y is None:
                    return None
                if op == "&" and num(255) in (x, y):
                    return y if x == num(255) else x
                return binary(op, x, y, U8)
            if op == "<<" and b[0] == "num" and b[1] % 8 == 0:
                return num(0) if i < b[1] // 8 else self.byte(a, i - b[1] // 8)
            if op == ">>" and b[0] == "num" and b[1] % 8 == 0:
                return self.byte(a, i + b[1] // 8)
        return None

    def bytes(self, e, n):
        out = [self.byte(e, i) for i in range(n)]
        if None in out or n > 1 and not pure(e) and out[1:] != [num(0)] * (n - 1):
            return None
        return out

    def a(self, e):
        """the low byte of e into A"""
        e = strip(e)
        k = e[0]
        if simple(e):
            return self.op("lda", e)
        if k == "mem":
            p = strip(e[1])
            if p[0] == "incdec" and p[3] and p[1][0] == "var" and zero_page(p[1]) and e[2][0] == 1:        # *p++
                self.i("ldy", "imm", 0)
                self.i("lda", *self.through(p[1]))
                return self.step(p[1], p[2], True)
            return self.i("lda", *self.prep(e[1]))
        if k == "cast":
            return self.a(e[2])
        if k == "asg":
            self.assign(e, True)
            return
        if k == "opasg":
            lv, t = self.fixed(e[2])
            self.effect(("opasg", e[1], lv, e[3], e[4]))
            self.a(lv)
            return self.free(t)
        if k == "incdec":
            lv, t = self.fixed(e[1])
            if type_of(lv)[0] > 1 or abs(e[2]) > 1 or lv[0] == "mem" and split(lv[1])[2]:
                if e[3]:
                    s = self.tmp()
                    self.a(lv)
                    self.op("sta", s)
                    self.effect(("incdec", lv, e[2], False))
                    self.op("lda", s)
                    self.free(s)
                else:
                    self.effect(e)
                    self.a(lv)
            else:
                mn = "inc" if e[2] > 0 else "dec"
                if e[3]:
                    self.a(lv)
                self.i(mn, *(self.operand(lv) if lv[0] == "var" else self.prep(lv[1], True)))
                if not e[3]:
                    self.a(lv)
            return self.free(t)
        if k == "seq":
            for x in e[1]:
                self.effect(x)
            return self.a(e[2])
        if k == "call":
            self.call(e)
            if (FUNCS[e[1]].ret or U8)[0] > 2:
                self.i("lda", "mem", self.cell("R")[1])
            return
        if k == "icall":
            self.indirect(e)
            if (e[3] or U8)[0] > 2:
                self.i("lda", "mem", self.cell("R")[1])
            return
        if k == "inl":
            self.inline(e)
            return self.op("lda", ("var", e[2]))
        if k == "inv":
            self.a(e[1])
            return self.i("eor", "imm", 255)
        if k == "cond":
            t, f, end = self.lab(), self.lab(), self.lab()
            self.cond(e[1], t, f, t)
            self.L(t)
            self.a(e[2])
            self.b("jmp", end)
            self.L(f)
            self.a(e[3])
            return self.L(end)
        if k in ("not", "land", "lor", "cmp"):
            return self.a(("cond", e, num(1), num(0), U8))
        if k == "bin":
            return self.a_bin(e)
        raise Error(f"no code for {e}")

    def a_bin(self, e):
        _, op, x, y, T = e
        x, y = strip(x), strip(y)
        if op == ">>" and y[0] == "num":
            n, wide = y[1], need(range_of(x))
            if n >= 8 and range_of(x)[0] >= 0:
                b = self.byte(x, n // 8)
                if b is not None and n % 8 == 0:
                    return self.a(b)
            if range_of(x)[0] >= 0 and range_of(x)[1] < 256:
                self.a(x)
                if n == 7:
                    self.i("asl", "acc")
                    self.i("lda", "imm", 0)
                    return self.i("rol", "acc")
                if n > 7:
                    return self.i("lda", "imm", 0)
                for _ in range(n):
                    self.i("lsr", "acc")
                return
            if range_of(x)[0] >= 0 and wide == 2 and n < 8:         # the high byte in memory, the low one in A
                t = self.tmp()
                bs = self.bytes(x, 2)
                if bs and self.easy(bs[1]) and self.easy(bs[0]):
                    self.a(bs[1])
                    self.op("sta", t)
                    self.a(bs[0])
                else:
                    self.ax(x)
                    self.i("stx", "mem", t[1])
                if n > 4:                                           # shorter in the other direction
                    self.i("asl", "acc")
                    self.i("rol", "mem", t[1])
                    for _ in range(7 - n):
                        self.i("asl", "acc")
                        self.i("rol", "mem", t[1])
                    self.op("lda", t)
                else:
                    for _ in range(n):
                        self.i("lsr", "mem", t[1])
                        self.i("ror", "acc")
                return self.free(t)
            t = self.tmp(max(wide, 2))
            self.to(e, max(wide, 2), t, True)
            self.op("lda", t)
            return self.free(t)
        if op == "<<" and y[0] == "num":
            self.a(x)
            if y[1] == 7:
                self.i("lsr", "acc")
                self.i("lda", "imm", 0)
                return self.i("ror", "acc")
            if y[1] > 7:
                return self.i("lda", "imm", 0)
            for _ in range(y[1]):
                self.i("asl", "acc")
            return
        if op in ("<<", ">>"):
            if op == ">>" and need(range_of(x)) > 1 or range_of(x)[0] < 0:
                n = max(need(range_of(x)), 2)
                t = self.tmp(n)
                self.to(e, n, t, True)
                self.op("lda", t)
                return self.free(t)
            t = None
            if not simple(y):
                t = self.tmp()
                self.a(y)
                self.op("sta", t)
                y = t
            l, end = self.lab(), self.lab()
            self.a(x)
            self.op("ldx", y)
            self.b("beq", end)
            self.L(l)
            self.i("asl" if op == "<<" else "lsr", "acc")
            self.i("dex")
            self.b("bne", l)
            self.L(end)
            return self.free(t)
        if op == "*":
            if y[0] == "num" and self.times(x, y[1], 1, None):
                return
            t = self.tmp()
            self.to(e, 1, t, True)
            self.op("lda", t)
            return self.free(t)
        if op in "/%":
            if y[0] == "num" and op == "%" and range_of(x)[0] >= 0 and range_of(x)[1] < min(256, 5 * y[1]):
                l, end = self.lab(), self.lab()
                self.a(x)
                self.L(l)
                self.i("cmp", "imm", y[1])
                self.b("bcc", end)
                self.i("sbc", "imm", y[1])
                self.b("bcs", l)
                return self.L(end)
            n = max(need(range_of(x)), need(range_of(y)))
            t = self.tmp(max(n, 2))
            self.to(e, max(n, 1), t, True)
            self.op("lda", t)
            return self.free(t)
        mn = {"+": "adc", "-": "sbc", "&": "and", "|": "ora", "^": "eor"}[op]
        x, y = self.low(x), self.low(y)
        if op == "&" and y == num(255):
            return self.a(x)
        if op == "-" and x == num(0) and not self.easy(y) or op == "-" and x == num(255):
            self.a(y)
            self.i("eor", "imm", 255)
            if x == num(0):
                self.i("clc")
                self.i("adc", "imm", 1)
            return
        if op != "-" and (not self.easy(y) and self.easy(x) or                      # a variable may be in A already
                          y[0] == "var" and VARS[y[1]].kind in ("local", "param") and x[0] == "mem" and self.easy(x)):
            x, y = y, x
        if op in "+-" and y[0] == "num" and y[1] & 255 == 0:
            return self.a(x)
        if self.easy(y) and (pure(x) or y[0] in ("num", "symb") or not self.touches(x, y)):
            self.a(x)
            o = self.operand(y) if simple(y) else self.prep(y[1], True)
            if op in "+-":
                self.i("clc" if op == "+" else "sec")
            return self.i(mn, *o)
        t = self.tmp()
        self.a(y)
        self.op("sta", t)
        self.a(x)
        if op in "+-":
            self.i("clc" if op == "+" else "sec")
        self.op(mn, t)
        self.free(t)

    def touches(self, x, y):
        """may evaluating x change y?"""
        if y[0] in ("var", "vb"):
            v = VARS[y[1]]
            if v.kind != "static" and not any(t[0] in ("asg", "incdec") and t[1] == ("var", y[1]) or t[0] == "opasg" and t[2] == ("var", y[1]) or t[0] == "inl"
                                              for t in subtrees(x)):
                return False
        return True

    def low(self, e):
        """a tree with the same low byte that needs less"""
        e = strip(e)
        if e[0] in ("var", "mem") or e[0] == "num":
            return e if e[0] == "num" or e[0] == "var" or e[2][0] == 1 else self.byte(e, 0) or e
        if e[0] == "cast":
            return self.low(e[2])
        b = self.byte(e, 0)
        return b if b is not None and pure(e) else e

    # ---------- several bytes ----------

    def reads(self, x, d, i):
        """does the byte tree x read byte i of the place d?"""
        if d[0] == "var":
            return any(t[0] == "vb" and t[1] == d[1] and t[2] == i or t[0] == "var" and t[1] == d[1] or
                       t[0] == "mem" and split(t[1])[2] == [d] for t in subtrees(x))
        if any(t[0] in ("mem", "inl", "call") for t in subtrees(x)):
            c, sym, ptr, j = split(d[1])
            for t in subtrees(x):
                if t[0] != "mem":
                    continue
                c2, sym2, ptr2, j2 = split(t[1])
                if not ptr and not ptr2 and (sym2 != sym or j is None and j2 is None and c2 != c + i * d[3]):
                    continue
                if (c2, sym2, ptr2, j2) == (c, sym, ptr, j) and i:
                    continue
                if (sym2, ptr2, j2) == (sym, ptr, j) and c2 != c + i * d[3]:
                    continue
                return True
        return False

    def part(self, d, i):
        return ("vb", d[1], i) if d[0] == "var" else ("mem", binary("+", d[1], num(i * d[3]), U16), U8, 1)

    def put(self, d, i):
        """A into byte i of the place"""
        p = self.part(d, i)
        self.i("sta", *(self.operand(p) if simple(p) else self.prep(p[1], True)))

    def to(self, e, n, d, exact=False):
        """n bytes of e into the place d (a variable or an easy address)"""
        e = strip(e)
        if d[0] == "var" and not exact:
            n = min(n, VARS[d[1]].size())
        k = e[0]
        if n == 1 and not exact:
            self.a(e)
            return self.put(d, 0)
        if k in ("var", "mem") and e == d:
            return
        r = range_of(e)
        w = need(r)
        bs = self.bytes(e, n) if not exact else None
        if bs:
            up = all(not self.reads(bs[j], d, i) for i in range(n) for j in range(i + 1, n))
            down = all(not self.reads(bs[j], d, i) for i in range(n) for j in range(i))
            if up or down:
                for i in range(n) if up else reversed(range(n)):
                    if self.part(d, i) == bs[i] or bs[i][0] == "vb" and d[0] == "var" and bs[i][1:] == (d[1], i):
                        continue
                    self.a(bs[i])
                    self.put(d, i)
                return
        if w < n and not exact:                                         # less is enough, then the sign
            m = max(w, 1)
            if m == 1:
                self.a(e)
                self.put(d, 0)
            else:
                self.to(e, m, d)
                if r[0] < 0:
                    self.op("lda", self.part(d, m - 1)) if simple(self.part(d, m - 1)) else self.i("lda", *self.prep(self.part(d, m - 1)[1], True))
            if r[0] < 0:
                l = self.lab()
                self.i("ora", "imm", 0x7F)
                self.b("bmi", l)
                self.i("lda", "imm", 0)
                self.L(l)
            else:
                self.i("lda", "imm", 0)
            for i in range(m, n):
                self.put(d, i)
            return
        if k == "cast":
            if n <= e[1][0]:
                return self.to(e[2], n, d)
            self.to(e[2], e[1][0], d)
            if e[1][1]:
                l = self.lab()
                p = self.part(d, e[1][0] - 1)
                self.i("lda", *(self.operand(p) if simple(p) else self.prep(p[1], True)))
                self.i("ora", "imm", 0x7F)
                self.b("bmi", l)
                self.i("lda", "imm", 0)
                self.L(l)
            else:
                self.i("lda", "imm", 0)
            for i in range(e[1][0], n):
                self.put(d, i)
            return
        if k in ("mem", "var"):
            if k == "mem" and (n <= e[2][0]):
                lv, t = self.fixed(e)
                if not self.bytes(lv, n):
                    raise Error(f"cannot read {e}")
                self.to(lv, n, d) if lv != e else self.through_temp(lv, n, d)
                return self.free(t)
            m = e[2][0] if k == "mem" else VARS[e[1]].size()            # with its sign
            return self.to(("cast", (m, 1), e), n, d) if m < n else self.through_temp(e, n, d)
        if k == "asg":
            self.assign(e)
            return self.to(e[1], n, d)
        if k == "opasg":
            lv, t = self.fixed(e[2])
            self.effect(("opasg", e[1], lv, e[3], e[4]))
            self.to(lv, n, d)
            return self.free(t)
        if k == "incdec":
            lv, t = self.fixed(e[1])
            if e[3]:
                if lv == d:
                    raise Error("x = x++")
                self.to(lv, n, d)
            self.effect(("incdec", lv, e[2], False))
            if not e[3]:
                self.to(lv, n, d)
            return self.free(t)
        if k == "seq":
            for x in e[1]:
                self.effect(x)
            return self.to(e[2], n, d)
        if k == "inl":
            self.inline(e)
            return self.to(("var", e[2]), n, d)
        if k in ("call", "icall"):
            self.call(e) if k == "call" else self.indirect(e)
            T = (FUNCS[e[1]].ret if k == "call" else e[3]) or U16
            if T[0] > 2:
                return self.to(self.cell("R"), n, d)
            t = None
            if not simple(self.part(d, 0)):                             # needs X itself
                t = self.tmp()
                self.i("stx", "mem", t[1])
            self.put(d, 0)
            self.i("txa") if not t else self.op("lda", t)
            self.put(d, 1)
            self.free(t)
            if n > 2:
                self.extend(d, 2, n, T[1])
            return
        if k == "cond":
            t, f, end = self.lab(), self.lab(), self.lab()
            self.cond(e[1], t, f, t)
            self.L(t)
            self.to(e[2], n, d)
            self.b("jmp", end)
            self.L(f)
            self.to(e[3], n, d)
            return self.L(end)
        if k == "inv":
            self.to(e[1], n, d)
            for i in range(n):
                p = self.part(d, i)
                self.i("lda", *(self.operand(p) if simple(p) else self.prep(p[1], True)))
                self.i("eor", "imm", 255)
                self.put(d, i)
            return
        if k == "bin":
            return self.to_bin(e, n, d, exact)
        raise Error(f"no code for {e}")

    def extend(self, d, m, n, signed):
        if signed:
            l = self.lab()
            p = self.part(d, m - 1)
            self.i("lda", *(self.operand(p) if simple(p) else self.prep(p[1], True)))
            self.i("ora", "imm", 0x7F)
            self.b("bmi", l)
            self.i("lda", "imm", 0)
            self.L(l)
        else:
            self.i("lda", "imm", 0)
        for i in range(m, n):
            self.put(d, i)

    def through_temp(self, e, n, d):
        t = self.tmp(n)
        self.to(e, n, t)
        self.to(t, n, d)
        self.free(t)

    def uses(self, e, d):
        """does e read (a part of) the place d, or change it?"""
        if d[0] == "var" and VARS[d[1]].kind == "cell" and self.busy(e):
            return True
        if d[0] == "var":
            return any(t[0] in ("var", "vb") and t[1] == d[1] or t[0] in ("call", "icall", "inl") and VARS[d[1]].kind == "static" for t in subtrees(e))
        return any(t[0] in ("mem", "call", "icall", "inl") for t in subtrees(e))

    def ready(self, e, n):
        """bytes of e that can be operands; computes it first if necessary: (bytes, temporary variable)"""
        bs = self.bytes(e, n)
        if bs and all(self.easy(b) for b in bs):
            return bs, None
        t = self.tmp(n)
        self.to(e, n, t)
        VARS[t[1]].range = limits(VARS[t[1]].T)
        return [("vb", t[1], i) for i in range(n)], t

    def fetch(self, b, mn="lda"):
        self.i(mn, *(self.operand(b) if simple(b) else self.prep(b[1], True)))

    def to_bin(self, e, n, d, exact=False):
        _, op, x, y, T = e
        x, y = strip(x), strip(y)
        if n > T[0]:
            self.to(e, T[0], d, True)
            return self.extend(d, T[0], n, T[1])
        if op in "+-":
            if y[0] != "num" and op == "+" and x[0] in ("num", "sym"):
                x, y = y, x
            p, t = self.ready(x, n) if not (self.bytes(x, n) is None and not self.uses(y, d) and d[0] == "var") else (None, None)
            if p is None:                                               # straight into d
                self.to(x, n, d)
                p = [self.part(d, i) for i in range(n)]
            elif t is None and not pure(y) and any(self.touches(y, b) for b in p):
                t = self.tmp(n)
                self.to(x, n, t)
                p = [("vb", t[1], i) for i in range(n)]
            q, u = self.ready(y, n)
            same = all(p[i] == self.part(d, i) for i in range(n))
            if op == "+" and same and q[1:] == [num(0)] * (n - 1) and not (d[0] == "mem" and split(d[1])[2]):
                if q[0] != num(0):
                    l = self.lab()
                    if q[0] == num(1):
                        self.bump("inc", d, 0)
                        for i in range(1, n):
                            self.b("bne", l)
                            self.bump("inc", d, i)
                    else:
                        self.fetch(p[0])
                        self.i("clc")
                        self.fetch(q[0], "adc")
                        self.put(d, 0)
                        self.b("bcc", l)
                        for i in range(1, n):
                            self.bump("inc", d, i)
                            if i < n - 1:
                                self.b("bne", l)
                    self.L(l)
                return self.free(t, u)
            if op == "-" and same and n == 2 and q[1] == num(0) and not (d[0] == "mem" and split(d[1])[2]):
                l = self.lab()
                self.fetch(p[0])
                if q[0] == num(1):
                    self.b("bne", l)
                    self.bump("dec", d, 1)
                    self.L(l)
                    self.bump("dec", d, 0)
                else:
                    self.i("sec")
                    self.fetch(q[0], "sbc")
                    self.put(d, 0)
                    self.b("bcs", l)
                    self.bump("dec", d, 1)
                    self.L(l)
                return self.free(t, u)
            order = any(self.reads(p[j], d, i) or self.reads(q[j], d, i) for i in range(n) for j in range(i + 1, n))
            goal = self.tmp(n) if order else d
            start = 0
            while op == "+" and q[start] == num(0) and start < n - 1:   # nothing to add in the low bytes
                self.fetch(p[start])
                self.put(goal, start)
                start += 1
            for i in range(start, n):
                self.fetch(p[i])
                if i == start:
                    self.i("clc" if op == "+" else "sec")
                self.fetch(q[i], "adc" if op == "+" else "sbc")
                self.put(goal, i)
            if order:
                self.to(goal, n, d)
                self.free(goal)
            return self.free(t, u)
        if op in "&|^":
            p, t = self.ready(x, n)
            if t is None and not pure(y):
                t = self.tmp(n)
                self.to(x, n, t)
                p = [("vb", t[1], i) for i in range(n)]
            q, u = self.ready(y, n)
            order = any(self.reads(p[j], d, i) or self.reads(q[j], d, i) for i in range(n) for j in range(i + 1, n))
            goal = self.tmp(n) if order else d
            for i in range(n):
                self.fetch(p[i])
                self.fetch(q[i], {"&": "and", "|": "ora", "^": "eor"}[op])
                self.put(goal, i)
            if order:
                self.to(goal, n, d)
                self.free(goal)
            return self.free(t, u)
        if op == "<<":
            return self.shift_left(x, y, n, d)
        if op == ">>":
            return self.shift_right(x, y, n, d)
        if op == "*":
            if y[0] == "num" and self.times(x, y[1], n, d):
                return
            m = 2 if n <= 2 else 4
            R, S = self.cell("R"), self.cell("S")
            if self.busy(y):
                t = self.tmp(m)
                self.to(x, m, t)
                self.to(y, m, S)
                self.to(t, m, R)
                self.free(t)
            else:
                self.to(x, m, R)
                self.to(y, m, S)
            small = m == 2 and all(0 <= range_of(z)[0] and range_of(z)[1] < 256 for z in (x, y))
            self.helper("MUL8" if small else "MUL16" if m == 2 else "MUL32")
            return self.to(R, n, d, exact)
        if op in "/%":
            rx, ry = range_of(x), range_of(y)
            m = max(need(rx), need(ry), n if exact else 1)
            signed = rx[0] < 0 or ry[0] < 0
            m = 2 if m <= 2 else 4
            R, S = self.cell("R"), self.cell("S")
            self.cell("Q")
            if self.busy(y):
                t = self.tmp(m)
                self.to(x, m, t)
                self.to(y, m, S)
                self.to(t, m, R)
                self.free(t)
            else:
                self.to(x, m, R)
                self.to(y, m, S)
            self.helper(("SDIV" if signed else "DIV") + str(8 * m))
            out = self.cell("Q") if op == "%" else R
            return self.to(out if n <= m else ("cast", (m, int(signed)), out), n, d, exact)
        raise Error(f"operator {op}")

    def busy(self, e):
        """does computing e need the cells of the runtime?"""
        return any(t[0] in ("call", "icall", "inl") or t[0] == "bin" and t[1] in "*/%" for t in subtrees(e))

    def bump(self, mn, d, i):
        p = self.part(d, i)
        self.i(mn, *(self.operand(p) if simple(p) else self.prep(p[1], True)))

    def shift_left(self, x, y, n, d):
        if y[0] == "num" and y[1] >= 8:
            k = y[1] // 8
            if k >= n:
                return self.to(num(0), n, d)
            t = self.tmp(n)
            self.to(binary("<<", x, num(y[1] % 8), (4 if n > 2 else 2, 0)), n - k, t)
            for i in range(n):
                self.a(("vb", t[1], i - k) if i >= k else num(0))
                self.put(d, i)
            return self.free(t)
        work = d if d[0] == "var" and VARS[d[1]].size() >= n else self.tmp(n)
        t = s = None
        if y[0] != "num" and (not simple(y) or self.uses(y, d)):
            if not pure(y) and x[0] != "num":
                s = self.tmp(n)
                self.to(x, n, s)
                x = s
            t = self.tmp()
            self.a(y)
            self.op("sta", t)
            y = t
        self.to(x, n, work)

        def once():
            self.i("asl", "mem", work[1], 0)
            for i in range(1, n):
                self.i("rol", "mem", work[1], i)
        if y[0] == "num":
            for _ in range(y[1]):
                once()
        else:
            l, end = self.lab(), self.lab()
            self.op("ldx", y)
            self.b("beq", end)
            self.L(l)
            once()
            self.i("dex")
            self.b("bne", l)
            self.L(end)
        self.free(t, s)
        if work is not d:
            self.to(work, n, d)
            self.free(work)

    def shift_right(self, x, y, n, d):
        r = range_of(x)
        m = max(need(r), n)
        if y[0] == "num" and y[1] >= 8 and r[0] >= 0:
            k = y[1] // 8
            if k >= m:
                self.effect(x)
                return self.to(num(0), n, d)
            bs = self.bytes(x, m)
            if not bs or not all(self.easy(b) for b in bs):
                t = self.tmp(m)
                self.to(x, m, t)
                self.shift_right(t, y, n, d)
                return self.free(t)
            if y[1] % 8 == 0:
                for i in range(n):
                    self.a(bs[i + k] if i + k < m else num(0))
                    self.put(d, i)
                return
            t = self.tmp(m)
            for i in range(m - k):
                self.a(bs[i + k])
                self.op("sta", ("vb", t[1], i))
            for _ in range(y[1] % 8):
                self.i("lsr", "mem", t[1], m - k - 1)
                for i in reversed(range(m - k - 1)):
                    self.i("ror", "mem", t[1], i)
            for i in range(n):
                self.a(("vb", t[1], i) if i < m - k else num(0))
                self.put(d, i)
            return self.free(t)
        work = d if d[0] == "var" and VARS[d[1]].size() >= m else self.tmp(m)
        t = s = None
        if y[0] != "num" and (not simple(y) or self.uses(y, d)):
            if not pure(y) and x[0] != "num":
                s = self.tmp(m)
                self.to(x, m, s)
                if r[0] < 0:
                    VARS[s[1]].range = limits((m, 1))
                x = s
            t = self.tmp()
            self.a(y)
            self.op("sta", t)
            y = t
        self.to(x, m, work)

        def once():
            if r[0] < 0:
                self.i("lda", "mem", work[1], m - 1)
                self.i("cmp", "imm", 0x80)
                self.i("ror", "mem", work[1], m - 1)
            else:
                self.i("lsr", "mem", work[1], m - 1)
            for i in reversed(range(m - 1)):
                self.i("ror", "mem", work[1], i)
        if y[0] == "num":
            for _ in range(y[1]):
                once()
        else:
            l, end = self.lab(), self.lab()
            self.op("ldx", y)
            self.b("beq", end)
            self.L(l)
            once()
            self.i("dex")
            self.b("bne", l)
            self.L(end)
        self.free(t, s)
        if work is not d:
            self.to(work, n, d)
            self.free(work)

    def times(self, x, k, n, d):
        """x * k with shifts and additions if that is short; n = 1: the result is in A"""
        if k < 0 or bin(k).count("1") > 2:
            return False
        bits = [i for i in range(k.bit_length()) if k >> i & 1]
        if n == 1:
            if not self.easy(self.low(x)):
                t = self.tmp()
                self.a(x)
                self.op("sta", t)
                x = t
            else:
                t, x = None, self.low(x)
            self.a(x)
            last = bits[-1]
            for i in reversed(range(last)):
                self.i("asl", "acc")
                if i in bits:
                    self.i("clc")
                    self.fetch(x, "adc")
            self.free(t)
            return True
        if n > 2 and len(bits) > 1:
            return False
        t = self.tmp(n)
        self.to(x, n, t)
        w = self.tmp(n)
        self.to(t, n, w)
        for i in reversed(range(bits[-1])):
            self.i("asl", "mem", w[1], 0)
            for j in range(1, n):
                self.i("rol", "mem", w[1], j)
            if i in bits:
                for j in range(n):
                    self.i("lda", "mem", w[1], j)
                    if not j:
                        self.i("clc")
                    self.i("adc", "mem", t[1], j)
                    self.i("sta", "mem", w[1], j)
        self.to(w, n, d)
        self.free(t, w)
        return True

    def ax(self, e):
        """two bytes into A (low) and X"""
        e = strip(e)
        if e[0] == "call" and FUNCS[e[1]].ret and FUNCS[e[1]].ret[0] == 2:
            return self.call(e)
        if e[0] == "icall" and e[3] and e[3][0] == 2:
            return self.indirect(e)
        bs = self.bytes(e, 2)
        if bs:
            if bs[1] == num(0):
                self.a(bs[0])
                return self.i("ldx", "imm", 0)
            if simple(bs[1]):
                self.a(bs[0])
                return self.op("ldx", bs[1])
            if simple(bs[0]):
                self.a(bs[1])
                self.i("tax")
                return self.op("lda", bs[0])
        if e[0] == "bin" and e[1] in "+-" and e[3][0] == "num" and 0 < e[3][1] < 256:
            bs = self.bytes(e[2], 2)
            if bs and simple(bs[1]):                    # a word and a small number
                out = self.lab()
                self.a(bs[0])
                self.op("ldx", bs[1])
                self.i("clc" if e[1] == "+" else "sec")
                self.i("adc" if e[1] == "+" else "sbc", "imm", e[3][1])
                self.b("bcc" if e[1] == "+" else "bcs", out)
                self.i("inx" if e[1] == "+" else "dex")
                return self.L(out)
        t = self.tmp(2)
        self.to(e, 2, t)
        self.op("lda", ("vb", t[1], 0))
        self.op("ldx", ("vb", t[1], 1))
        self.free(t)

    # ---------- assignments and other effects ----------

    def step(self, lv, n, keep=False):
        """lv += n for a 16-bit variable; keep: A stays"""
        k = abs(n)
        if n > 0 and k <= 3:
            for _ in range(k):
                l = self.lab()
                self.i("inc", "mem", lv[1], 0)
                self.b("bne", l)
                self.i("inc", "mem", lv[1], 1)
                self.L(l)
            return
        if keep:
            self.i("tax")
        self.to(binary("+" if n > 0 else "-", lv, num(k), U16), 2, lv)
        if keep:
            self.i("txa")

    def assign(self, e, value=False):
        """value: its low byte has to be in A afterwards"""
        _, lv, v = e
        n = VARS[lv[1]].size() if lv[0] == "var" else lv[2][0]
        if lv[0] == "mem" and not (self.easy_address(lv[1]) and pure(lv[1])):
            p = strip(lv[1])
            if n == 1 and p[0] == "incdec" and p[3] and p[1][0] == "var" and zero_page(p[1]) and not self.uses(v, p[1]) and pure(v):
                self.a(v)
                self.i("ldy", "imm", 0)
                self.i("sta", *self.through(p[1]))
                return self.step(p[1], p[2], value)
            if n == 1 and pure(v) and simple(v) and pure(lv[1]) and split(lv[1])[2]:
                o = self.prep(lv[1])
                self.a(v)
                return self.i("sta", *o)
            place, t = self.fixed(lv)
            self.to(v, n, place) if n > 1 else (self.a(v), self.put(place, 0))
            if value and n > 1:
                self.a(place)
            return self.free(t)
        if n == 1:
            self.a(v)
            return self.put(lv, 0)
        if lv[0] == "mem" and any(self.easy_address(binary("+", lv[1], num(i * lv[3]), U16)) is False for i in range(n)):
            place, t = self.fixed(lv)
        else:
            place, t = lv, None
        if not self.bytes(v, n) and self.uses(v, place) and place[0] == "mem":
            self.through_temp(v, n, place)
        else:
            self.to(v, n, place)
        if value:
            self.a(place)
        self.free(t)

    def effect(self, e):
        e = strip(e)
        k = e[0]
        if k in ("num", "var", "sym"):
            return
        if k == "asg":
            return self.assign(e)
        if k == "seq":
            for x in e[1]:
                self.effect(x)
            return self.effect(e[2])
        if k == "call":
            return self.call(e)
        if k == "icall":
            return self.indirect(e)
        if k == "inl":
            return self.inline(e)
        if k == "cast":
            return self.effect(e[2])
        if k == "mem":
            return self.i("lda", *self.prep(e[1]))
        if k == "cond":
            t, f, end = self.lab(), self.lab(), self.lab()
            self.cond(e[1], t, f, t)
            self.L(t)
            self.effect(e[2])
            self.b("jmp", end)
            self.L(f)
            self.effect(e[3])
            return self.L(end)
        if k in ("land", "lor"):
            t, end = self.lab(), self.lab()
            self.cond(e[1], *((t, end) if k == "land" else (end, t)), t)
            self.L(t)
            self.effect(e[2])
            return self.L(end)
        if k == "incdec":
            lv, t = self.fixed(e[1])
            n = VARS[lv[1]].size() if lv[0] == "var" else lv[2][0]
            indirect = lv[0] == "mem" and split(lv[1])[2]
            T = type_of(lv)
            if n == 1 and abs(e[2]) == 1 and not indirect:
                self.bump("inc" if e[2] > 0 else "dec", lv, 0)
            else:
                x = binary("+" if e[2] > 0 else "-", lv, num(abs(e[2])), (n, 0))
                self.a(x) if n == 1 else self.to(x, n, lv)
                if n == 1:
                    self.put(lv, 0)
            return self.free(t)
        if k == "opasg":
            _, op, lv, y, T = e
            lv, t = self.fixed(lv)
            n = VARS[lv[1]].size() if lv[0] == "var" else lv[2][0]
            indirect = lv[0] == "mem" and split(lv[1])[2]
            if op in ("<<", ">>") and y[0] == "num" and y[1] < (3 if n == 1 else 8) and not indirect and range_of(lv)[0] >= 0:
                for _ in range(y[1]):
                    order = range(n) if op == "<<" else reversed(range(n))
                    for j, i in enumerate(order):
                        self.bump(("asl" if op == "<<" else "lsr") if not j else "rol" if op == "<<" else "ror", lv, i)
                return self.free(t)
            x = binary(op, lv, y, T)
            if not pure(y):
                s = self.tmp(max(need(range_of(y)), 1) if need(range_of(y)) != 3 else 4)
                VARS[s[1]].range = range_of(y) if range_of(y)[0] < 0 else limits(VARS[s[1]].T)
                v = VARS[s[1]]
                if range_of(y)[0] < 0:
                    self.free(s)
                    s = self.tmp(T[0])
                    v = VARS[s[1]]
                    v.range = limits(v.T)
                    self.to(y, T[0], s)
                    y = ("cast", T, s)
                else:
                    self.to(y, v.size(), s)
                    y = s
                x = binary(op, lv, y, T)
                self.assign(("asg", lv, cast(type_of(lv), x)))
                self.free(s)
            else:
                self.assign(("asg", lv, cast(type_of(lv), x)))
            return self.free(t)
        if k == "fill":
            return self.fill(e)
        if k == "copy":
            return self.copy(e)
        for x in e[1:]:                                 # a value without use: only what happens inside
            if isinstance(x, tuple) and x and isinstance(x[0], str) and len(x) > 1 and not pure(x):
                self.effect(x)

    def area(self, a, n):
        """starts of up to 256 bytes each if the address is constant"""
        c, sym, ptr, i = split(a)
        if ptr or i is not None:
            return None
        return [("x", sym if sym else c + o, c + o if sym else 0) for o in range(0, n, 256)]

    def fill(self, e):
        _, to, v, n = e
        if n[0] == "num" and n[1] == 0:
            return
        places = self.area(to, n[1]) if n[0] == "num" else None
        name = strip(to)
        if name[0] == "sym" and n[0] == "num" and name[1] in VARS and name[2] == 0 and n[1] >= VARS[name[1]].area:
            self.o("start", name[1])
        if places:
            self.whole(places, n[1], lambda o: self.i("sta", *o), v)
        else:
            self.library("memset", [to, v, n])

    def whole(self, places, n, put, v=None, get=None):
        """a loop over n bytes with X"""
        full, rest = divmod(n, 256)
        l = self.lab()
        if v is not None:
            self.a(v)
        if full:
            self.i("ldx", "imm", 0)
            self.L(l)
            for k in range(full):
                get(k) if get else None
                put(places[k])
            self.i("inx")
            self.b("bne", l)
        if rest:
            l = self.lab()
            mode, base, off = places[full]
            down = rest <= 128
            self.i("ldx", "imm", rest - 1 if down else rest)
            self.L(l)
            back = 0 if down else -1
            get(full, back) if get else None
            put((mode, base + back, off) if isinstance(base, int) else (mode, base, off + back))
            self.i("dex")
            self.b("bpl" if down else "bne", l)

    def copy(self, e):
        _, to, x, n = e
        a = self.area(to, n[1]) if n[0] == "num" else None
        b = self.area(x, n[1]) if n[0] == "num" else None
        name = strip(to)
        if a and name[0] == "sym" and name[1] in VARS and name[2] == 0 and n[1] >= VARS[name[1]].area:
            self.o("start", name[1])
        if a and b and n[1]:
            def get(k, back=0):
                mode, base, off = b[k]
                self.i("lda", mode, base + back if isinstance(base, int) else base, off if isinstance(base, int) else off + back)
            return self.whole(a, n[1], lambda o: self.i("sta", *o), None, get)
        if n[0] == "num" and n[1] <= 8:
            for i in range(n[1]):
                self.assign(("asg", ("mem", binary("+", to, num(i), U16), U8, 1), ("mem", binary("+", x, num(i), U16), U8, 1)))
            return
        self.library("memcpy", [to, x, n])

    def library(self, name, args):
        if name not in FUNCS or FUNCS[name].body is None:
            raise Error(f"{name} is needed: add lib.c")
        self.call(("call", name + self.context if name + self.context in FUNCS else name, args))

    def inline(self, e):
        for s in e[1]:
            self.statement(s)
        self.L(e[3])

    # ---------- calls ----------

    def call(self, e):
        f = FUNCS[e[1]]
        again = self.saves and e[1] in self.target.recursive
        if e[1] in self.target.recursive:
            regs = [None] * len(f.params)
        else:
            regs = assign_registers(f.params)
        self.arguments(e[2], f.params, regs, again)
        self.b("jsr", e[1])
        if again:
            self.o("restore", self.name, f.ret)

    def arguments(self, args, params, regs, again=False):
        args, hold = list(args), []
        size = [VARS[p].size() for p in params]
        other = [any(t[0] in ("call", "icall", "inl") for t in subtrees(x)) for x in args]
        memory = [i for i, r in enumerate(regs) if r is None]
        later = lambda i: again or any(other[j] or not pure(args[j]) for j in range(len(args)) if j != i)
        late = []
        for i in memory:
            if later(i) or any(self.uses(args[j], ("var", params[i])) for j in range(len(args)) if j != i):
                t = self.tmp(size[i] if size[i] != 3 else 4)
                VARS[t[1]].range = limits(VARS[t[1]].T)
                hold.append(t)
                self.to(args[i], size[i], t) if size[i] > 1 else (self.a(args[i]), self.op("sta", t))
                late.append((i, t))
            else:
                self.to(args[i], size[i], ("var", params[i])) if size[i] > 1 else (self.a(args[i]), self.op("sta", ("var", params[i])))
        hard = [i for i, r in enumerate(regs) if r and (r == "ax" or not simple(strip(args[i])))]
        hard.sort(key=lambda i: regs[i] == "ax")                       # this one last
        for i in hard[:-1]:
            t = self.tmp(1 if regs[i] != "ax" else 2)
            hold.append(t)
            self.a(args[i]) if regs[i] != "ax" else self.to(args[i], 2, t)
            if regs[i] != "ax":
                self.op("sta", t)
            args[i] = t
        if hard:                                        # the others may be changed by the last one
            for i, r in enumerate(regs):
                if r and i != hard[-1] and i not in hard and strip(args[i])[0] in ("var", "vb", "mem") and not pure(args[hard[-1]]):
                    t = self.tmp()
                    hold.append(t)
                    self.a(args[i])
                    self.op("sta", t)
                    args[i] = t
        if again:
            self.o("save", self.name)
        for i, t in late:
            self.to(t, size[i], ("var", params[i])) if size[i] > 1 else (self.op("lda", t), self.op("sta", ("var", params[i])))
        if hard:
            i = hard[-1]
            if regs[i] == "ax":
                self.ax(args[i])
            else:
                self.a(args[i])
                if regs[i] != "a":
                    self.i("ta" + regs[i])
        for i, r in enumerate(regs):
            if r and (not hard or i != hard[-1]):
                self.op("ld" + r, strip(args[i]))
        self.free(*hold)

    def indirect(self, e):
        """through a pointer: all functions whose address is taken have the same places for parameters"""
        _, p, args, ret, sizes = e
        name = "+".join(map(str, sizes))
        params = []
        for i, T in enumerate(sizes):
            n = f"argument{i}" + self.context           # an interrupt has its own
            if n not in VARS:
                VARS[n] = Var(n, (4, 0), "cell")
                VARS[n].range = limits((4, 0))
                VARS[n].interrupt = bool(self.context)
            params.append(n)
        t = self.tmp(2)
        self.to(p, 2, t)
        hold = []
        for x, T in zip(args, sizes):
            v = self.tmp(T[0])
            VARS[v[1]].range = limits(VARS[v[1]].T)
            hold.append(v)
            self.to(x, T[0], v) if T[0] > 1 else (self.a(x), self.op("sta", v))
        if self.saves:
            self.o("save", self.name)
        for v, n, T in zip(hold, params, sizes):
            for i in range(T[0]):
                self.i("lda", "mem", v[1], i)
                self.i("sta", "mem", n, i)
        f = self.cell("F")
        self.to(t, 2, ("mem", ("sym", f[1], 0), U16, 1))
        self.free(t, *hold)
        self.helper("CALLF")
        if self.saves:
            self.o("restore", self.name, ret)

    # ---------- conditions ----------

    def cond(self, e, T, F, nxt):
        def br(mn):                                     # mn: branch if true
            if nxt == T:
                self.b(INV[mn], F)
            else:
                self.b(mn, T)
                if nxt != F:
                    self.b("jmp", F)
        e = strip(e)
        k = e[0]
        if k == "num":
            l = T if e[1] else F
            if l != nxt:
                self.b("jmp", l)
            return
        if k == "not":
            return self.cond(e[1], F, T, nxt)
        if k in ("land", "lor"):
            l = self.lab()
            self.cond(e[1], *((l, F) if k == "land" else (T, l)), l)
            self.L(l)
            return self.cond(e[2], T, F, nxt)
        if k == "cond":
            a, b = self.lab(), self.lab()
            self.cond(e[1], a, b, a)
            self.L(a)
            self.cond(e[2], T, F, b)
            self.L(b)
            return self.cond(e[3], T, F, nxt)
        if k == "seq":
            for x in e[1]:
                self.effect(x)
            return self.cond(e[2], T, F, nxt)
        if k == "cmp":
            return self.relation(e[1], strip(e[2]), strip(e[3]), br, T, F)
        return self.relation("!=", e, num(0), br, T, F)

    def relation(self, op, x, y, br, T, F):
        if x[0] == "num":
            x, y, op = y, x, {"<": ">", ">": "<", "<=": ">=", ">=": "<="}.get(op, op)
        rx, ry = range_of(x), range_of(y)
        if op in ("==", "!="):
            if max(rx[1], ry[1]) - min(rx[0], ry[0]) < 256:             # the low byte is enough
                x, y = self.low(x), self.low(y)
                if y == num(0) or y[0] == "num" and y[1] & 255 == 0:
                    if self.bit(op, x, br):
                        return
                    self.flags(x)
                else:
                    if not self.easy(y) and self.easy(x):
                        x, y = y, x
                    self.compare(x, y)
                return br("beq" if op == "==" else "bne")
            n = max(need((min(rx[0], ry[0]), max(rx[1], ry[1]))), 2)
            if y == num(0):
                bs = self.bytes(x, n)
                if bs is None and x[0] == "bin" and x[1] == "&" and x[3][0] == "num":
                    bs = None
                if bs is None and n == 2 and x[0] in ("call", "icall"):
                    self.ax(x)
                    t = self.tmp()
                    self.i("stx", "mem", t[1])
                    self.op("ora", t)
                    self.free(t)
                    return br("beq" if op == "==" else "bne")
                bs, t = self.ready(x, n) if not bs else (bs, None)
                bs = [b for b in bs if b != num(0)]
                bs.sort(key=self.easy)
                if not bs:
                    self.free(t)
                    self.effect(x)
                    return self.cond(num(int(op == "==")), T, F, None)
                if all(self.easy(b) for b in bs[1:]):
                    self.a(bs[0])
                    for b in bs[1:]:
                        self.fetch(b, "ora")
                    if len(bs) == 1:
                        self.sure(bs[0])
                    self.free(t)
                    return br("beq" if op == "==" else "bne")
            if self.bytes(x, n) is None and x[0] in ("call", "icall") and n == 2:
                q = self.bytes(y, 2)
                if q and all(simple(b) for b in q):
                    self.ax(x)
                    end = F if op == "==" else T
                    self.op("cmp", q[0])
                    self.b("bne", end)
                    self.op("cpx", q[1])
                    return br("beq" if op == "==" else "bne")
            p, t = self.ready(x, n)
            if t is None and not pure(y):
                t = self.tmp(n)
                self.to(x, n, t)
                p = [("vb", t[1], i) for i in range(n)]
            q, u = self.ready(y, n)
            end = F if op == "==" else T
            if p == q:
                self.i("lda", "imm", 0)
            for i in range(n):
                if p[i] == q[i] and i < n - 1:
                    continue
                a, b = (q[i], p[i]) if p[i][0] == "num" else (p[i], q[i])
                self.fetch(a)
                if b != num(0):
                    self.fetch(b, "cmp")
                if i < n - 1:
                    self.b("bne", end)
            self.free(t, u)
            return br("beq" if op == "==" else "bne")
        if op in (">", "<="):
            if y[0] == "num":
                y, op = num(y[1] + 1), {">": ">=", "<=": "<"}[op]
            else:
                x, y, op = y, x, {">": "<", "<=": ">="}[op]
        rx, ry = range_of(x), range_of(y)
        less = op == "<"
        if y == num(0) and rx[0] < 0:                                   # only the sign
            n = need(rx)
            x = strip(x)
            top = self.byte(x, n - 1) if n > 1 else None
            if n == 1:
                self.flags(x)
            elif top is not None and self.easy(top):
                self.fetch(top)
            else:
                p, t = self.ready(x, n)
                self.fetch(p[-1])
                self.free(t)
            return br("bmi" if less else "bpl")
        if y == num(1) and rx[0] >= 0:
            return self.relation("==" if less else "!=", x, num(0), br, T, F)
        if rx[0] >= 0 and ry[0] >= 0 and rx[1] < 256 and ry[1] < 257:
            if ry[1] == 256 and y[0] != "num":
                pass
            elif y == num(256):
                self.effect(x)
                return self.cond(num(int(less)), T, F, None)
            else:
                self.compare(self.low(x), self.low(y))
                return br("bcc" if less else "bcs")
        n = need((min(rx[0], ry[0]), max(rx[1], ry[1])))
        signed = rx[0] < 0 or ry[0] < 0
        if n == 1:
            q, u = self.ready(self.low(y), 1) if not (self.easy(self.low(y)) and pure(x)) else ([self.low(y)], None)
            self.a(x)
            self.i("sec")
            self.fetch(q[0], "sbc")
            self.free(u)
        else:
            p, t = self.ready(x, n)
            if t is None and not pure(y):
                t = self.tmp(n)
                self.to(x, n, t)
                p = [("vb", t[1], i) for i in range(n)]
            q, u = self.ready(y, n)
            self.fetch(p[0])
            self.fetch(q[0], "cmp")
            for i in range(1, n):
                self.fetch(p[i])
                self.fetch(q[i], "sbc")
            self.free(t, u)
        if not signed:
            return br("bcc" if less else "bcs")
        l = self.lab()
        self.b("bvc", l)
        self.i("eor", "imm", 0x80)
        self.L(l)
        return br("bmi" if less else "bpl")

    def bit(self, op, x, br):
        """x & a single bit"""
        yes = op == "!="
        if x[0] == "bin" and x[1] == "&":
            v, m = x[2], x[3]
            if m == num(0x80):
                self.a(v)
                self.sure(v)
                br("bmi" if yes else "bpl")
                return True
            if m == num(0x40) and simple(v) and v[0] != "num":
                o = tuple(self.operand(v))
                self.o("bit", *o, *(None, 0)[len(o) - 1:], "sign")
                br("bvs" if yes else "bvc")
                return True
            if m == num(1) and strip(v)[0] == "bin" and strip(v)[1] == ">>" and strip(v)[3][0] != "num" and range_of(strip(v)[2])[1] < 256 and range_of(strip(v)[2])[0] >= 0 and self.easy_index(strip(strip(v)[3])):
                w = strip(v)
                l = self.lab()
                self.a(w[2])
                self.index("x", w[3], True)
                self.L(l)
                self.i("lsr", "acc")
                self.i("dex")
                self.b("bpl", l)
                br("bcs" if yes else "bcc")
                return True
            if m == num(1):
                self.a(v)
                self.i("lsr", "acc")
                br("bcs" if yes else "bcc")
                return True
        return False

    def compare(self, x, y):
        if self.easy(y) and (pure(x) or y[0] in ("num", "symb") or not self.touches(x, y)):
            self.a(x)
            self.fetch(y, "cmp")
        else:
            t = self.tmp()
            self.a(y)
            self.op("sta", t)
            self.a(x)
            self.op("cmp", t)
            self.free(t)

    def flags(self, e):
        """N and Z say something about the low byte of e"""
        e = strip(e)
        if e[0] == "incdec" and not e[3] and e[1][0] == "var" and VARS[e[1][1]].size() == 1 and abs(e[2]) == 1:
            return self.effect(e)
        self.a(e)
        self.sure(e)

    def sure(self, e):
        """after a(e): are the flags right?"""
        last = self.code[-1]
        if last[0] in ("lda", "and", "ora", "eor", "adc", "sbc", "txa", "tya", "pla") or last[0] in ("asl", "lsr", "rol", "ror") and last[1] == "acc":
            return
        self.i("tax")

    # ---------- statements ----------

    def statement(self, s):
        k = s[0]
        if k == "block":
            dead = False
            for x in s[1]:
                if dead and not ir.has_label(x):
                    continue
                self.statement(x)
                dead = ir.ends(x)
        elif k == "expr":
            self.effect(s[1])
        elif k == "if":
            t, f = self.lab(), self.lab()
            self.cond(s[1], t, f, t)
            self.L(t)
            self.statement(s[2])
            if s[3] is not None:
                end = self.lab()
                if not ir.ends(s[2]):
                    self.b("jmp", end)
                self.L(f)
                self.statement(s[3])
                self.L(end)
            else:
                self.L(f)
        elif k == "loop":
            _, c, step, body, how = s
            top, test, cont, end = self.lab(), self.lab(), self.lab(), self.lab()
            self.loops.append((cont, end))
            empty = body == ("block", []) and not step
            if how == "top" and c != num(1) and not empty:
                self.b("jmp", test)
            if empty and how != "bottom":
                self.L(test)
                self.cond(c, test, end, end)
            else:
                self.L(top)
                self.statement(body)
                self.L(cont)
                if step:
                    self.effect(step)
                self.L(test)
                self.cond(c, top, end, end)
            self.L(end)
            self.loops.pop()
        elif k == "break":
            self.b("jmp", self.loops[-1][1])
        elif k == "continue":
            self.b("jmp", [c for c, _ in self.loops if c][-1])
        elif k == "return":
            self.give(s[1])
            self.i("rts")
        elif k == "switch":
            self.switch(s)
        elif k == "label":
            self.L(s[1])
        elif k == "goto":
            self.b("jmp", s[1])
        elif k == "asm":
            self.assembler(s[1])
        else:
            raise Error(f"no code for {s}")

    def give(self, e):
        """the result of a function"""
        if e is None:
            return
        if self.f.ret is None:
            return self.effect(e)
        n = self.f.ret[0]
        if n == 1:
            self.a(e)
        elif n == 2:
            self.ax(e)
        else:
            self.to(e, n, self.cell("R"))

    def switch(self, s):
        end = self.lab()
        e = strip(s[1])
        n = max(need(range_of(e)), 1)
        cases, default, at = [], end, {}
        for i, x in enumerate(s[2]):
            if x[0] in ("case", "default"):
                l = at[i] = self.lab()
                if x[0] == "case":
                    cases.append((x[1], l))
                else:
                    default = l
        lo, hi = range_of(e)
        t = None
        if n > 1:
            bs, t = self.ready(e, n)
            for v, l in cases:
                skip = self.lab()
                for i in range(n):
                    self.fetch(bs[i])
                    if v >> 8 * i & 255:
                        self.i("cmp", "imm", v >> 8 * i & 255)
                    self.b("bne" if i < n - 1 else "beq", skip if i < n - 1 else l)
                self.L(skip)
        else:
            self.a(e)
            for v, l in cases:
                if not lo <= v <= hi:
                    continue
                self.i("cmp", "imm", v & 255)
                self.b("beq", l)
        self.free(t)
        self.b("jmp", default)
        self.loops.append((None, end))
        for i, x in enumerate(s[2]):
            if i in at:
                self.L(at[i])
            else:
                self.statement(x)
        self.L(end)
        self.loops.pop()

    def assembler(self, lines):
        """text from the C source; @name is a variable"""
        self.labels += 1
        tag = f"{self.name}.asm{self.labels}."

        def where(a):
            m = re.fullmatch(r"@([^+\s-]+)([+-]\d+)?", a)
            if m:
                return m[1], int(m[2] or 0)
            m = re.fullmatch(r"(\$[0-9a-fA-F]+|\d+)(?:\+(\d+))?", a)
            if m:
                return (int(m[1][1:], 16) if a[0] == "$" else int(m[1])) + int(m[2] or 0), 0
            return None
        for x in lines:
            if isinstance(x, tuple):
                self.L(tag + x[1][5:])
                continue
            mn, _, a = x.partition(" ")
            mn, a = mn.lower(), a.strip().replace(" ", "")
            if not a:
                self.i(mn, "acc" if mn in ("asl", "lsr", "rol", "ror") else "imp")
            elif a.lower() == "a" and mn in ("asl", "lsr", "rol", "ror"):
                self.i(mn, "acc")
            elif a[0] == "#":
                w = a[1:]
                if w[0] in "<>":
                    b = where(w[1:])
                    self.i(mn, "imm", (b[0] >> (8 if w[0] == ">" else 0)) & 255) if isinstance(b[0], int) else self.i(mn, "lo" if w[0] == "<" else "hi", *b)
                else:
                    self.i(mn, "imm", where(w)[0] & 255)
            elif mn in INV or mn in ("jmp", "jsr") and a[0] != "(":
                b = where(a)
                if b and isinstance(b[0], int):
                    self.i(mn, "abs", b[0])
                elif a in FUNCS:
                    self.b(mn, a)
                else:
                    self.b(mn, tag + a)
            elif re.fullmatch(r"\((.*)\),[yY]", a):
                b = where(a[1:-3])
                if b[0] in VARS:
                    VARS[b[0]].pointer = True
                self.i(mn, "iny", *b)
            elif a[0] == "(":
                self.i(mn, "ind", *where(a[1:-1]))
            elif a[-2:].lower() in (",x", ",y"):
                self.i(mn, a[-1].lower(), *where(a[:-2]))
            else:
                self.i(mn, "mem", *where(a))
